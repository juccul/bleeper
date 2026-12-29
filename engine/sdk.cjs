// Owned by Bleeper. This process hosts the Node-API library only. Its stdin
// and stdout are private pipes, and EOF shuts down the client and its bridges.
'use strict'
const { createInterface } = require('node:readline')
const { once } = require('node:events')
const { openAsBlob, statSync, writeFileSync, renameSync } = require('node:fs')
const { BeeperClient } = require(process.argv[2])
const input = createInterface({ input: process.stdin, crlfDelay: Infinity })
const pending = new Map()
const cancellers = new Set()
let sequence = 0
let closing = false
let writes = Promise.resolve()
const batchSize = 96

function decode(data) {
    if (Buffer.isBuffer(data)) data = data.toString('utf8')
    if (typeof data !== 'string' || !data.length) return data
    if (/^(?:\{|\[|"|null$|true$|false$)/.test(data)) {
        try { return JSON.parse(data) } catch {}
    }
    return data
}

// Bridges shipped both plain strings and localized messages. Normalize
// presentation fields only. Protocol IDs, defaults and submissions are opaque.
function label(value) {
    if (typeof value === 'string') return value
    return typeof value?.text === 'string' ? value.text : ''
}
function loginLabels(data) {
    if (!data || typeof data !== 'object') return data
    if (Array.isArray(data)) { data.forEach(loginLabels); return data }
    for (const k of ['name','description','label','placeholder','instructions','submit_label','title'])
        if (k in data) data[k] = label(data[k])
    for (const k of ['next_step','user_input','display_and_wait','fields','options','attachments','complete'])
        if (k in data) loginLabels(data[k])
    return data
}

async function emit(message) {
    if (closing) return
    used = true
    calm.refresh()
    if (!process.stdout.write(JSON.stringify(message) + '\n')) await once(process.stdout, 'drain')
}

// Acknowledge sync only after the parent has committed it. Split large initial
// streams to bound memory and let the GUI dispatch input between transactions.
async function deliver(type, value) {
    if (closing) return
    const seq = ++sequence
    const ack = new Promise(resolve => pending.set(seq, resolve))
    await emit({ type, value, seq })
    await ack
}
const privateRooms = new Set(['!blasts:beeper.local','!transcriptions:beeper.local','!reminders:beeper.local',
    '!bookmarks:beeper.local','!removed-messages:beeper.local'])
const encryptedRooms = new Set()
function isEncrypted(event) {
    return event?.type === 'm.room.encryption' && event.content?.algorithm === 'm.megolm.v1.aes-sha2'
}
async function checkEncryption(room) {
    if (!room || encryptedRooms.has(room)) return
    const event = decode(await invoke('fetchRoomStateEvent', [room, 'm.room.encryption', '']))
    if (!isEncrypted(event)) throw { displayError: 'The private chat isn’t ready for encrypted messages. Try again after sync.' }
    encryptedRooms.add(room)
}
async function deliverRooms(rooms, initial) {
    let batch = [], size = 0
    async function flush() {
        if (!batch.length) return
        await deliver('Rooms', { initial, rooms: batch })
        batch = []
        size = 0
    }
    for (const room of rooms) {
        if (closing) return
        const state = room.state || [], timeline = room.timeline || []
        if (room.type === 2) encryptedRooms.delete(room.room_id)
        else if (state.some(isEncrypted) || timeline.some(isEncrypted)) encryptedRooms.add(room.room_id)
        const count = state.length + timeline.length
        if (batch.length >= 16 || size + count > batchSize) await flush()
        if (count > batchSize && room.type !== 2) {
            const header = { room_id: room.room_id, type: room.type, partial: true }
            for (let i = 0; i < count; i += batchSize) {
                if (closing) return
                const end = i + batchSize
                // Only apply the final server unread count, receipts and
                // account data once all the messages they refer to exist.
                await deliver('Rooms', { initial, rooms: [{
                    ...(end >= count ? room : header),
                    state: state.slice(i, end),
                    timeline: timeline.slice(Math.max(0, i - state.length), Math.max(0, end - state.length))
                }] })
            }
        } else {
            batch.push(room)
            size += count
        }
    }
    await flush()
}
function publicState(state) {
    const keys = state?.secrets || {}
    const result = {}
    for (const field of ['user_id', 'device_id', 'homeserver'])
        if (typeof state?.[field] === 'string') result[field] = state[field]
    for (const flag of ['crashed','verified','initialized','key_backup','key_backup_exists','cross_signing',
        'subscription_required','first_sync_done','secret_storage','has_backed_up_code'])
        result[flag] = state?.[flag] === true
    result.keyAvailability = {
        masterKey: !!keys.master_key, selfSigningKey: !!keys.self_signing_key,
        userSigningKey: !!keys.user_signing_key, megolmBackupKey: !!keys.megolm_backup_key,
        recoveryKey: !!keys.recovery_code
    }
    return result
}
// Keep a sync's batches together, including its final Synced marker. State
// notifications and acknowledgements must still flow while a batch commits.
function callback(type, unused, bytes) {
    if (!['OnSync', 'OnBackfill', 'OnDecryptedEvents'].includes(type)) return handleCallback(type, bytes)
    const run = writes.then(() => handleCallback(type, bytes))
    writes = run.catch(() => {})
    return run
}
async function handleCallback(type, bytes) {
    if (closing || type === 'Write' || type === 'TrackAnalytics') return
    const data = decode(bytes)
    if (type === 'OnMatrixState') {
        return emit({ type, value: publicState(data) })
    }
    if (type === 'OnSync') {
        const { rooms, account_data, since } = data.data
        const events = account_data?.events || []
        for (let i = 0; i < events.length && !closing; i += batchSize)
            await deliver('Account', events.slice(i, i + batchSize))
        if (rooms?.length) await deliverRooms(rooms, !since)
        return emit({ type: 'Synced' })
    }
    if (type === 'OnDecryptedEvents') {
        for (let i = 0; i < data.length && !closing; i += batchSize)
            await deliver(type, data.slice(i, i + batchSize))
        return
    }
    if (type === 'OnBackfill') {
        const events = data.backfill || []
        if (!events.length) return deliver(type, data)
        for (let i = 0; i < events.length && !closing; i += batchSize)
            await deliver(type, { ...data, partial: i + batchSize < events.length,
                backfill: events.slice(i, i + batchSize) })
        return
    }
    if (type === 'OnBridgeAccountUpdated' || type === 'OnBridgeAccountRemoved')
        return emit({ type: 'AccountsChanged' })
    if (['RecoveryCodeGenerated', 'ShowSAS', 'QRCodeScanned', 'VerificationRequested',
        'VerificationReady', 'VerificationDone', 'VerificationCancelled',
        'OnBackfillState', 'TransferUpdate'].includes(type)) {
        if (type === 'TransferUpdate' && moved.has(data?.mxc)) moved.set(data.mxc, Date.now())
        await emit({ type, value: data })
    }
}

const client = new BeeperClient(process.argv[3], 'Bleeper Desktop', process.argv[4],
    'Linux', 'computer', callback, 'desktop')

// The SDK accepts concurrent requests. Serialize a chat's sends so that
// chunked messages retain their order while other accounts keep working.
const sends = new Map()
const failedSequences = new Set()
function enqueueSend(event, txn, sequence, encrypted, last) {
    const room = event.room_id
    const previous = sends.get(room) ?? Promise.resolve()
    const result = previous.then(async () => {
        if (closing) throw new Error()
        if (sequence && failedSequences.has(sequence))
            throw { displayError: 'Part of this message failed. Retry the unsent parts in order.' }
        if (encrypted || privateRooms.has(room)) await checkEncryption(room)
        const transaction = txn || await invoke('generateTransactionID', [room, event.type])
        const response = await invoke('sendEvent', [JSON.stringify(event), transaction])
        return { transaction, event: decode(response) }
    })
    // A very fast failure can arrive before the next request on stdin.
    // Keep that outcome until the last part, even if the room queue drains.
    const step = result.then(() => {}, () => {
        if (sequence) failedSequences.add(sequence)
    }).then(() => { if (last) failedSequences.delete(sequence) })
    sends.set(room, step)
    step.then(() => { if (sends.get(room) === step) sends.delete(room) })
    return result
}

async function invoke(method, args) {
    const job = client[method](...args)
    if (!job?.__sdkCancelable) return job
    cancellers.add(job.cancelWithCause)
    try { return await job.promise } finally { cancellers.delete(job.cancelWithCause) }
}

// Downloads can hang or fail for a moment. An expired file has to be asked for
// again in a way that lets the network's app send it once more.
const moved = new Map()
async function download(args) {
    const patient = JSON.parse(args[3] || '{}')['com.beeper.interactive_download_request'] === 'true'
    for (let round = 1; ; round++) {
        const job = client.downloadFileWithParams(...args)
        const cancel = job?.__sdkCancelable ? job.cancelWithCause : undefined
        if (cancel) cancellers.add(cancel)
        moved.set(args[0], Date.now())
        let watch
        try {
            const late = new Promise((_, reject) => { watch = setInterval(() => {
                if (Date.now() - moved.get(args[0]) < (patient ? 90000 : 30000)) return
                try { cancel?.('Timed out') } catch { /* It is given up either way. */ }
                reject(Object.assign(new Error('Timed out'), { late: true }))
            }, 1000) })
            const work = cancel ? job.promise : job
            work.catch?.(() => {})
            return await Promise.race([work, late])
        } catch (e) {
            const code = [e?.errorCode, e?.errcode, e?.code, e?.message, e?.cause?.errorCode, e?.cause?.code].join(' ')
            if (code.includes('MEDIA_RELOAD_NEEDED')) throw { displayError: 'expired' }
            if (round === 3 || closing || code.includes('NOT_FOUND') || patient && e?.late) throw e
            await new Promise(done => setTimeout(done, 700 * round))
        } finally {
            clearInterval(watch)
            moved.delete(args[0])
            if (cancel) cancellers.delete(cancel)
        }
    }
}

// Keep the token within the SDK process. The profile endpoints are separate
// from Matrix. Only return fields shown by the user interface.
async function beeperProfile(action, value) {
    const state = decode(await invoke('getState', []))
    if (!state?.access_token || new URL(state.homeserver).origin !== 'https://matrix.beeper.com') throw new Error()
    const read = action === 'profile'
    if (!read && action !== 'email' && action !== 'analyticsDisabled') throw new Error()
    if (action === 'email' && (typeof value !== 'string' || value.length > 254 || !/^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(value)))
        throw { displayError: 'Enter a valid email address.' }
    const response = await fetch('https://api.beeper.com/' + (read ? 'whoami' : 'user'), {
        method: read ? 'GET' : 'PATCH', redirect: 'error', signal: AbortSignal.timeout(20000),
        headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + state.access_token },
        body: read ? undefined : JSON.stringify({ [action]: value })
    })
    if (!response.ok) throw { displayError: read ? 'Couldn’t retrieve Beeper account details.' :
        'Beeper couldn’t update this account. Check the details and try again.' }
    if (!read) return
    const info = (await response.json()).userInfo || {}
    const profile = {}
    for (const key of ['email', 'username', 'fullName', 'plan', 'subscriptionType', 'analyticsDisabled', 'maxAccounts'])
        if (['boolean','number','string'].includes(typeof info[key])) profile[key] = info[key]
    if (typeof info.subscription?.plan === 'string') profile.plan = info.subscription.plan
    const merges = info.features?.['appType:desktop']?.['max-merge-chats'] ?? info.features?.['*']?.['max-merge-chats']
    if (['string','number'].includes(typeof merges) && String(merges).trim() && Number.isInteger(Number(merges)))
        profile.maxMergeChats = Number(merges)
    return profile
}

// A quiet account may not produce a room update for hours. Verify the
// current session without downloading the account profile or device list.
// Beeper Links are two public Matrix profile fields.
const linksField = 'fyi.cisnt.connections', themeField = 'com.beeper.links_theme'
const missing = e => JSON.stringify([e?.errorCode, e?.errcode, e?.displayError, String(e?.message ?? e)]).includes('M_NOT_FOUND')
async function profileField(user, field) {
    try {
        const found = decode(await invoke('getProfileField', [user, field]))
        return found && typeof found === 'object' ? found[field] : undefined
    } catch (e) {
        if (missing(e)) return undefined
        throw e
    }
}
const colour = v => typeof v === 'string' && /^#[0-9a-f]{6}$/i.test(v)
const named = v => typeof v === 'string' && v.length > 0 && v.length <= 100
function cleanLinks(list) {
    if (!Array.isArray(list)) return []
    return list.filter(v => named(v?.description) && named(v?.network) && typeof v.uri === 'string' &&
        v.uri.length <= 2048 && URL.canParse(v.uri) && new URL(v.uri).protocol === 'https:')
        .map(({ description, uri, network }) => ({ description, uri, network }))
}
function cleanTheme(theme) {
    const result = {}, back = theme?.wallpaper, bubble = theme?.bubble
    if (named(back?.id) && back.type === 'color' && colour(back.color))
        result.wallpaper = { type: 'color', id: back.id, color: back.color }
    else if (named(back?.id) && back.type === 'gradient' && back.colors?.length === 3 && back.colors.every(colour))
        result.wallpaper = { type: 'gradient', id: back.id, colors: [...back.colors] }
    if (named(bubble?.id) && colour(bubble.color) && colour(bubble.textColor))
        result.bubble = { type: 'swatch', id: bubble.id, color: bubble.color, textColor: bubble.textColor }
    return Object.keys(result).length ? result : null
}
async function beeperLinks(action, request) {
    const remove = async field => {
        try { await invoke('deleteProfileField', [field]) } catch (e) { if (!missing(e)) throw e }
    }
    if (action === 'unpublish') return void await remove(linksField)
    if (action === 'publish') {
        const links = cleanLinks(request?.links)
        if (!links.length || links.length > 20 || links.length !== request.links.length)
            throw { displayError: 'A page needs between 1 and 20 valid links.' }
        const theme = cleanTheme(request.theme)
        if (theme) await invoke('setProfileField', [themeField, JSON.stringify(theme)])
        else await remove(themeField)
        return void await invoke('setProfileField', [linksField, JSON.stringify(links)])
    }
    const user = decode(await invoke('getState', []))?.user_id
    const [links, theme] = await Promise.all([profileField(user, linksField), profileField(user, themeField)])
    return { published: Array.isArray(links), links: cleanLinks(links), theme: cleanTheme(theme) }
}

async function checkSession() {
    const state = decode(await invoke('getState', []))
    if (!state?.access_token || new URL(state.homeserver).origin !== 'https://matrix.beeper.com') return false
    const response = await fetch('https://matrix.beeper.com/_matrix/client/v3/account/whoami', {
        redirect: 'error', signal: AbortSignal.timeout(12000),
        headers: { Authorization: 'Bearer ' + state.access_token }
    })
    if (!response.ok) return false
    const identity = await response.json()
    return identity.user_id === state.user_id && (!identity.device_id || identity.device_id === state.device_id)
}

async function updateDevice(device, action, name) {
    const state = decode(await invoke('getState', []))
    const base = new URL(state.homeserver)
    if (base.origin !== 'https://matrix.beeper.com' || !state.access_token ||
        !device || !['deviceName','deviceLogout'].includes(action)) throw new Error()
    const remove = action === 'deviceLogout'
    if (remove && (!Array.isArray(device) || !device.length || device.includes(state.device_id))) throw new Error()
    const endpoint = remove ? 'delete_devices' : 'devices/' + encodeURIComponent(device)
    const reply = await fetch(new URL('/_matrix/client/v3/' + endpoint, base.origin), {
        method: remove ? 'POST' : 'PUT', redirect: 'error', signal: AbortSignal.timeout(30000),
        headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + state.access_token },
        body: JSON.stringify(remove ? { devices: device } : { display_name: name })
    })
    if (!reply.ok) {
        const problem = await reply.json().catch(() => null)
        throw { errorCode: problem?.errcode, displayError: 'Beeper couldn’t update the selected devices.' }
    }
}

// Only short-lived, opaque handles cross the SDK boundary. Keep the provider
// keys, the active session and the exact operation awaiting consent together.
let approval
let signInMethods = new Map()
const methodNames = new Map([['oidc-google','Google'],['oidc-apple','Apple']])
function refreshRequired(err) {
    return ['COM.BEEPER.NOT_BEEPER_SESSION','COM.BEEPER.REFRESH_REQUIRED'].includes(err?.errorCode)
}
async function accountAction(input) {
    const { op, request } = input
    if (op === 'cancel') {
        if (approval?.request === request) approval = undefined
        return
    }
    const expired = { displayError: 'This confirmation expired. Start again from Settings.' }
    let job
    if (op === 'verify' || op === 'requestCode') {
        job = approval
        if (!job || job.request !== request || job.until < Date.now() || job.busy) throw expired
    } else {
        if (approval?.busy) throw { displayError: 'Another confirmation is in progress.' }
        job = { op, request, until: Date.now() + 10 * 60 * 1000 }
        if (op === 'unlink' && input.confirmed && signInMethods.has(input.method)) {
            job.method = signInMethods.get(input.method)
            job.handle = input.method
        } else if (op === 'deviceLogout' && input.confirmed) {
            job.devices = input.devices
        } else if (op !== 'identifiers') throw expired
        approval = job
    }
    const active = () => {
        if (approval !== job || job.until < Date.now() || closing) throw expired
    }
    async function checkSessionOwner() {
        const state = decode(await invoke('getState', []))
        active()
        if (!state?.user_id || !state.device_id || !state.access_token ||
            new URL(state.homeserver).origin !== 'https://matrix.beeper.com') throw expired
        if (job.user && (state.user_id !== job.user || state.device_id !== job.device)) throw expired
        job.user = state.user_id
        job.device = state.device_id
    }
    job.busy = true
    try {
        await checkSessionOwner()
        if (op === 'requestCode') {
            if (!job.required || !input.confirmed) throw expired
            job.sent = false
            const profile = await beeperProfile('profile')
            active()
            if (!profile.email) throw { displayError: 'No Beeper email is available on this account.' }
            const step = decode(await invoke('loginWithEmail', [profile.email, 'beeper.com', true]))
            active()
            if (step !== 'response') throw { displayError: 'Beeper couldn’t send a verification code.' }
            job.sent = true
            return { stage: 'code', email: profile.email }
        }
        if (op === 'verify') {
            if (!job.sent || !/^[0-9]{6}$/.test(input.code)) throw expired
            let step
            try {
                step = decode(await invoke('loginStepResponse', [input.code]))
            } catch (e) {
                active()
                if (e?.errorCode === 'COM.BEEPER.LOGIN_REQUEST_MISSING') {
                    job.sent = false
                    return { stage:'required', error:'This code expired. Request a new one.' }
                }
                return { stage: 'code', error: e?.statusCode === 429
                    ? 'Too many requests. Wait a little before trying again.'
                    : 'Couldn’t verify this code. Check it and try again.' }
            }
            if (step !== '') throw expired
            await checkSessionOwner()
            job.sent = false
        }
        active()
        const result = { stage: 'done', op: job.op }
        try {
            if (job.op === 'deviceLogout') await updateDevice(job.devices, job.op)
            else if (job.op === 'unlink') {
                const { type, key } = job.method
                await invoke('unlinkIdentifier', [type, key])
                signInMethods.delete(job.handle)
                result.removed = job.handle
            } else {
                const methods = decode(await invoke('getIdentifiers', [])) || []
                active()
                const handles = new Map()
                result.methods = []
                for (const { type, key, displayName } of methods) {
                    const name = methodNames.get(type)
                    if (!name || typeof key !== 'string' || !key) continue
                    const id = require('node:crypto').randomUUID()
                    handles.set(id, { type, key })
                    let detail = typeof displayName === 'string' ? displayName.slice(0,200) : ''
                    if (detail.startsWith(name + ' (') && detail.endsWith(')')) detail = detail.slice(name.length+2, -1)
                    result.methods.push({ id, name, detail: detail === name ? '' : detail })
                }
                signInMethods = handles
            }
        } catch (e) {
            if (!refreshRequired(e)) throw e
            if (op === 'verify') throw { displayError: 'Beeper still requires verification. Sign in again to continue.' }
            job.required = true
            return { stage: 'required' }
        }
        job.required = false
        return result
    } catch (e) {
        job.required = false
        throw e
    } finally {
        job.busy = false
        if (!job.required && approval === job) approval = undefined
    }
}

// Only the signed-in Beeper account can use this service. Neither API keys
// nor a destination URL are taken from message content or a renderer.
async function languageService(options) {
    const state = decode(await invoke('getState', []))
    if (!state?.access_token || new URL(state.homeserver).origin !== 'https://matrix.beeper.com')
        throw { displayError: 'A Beeper account is required for this feature.' }
    const headers = { Authorization: 'Bearer ' + state.access_token }
    let path, body
    if (options.action === 'speech') {
        const { file, extension, type, language } = options
        if (!/^(ogg|webm|mp3|wav|flac|mp4|m4a|opus|mpeg)$/.test(extension) ||
            !statSync(file).isFile() || statSync(file).size > 25 * 1024 * 1024)
            throw { displayError: 'Choose a supported voice note up to 25 MB.' }
        path = 'audio/transcriptions'
        body = new FormData()
        body.append('file', await openAsBlob(file, { type }), 'voice.' + extension)
        body.append('model', 'whisper-1')
        if (/^[a-z]{2}$/.test(language)) body.append('language', language)
    } else {
        const { model, input, instruction } = options
        if (!['gpt-4.1-mini', 'gpt-5-nano', 'gpt-5-mini'].includes(model) ||
            typeof input !== 'string' || typeof instruction !== 'string' || input.length > 56000) throw new Error()
        path = 'chat/completions'
        headers['Content-Type'] = 'application/json'
        body = JSON.stringify({ model, messages: [
            { role: 'system', content: instruction },
            { role: 'user', content: input }
        ], stream: false })
    }
    const response = await fetch('https://ai-services.beeper.com/proxy/_/v1/' + path,
        { method: 'POST', headers, body, redirect: 'error', signal: AbortSignal.timeout(120000) })
    if (!response.ok) {
        if ([401,402,403].includes(response.status))
            throw { displayError: 'This feature isn’t available on your current Beeper account. Check your subscription.' }
        if (response.status === 429) throw { displayError: 'Beeper is rate-limiting requests. Try again in a minute.' }
        if (response.status === 413) throw { displayError: 'This voice note is too large to transcribe.' }
        throw { displayError: 'The Beeper language service couldn’t process this request.' }
    }
    const data = await response.json()
    const text = (options.action === 'speech' ? data?.text : data?.choices?.[0]?.message?.content)?.trim()
    if (!text) throw { displayError: 'No text was returned. Try again.' }
    return text.slice(0, 60000)
}

// Public picture catalogues only, except for a picture the user pasted. A result is JSON, or a file the engine named.
const catalogHost = h => ['upload.wikimedia.org','api.openverse.org'].includes(h) || /\.klipy\.(com|co)$/.test(h)
async function catalog({ url, max, file, any }) {
    let at = new URL(url), response
    for (let step = 0; ; step++) {
        if (at.protocol !== 'https:' || at.port || at.username || !any && !catalogHost(at.hostname) || step > 5) throw new Error()
        response = await fetch(at, { redirect: 'manual', signal: AbortSignal.timeout(any ? 8000 : 20000),
            headers: { 'User-Agent': 'Bleeper/0.2 (desktop GIF picker)' } })
        if (response.status < 300 || response.status > 399) break
        const next = new URL(response.headers.get('location'), at)
        if (next.origin !== at.origin) throw new Error()
        at = next
    }
    const parts = []
    let size = 0
    for await (const part of response.body) {
        size += part.length
        if (size > max) throw new Error()
        parts.push(part)
    }
    const status = response.status, data = Buffer.concat(parts)
    if (!file) return { status, body: decode(data) }
    if (status !== 200 || !size) return { status: status === 200 ? 0 : status }
    writeFileSync(file + '.part', data, { mode: 0o600 })
    renameSync(file + '.part', file)
    return { status }
}

// Calls can come before the client has opened its profile.
let ready
const opened = new Promise(resolve => ready = resolve)
async function command({ id, method, args, ack }) {
    if (ack) {
        pending.get(ack)?.()
        pending.delete(ack)
        return
    }
    try {
        let value
        if (method !== 'open') await opened
        // Check before allocating an upload. An answer from completeFileUpload
        // comes after the data has already left the device.
        if (method === 'createBlast' || method === 'appendBlastBatch') await checkEncryption('!blasts:beeper.local')
        if (method === 'beginFileUpload' && privateRooms.has(args[0])) await checkEncryption(args[0])
        if (method === 'open') {
            await invoke('start', [])
            const state = decode(await invoke('getState', []))
            if (args.length) {
                if (state?.user_id) throw new Error('SDK profile already in use')
                await invoke('loginWithAccessToken', args)
            }
            value = publicState(args.length ? decode(await invoke('getState', [])) : state)
            ready()
        } else if (method === 'fetchEvent') {
            value = decode(await invoke(method, args))
            if (value?.type === 'm.room.encrypted' && value.event_id === args[1] &&
                (!value.room_id || value.room_id === args[0])) {
                try {
                    const original = { ...value, room_id: args[0] }
                    const clear = decode(await invoke('attemptToDecryptEvent', [JSON.stringify(original)]))
                    if (clear?.content && clear?.type)
                        value = { ...original, type: clear.type, content: clear.content }
                } catch { /* Missing keys can arrive in a later sync. */ }
            }
        } else if (method === 'downloadFileWithParams') {
            await download(args)
        } else if (method === 'checkSession') {
            value = await checkSession()
        } else if (method === 'beeperProfile') {
            value = await beeperProfile(...args)
        } else if (method === 'beeperLinks') {
            value = await beeperLinks(...args) ?? null
        } else if (method === 'accountAction') {
            value = await accountAction(args[0])
        } else if (method === 'updateDevice') {
            await updateDevice(...args)
        } else if (method === 'catalog') {
            value = await catalog(args[0])
        } else if (method === 'language') {
            value = await languageService(args[0])
        } else if (method === 'removeForMe') {
            const txn = await invoke('generateTransactionID', ['!removed-messages:beeper.local', 'com.beeper.removed_message'])
            await invoke('removeMessageFromBeeper', [...args, txn])
        } else if (method === 'send') {
            const [event, txn, encrypted, sequence, last] = args
            value = await enqueueSend(event, txn, sequence, encrypted, last)
        } else {
            value = decode(await invoke(method, args))
        }
        if (method === 'getBridgeLoginFlows' || method.startsWith('bridgeLogin'))
            value = loginLabels(value)
        if (method === 'getAllBridgeAccounts' && Array.isArray(value))
            for (const entry of value) if (entry.state?.message) entry.state.message = label(entry.state.message)
        await emit({ id, value: value ?? null })
    } catch (error) {
        const message = label(error?.displayError)
        await emit({ id, error: typeof message === 'string' && message.length && message.length < 300
            ? message : 'Beeper could not complete this request.' })
    }
}
// Once nothing has happened for a while, what starting and syncing left
// behind goes back to the system. Loading the module does the work.
let used = true, rested = 0
const calm = setTimeout(rest, 15000).unref()
function rest() {
    if (!used || closing || !process.argv[5]) return
    if (Date.now() - rested < 120000) { calm.refresh(); return }
    used = false
    rested = Date.now()
    globalThis.gc?.()
    try { process.dlopen({ exports: {} }, process.argv[5]) } catch {}
}
async function shutdown() {
    if (closing) return
    closing = true
    for (const cancel of cancellers) cancel('Bleeper closed')
    // Never let an uncommitted sync advance the SDK's cursor on shutdown.
    if (pending.size) setTimeout(() => process.exit(1), 1750).unref()
    try { await client.stop() } finally { process.exit(0) }
}

input.on('line', line => { if (!closing) void command(JSON.parse(line)) })
input.on('close', shutdown)
process.on('SIGTERM', shutdown)
process.stdout.on('error', shutdown)
