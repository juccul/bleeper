#!/usr/bin/env python3
"""manifest.py VERSION INSTALLER KEY OUT: the signed file that installed copies look for updates in."""
import base64, hashlib, json, pathlib, subprocess, sys, tempfile

version, setup, key, out = sys.argv[1:]
data = pathlib.Path(setup).read_bytes()
release = json.dumps({'version': version, 'file': pathlib.Path(setup).name, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()})
with tempfile.NamedTemporaryFile() as f:
    f.write(release.encode()), f.flush()
    mark = subprocess.run(['openssl', 'pkeyutl', '-sign', '-rawin', '-inkey', key, '-in', f.name], stdout=subprocess.PIPE, check=True).stdout
pathlib.Path(out).write_text(json.dumps({'release': release, 'signature': base64.b64encode(mark).decode()}) + '\n')
