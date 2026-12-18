#!/usr/bin/python3
"""Register the native host for the current user's Edge Stable installation."""
import json
import os
from pathlib import Path
import tempfile

root = Path(__file__).resolve().parent
identifier = (root / 'extension.id').read_text().strip()
name = 'org.fedorardp.webauthn'
directory = Path.home() / '.config/microsoft-edge/NativeMessagingHosts'
directory.mkdir(mode=0o700, parents=True, exist_ok=True)
target = directory / (name + '.json')
settings = dict(name=name, description='FedoraRdp WebAuthn', type='stdio',
                path=str(root / 'native.py'), allowed_origins=[f'chrome-extension://{identifier}/'])
if target.exists() and json.loads(target.read_text()) != settings:
    raise SystemExit('A different native registration already exists. Left untouched.')
with tempfile.NamedTemporaryFile('w', dir=directory, delete=False) as out:
    json.dump(settings, out, indent=2)
os.replace(out.name, target)
print('Edge native host registered. Load the unpacked extension from', root / 'extension')
