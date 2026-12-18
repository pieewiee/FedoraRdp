#!/usr/bin/python3
"""Exercise the browser framing on an isolated local test channel. No real credentials."""
import hashlib
import base64
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
identifier = (root / 'extension.id').read_text().strip()
manifest = json.loads((root / 'extension/manifest.json').read_text())
digest = hashlib.sha256(base64.b64decode(manifest['key'])).hexdigest()[:32]
assert identifier == digest.translate(str.maketrans('0123456789abcdef', 'abcdefghijklmnop'))
assert set(manifest['permissions']) == {'nativeMessaging', 'webAuthenticationProxy'}
origin = f'chrome-extension://{identifier}/'
native = str(root / 'native.py')
assert subprocess.run([native, 'chrome-extension://invalid/'], stdout=subprocess.PIPE).returncode == 2
print('OK native host identity and extension ID')
if '--connected' in sys.argv:
    # Only use this against the local smoke test server.
    with subprocess.Popen([native, origin], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
        header = p.stdout.read(4)
        assert len(header)==4, 'Native host did not report readiness'
        size, = struct.unpack('=I', header)
        assert size < 128 and json.loads(p.stdout.read(size))=={'ready': True}
        # Keep stdin open as the browser does. EOF means cancellation.
        p.stdin.write(struct.pack('=I', 2) + b'{}')
        p.stdin.flush()
        assert p.wait(timeout=6)==0 and p.stdout.read()==b''
        print('OK native handshake and invalid context rejection')
