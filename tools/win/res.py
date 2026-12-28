#!/usr/bin/env python3
"""The icon, version and manifest that go into the Windows programs.

res.py VERSION OUT       the version and manifest, as a resource file
res.py --icon OUT        the icon, as a resource file
res.py --picture OUT     the icon alone, as a picture
"""
import pathlib, struct, sys

version, out = sys.argv[1:]
icon = (pathlib.Path(__file__).parents[2] / 'assets/bleeper.ico').read_bytes()
if version == '--picture':
    count = struct.unpack_from('<H', icon, 4)[0]
    size, at = struct.unpack_from('<II', icon, 6 + 16 * (count - 1) + 8)
    pathlib.Path(out).write_bytes(icon[at:at + size])
    raise SystemExit
pad = lambda b: b + bytes(-len(b) % 4)
wide = lambda s: (s + '\0').encode('utf-16-le')


def entry(kind, name, data):
    head = struct.pack('<HHHH', 0xffff, kind, 0xffff, name) + struct.pack('<IHHII', 0, 0x1030, 0x409, 0, 0)
    return pad(struct.pack('<II', len(data), len(head) + 8) + head + data)


def block(key, value=b'', kids=b'', text=False):
    body = pad(bytes(6) + wide(key)) + value
    body = pad(body) + kids if kids else body
    return struct.pack('<HHH', len(body), len(value) // 2 if text else len(value), text) + body[6:]


if version == '--icon':
    parts, group = [entry(0, 0, b'')], icon[:6]
    for k in range(struct.unpack_from('<H', icon, 4)[0]):
        size, at = struct.unpack_from('<II', icon, 6 + 16 * k + 8)
        parts.append(entry(3, k + 1, icon[at:at + size]))
        group += icon[6 + 16 * k:6 + 16 * k + 12] + struct.pack('<H', k + 1)
    parts.append(entry(14, 1, group))
    pathlib.Path(out).write_bytes(b''.join(parts))
    raise SystemExit
a, b, c = map(int, version.split('.'))
fixed = struct.pack('<13I', 0xfeef04bd, 0x10000, a << 16 | b, c << 16, a << 16 | b, c << 16, 0x3f, 0, 0x40004, 1, 0, 0, 0)
words = {'FileDescription': 'Bleeper', 'ProductName': 'Bleeper', 'FileVersion': version, 'ProductVersion': version}
table = block('040904b0', kids=b''.join(pad(block(k, wide(v), text=True)) for k, v in words.items()), text=True)
kids = pad(block('StringFileInfo', kids=table, text=True)) + block('VarFileInfo', kids=block('Translation', struct.pack('<HH', 0x409, 0x4b0)), text=True)
parts = [entry(0, 0, b''), entry(16, 1, block('VS_VERSION_INFO', fixed, kids))]
parts.append(entry(24, 1, b'''<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
<dependency><dependentAssembly><assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/></dependentAssembly></dependency>
<trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security></trustInfo>
<compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application><supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/></application></compatibility>
<application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings>
<dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
<activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
<longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
</windowsSettings></application>
</assembly>'''))
pathlib.Path(out).write_bytes(b''.join(parts))
