#!/usr/bin/env python3
"""Fetches the libraries Bleeper needs on Windows from MSYS2, pinned by libraries.lock.

deps.py lock           resolve the newest versions and rewrite the lock
deps.py fetch DIR      download, check and unpack them into DIR
deps.py pick DIR OUT   copy what Bleeper loads, and only that, to OUT
"""
import concurrent.futures, hashlib, io, os, pathlib, re, shutil, struct, subprocess, sys, tarfile, urllib.request

BASE = 'https://repo.msys2.org/mingw/ucrt64/'
PRE = 'mingw-w64-ucrt-x86_64-'
WANT = ['cairo', 'pango', 'librsvg', 'qrencode', 'gstreamer', 'gst-plugins-base', 'gst-plugins-good', 'gst-plugins-bad', 'gst-libav', 'ffmpeg', 'poppler']
# Tools of the build and data that nothing here opens.
SKIP = {'python', 'tcl', 'tk', 'gcc', 'ca-certificates', 'llvm', 'clang'}
LOCK = pathlib.Path(__file__).with_name('libraries.lock')
PLUGINS = '''coreelements typefindfunctions playback app audioconvert audioresample volume videoconvertscale videorate videofilter
    ogg vorbis opus opusparse audioparsers isomp4 matroska wavparse flac mpg123 vpx audiofx autodetect wasapi2 libav pbtypes subparse
    videoparsersbad id3demux apetag icydemux avi mpegtsdemux'''.split()
TOOLS = ['ffmpeg.exe', 'pdftoppm.exe', 'pdfinfo.exe']
DIRECT = ['libcairo-2.dll', 'libpango-1.0-0.dll', 'libpangocairo-1.0-0.dll', 'libgobject-2.0-0.dll', 'libglib-2.0-0.dll', 'librsvg-2-2.dll',
    'libqrencode-4.dll', 'libgstreamer-1.0-0.dll', 'libgstapp-1.0-0.dll']


def get(url):
    with urllib.request.urlopen(url, timeout=120) as r:
        return r.read()


def lock():
    raw = subprocess.run(['zstd', '-dc'], input=get(BASE + 'ucrt64.db.tar.zst'), stdout=subprocess.PIPE, check=True).stdout
    found, gives = {}, {}
    for m in (t := tarfile.open(fileobj=io.BytesIO(raw))):
        if not m.name.endswith('/desc'):
            continue
        d = {k: v.split('\n') for k, v in re.findall(r'%(\w+)%\n(.*?)\n(?:\n|$)', t.extractfile(m).read().decode(), re.S)}
        name = d['NAME'][0]
        found[name] = d
        for p in d.get('PROVIDES', []):
            gives.setdefault(re.split('[<>=]', p)[0], name)
    todo, seen = [PRE + w for w in WANT], {}
    while todo:
        n = re.split('[<>=]', todo.pop())[0]
        n = n if n in found else gives.get(n)
        if n is None or n in seen or n.removeprefix(PRE) in SKIP:
            continue
        seen[n] = found[n]
        todo += found[n].get('DEPENDS', [])
    LOCK.write_text(''.join(f"{d['SHA256SUM'][0]}  {d['FILENAME'][0]}\n" for _, d in sorted(seen.items())))
    print(len(seen), 'packages,', sum(int(d['CSIZE'][0]) for d in seen.values()) >> 20, 'MB')


def fetch(to):
    to = pathlib.Path(to)
    cache = to.with_name('packages')
    cache.mkdir(parents=True, exist_ok=True)

    def one(line):
        want, name = line.split()
        at = cache / name
        if not at.exists() or hashlib.sha256(at.read_bytes()).hexdigest() != want:
            data = get(BASE + name)
            if hashlib.sha256(data).hexdigest() != want:
                raise SystemExit(f'{name} does not match its checksum')
            at.write_bytes(data)
        return at
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        files = list(pool.map(one, LOCK.read_text().splitlines()))
    shutil.rmtree(to, ignore_errors=True)
    to.mkdir(parents=True)
    for f in files:
        subprocess.run(['bsdtar', '-xf', str(f), '-C', str(to), '--exclude', '.*', '--exclude', '*/share/doc', '--exclude', '*/share/man'], check=True)


def imports(path):
    """The DLLs a program or library loads, from its import tables."""
    b = path.read_bytes()
    pe = struct.unpack_from('<I', b, 60)[0]
    count, opt = struct.unpack_from('<H', b, pe + 6)[0], struct.unpack_from('<H', b, pe + 20)[0]
    parts = [struct.unpack_from('<IIII', b, pe + 24 + opt + 40 * k + 8) for k in range(count)]

    def at(rva):
        for size, va, raw, off in parts:
            if va <= rva < va + max(size, raw):
                return rva - va + off
    out = []
    for entry, step, field in ((1, 20, 12), (13, 32, 4)):
        rva = struct.unpack_from('<I', b, pe + 24 + 112 + 8 * entry)[0]
        p = rva and at(rva)
        while p:
            name = struct.unpack_from('<I', b, p + field)[0]
            if not name:
                break
            s = at(name)
            out.append(b[s:b.index(0, s)].decode())
            p += step
    return out


def pick(src, to):
    src, to = pathlib.Path(src) / 'ucrt64', pathlib.Path(to)
    have = {p.name.lower(): p for p in (src / 'bin').iterdir()}
    plugins = [src / 'lib/gstreamer-1.0' / f'libgst{p}.dll' for p in PLUGINS]
    todo = [have[n] for n in DIRECT + TOOLS] + plugins
    if missing := [p.name for p in plugins if not p.exists()]:
        raise SystemExit(f'Missing plugins: {missing}')
    done = set()
    while todo:
        p = todo.pop()
        if p in done:
            continue
        done.add(p)
        names = [n.lower() for n in imports(p)]
        if lost := [n for n in names if n.startswith('lib') and n not in have]:
            raise SystemExit(f'{p.name} needs {lost}')
        todo += [have[n] for n in names if n in have]
    shutil.rmtree(to, ignore_errors=True)
    (to / 'gstreamer').mkdir(parents=True)
    for p in done:
        shutil.copy(p, to / 'gstreamer' if p.parent.name == 'gstreamer-1.0' else to)
    # The licenses of every package travel along.
    for p in (src / 'share/licenses').iterdir():
        shutil.copytree(p, to / 'licenses' / p.name)
    print(len(done), 'files,', sum(p.stat().st_size for p in done) >> 20, 'MB')


if __name__ == '__main__':
    {'lock': lock, 'fetch': fetch, 'pick': pick}[sys.argv[1]](*sys.argv[2:])
