#!/usr/bin/python3
"""Exercise the browser framing on an isolated local test channel. No real credentials."""
import hashlib
import io
import runpy
from unittest.mock import patch, MagicMock
import base64
import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory
import struct
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
identifier = (root / 'extension.id').read_text().strip()
manifest = json.loads((root / 'extension/manifest.json').read_text())
digest = hashlib.sha256(base64.b64decode(manifest['key'])).hexdigest()[:32]
assert identifier == digest.translate(str.maketrans('0123456789abcdef', 'abcdefghijklmnop'))
assert set(manifest['permissions']) == {'nativeMessaging', 'webAuthenticationProxy'}
assert manifest['commands']['toggle-key']['suggested_key']['default'] == 'Ctrl+Shift+8'
origin = f'chrome-extension://{identifier}/'
native = str(root / 'native.py')
assert subprocess.run([native, 'chrome-extension://invalid/'], stdout=subprocess.PIPE).returncode == 2
print('OK native host identity and extension ID')
# Only the local helper sees the browser's attachment notification. Test both
# versions of the extension with a fake peer, without starting a browser or touching RDP.
module = runpy.run_path(native)
def packet(data):
    return struct.pack('=I', len(data)) + data

for announce in (False, True):
    stream = (packet(b'{"status":"attached"}') if announce else b'') + packet(b'{}')
    incoming, outgoing = io.BytesIO(stream), io.BytesIO()
    peer = MagicMock()
    peer.getsockopt.return_value = struct.pack('3i', os.getpid(), os.getuid(), os.getgid())
    peer.recv.side_effect = [b'ready', b'']
    peer.send.return_value = 2
    with (patch.object(sys, 'argv', [native, origin]), patch.object(sys, 'stdin') as inp,
          patch.object(sys, 'stdout') as out, patch('socket.socket') as sock,
          patch.object(Path, 'samefile', return_value=True),
          patch('select.select', return_value=([peer], [], [])),
          patch('subprocess.run') as notify):
        inp.buffer, out.buffer = incoming, outgoing
        sock.return_value.__enter__.return_value = peer
        assert module['main']() == 0
        assert notify.call_count == int(announce)
        assert json.loads(outgoing.getvalue()[4:]) == {'ready': True, 'statusSupported': True}
        peer.send.assert_called_once_with(b'{}')
print('OK native status acknowledgement and compatibility with the earlier extension')

prompt = str(root / 'prompt.py')
assert subprocess.run([prompt, 'chrome-extension://invalid/'], stdout=subprocess.PIPE).returncode == 2
confirm = runpy.run_path(prompt)['confirm']
ready = confirm.__globals__['channel_ready']
setting = confirm.__globals__['preference']
endpoint = f'@org.fedorardp.webauthn.{os.getuid()}'
for flag, name, expected in [('00010000', endpoint, True), ('00000000', endpoint, False),
                              ('00010000', endpoint + '0', False)]:
    socket_line = f'0: 2 0 {flag} 0005 01 42 {name}\n'
    with patch('builtins.open', return_value=io.StringIO(socket_line)):
        assert ready() == expected
with TemporaryDirectory() as home, patch.dict(os.environ, {'XDG_CONFIG_HOME': home}):
    config = Path(home) / 'fedorardp' / 'delinea-key'
    assert setting() == 'ask'
    config.parent.mkdir()
    config.write_text('prefer-rdp\n')
    assert setting() == 'prefer-rdp'
    for mode, online, compact, expected in [
            ('prefer-rdp', True, '1', True), ('prefer-rdp', False, '1', False),
            ('prefer-rdp', True, '0', False), ('off', True, '1', False)]:
        config.write_text(mode)
        with (patch.dict(confirm.__globals__, {'channel_ready': lambda: online}),
              patch.dict(os.environ, {'DPM_COMPACT_EDGE': compact}),
              patch.object(sys, 'stdin') as inp, patch('subprocess.run') as dialog):
            inp.buffer = io.BytesIO(packet(b'{"prompt":true}'))
            assert confirm() == expected
            dialog.assert_not_called()
print('OK RDP preference limited to compact windows with an active channel')
confirm.__globals__.update(channel_ready=lambda: True, preference=lambda: 'ask')
for compact, result, allowed in (('0', 0, False), ('1', 1, False), ('1', 0, True)):
    with (patch.dict(os.environ, {'DPM_COMPACT_EDGE': compact}), patch.object(sys, 'stdin') as inp,
          patch('subprocess.run') as dialog):
        inp.buffer = io.BytesIO(packet(b'{"prompt":true}'))
        dialog.return_value.returncode = result
        assert confirm() == allowed
        assert dialog.call_count == int(compact)
with (patch.dict(os.environ, {'DPM_COMPACT_EDGE': '1'}), patch.object(sys, 'stdin') as inp,
      patch('subprocess.run', side_effect=subprocess.TimeoutExpired('kdialog', 22))):
    inp.buffer = io.BytesIO(packet(b'{"prompt":true}'))
    assert not confirm()
print('OK compact prompt requires explicit approval and declines on timeout')

if '--connected' in sys.argv:
    # Only use this against the local smoke test server.
    with subprocess.Popen([native, origin], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
        header = p.stdout.read(4)
        assert len(header)==4, 'Native host did not report readiness'
        size, = struct.unpack('=I', header)
        assert size < 128 and json.loads(p.stdout.read(size))=={'ready': True, 'statusSupported': True}
        # Keep stdin open as the browser does. EOF means cancellation.
        p.stdin.write(struct.pack('=I', 2) + b'{}')
        p.stdin.flush()
        assert p.wait(timeout=6)==0 and p.stdout.read()==b''
        print('OK native handshake and invalid context rejection')
