#!/usr/bin/python3 -I
"""Select RDP key readiness in compact Delinea windows. Website consent stays separate."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

ORIGIN = 'chrome-extension://' + Path(__file__).with_name('extension.id').read_text().strip() + '/'


def channel_ready():
    # Match the per-user listening endpoint only. The native host independently
    # verifies the server process and the ready handshake before attachment.
    endpoint = f'@org.fedorardp.webauthn.{os.getuid()}'
    try:
        with open('/proc/net/unix', encoding='utf-8', errors='replace') as sockets:
            for line in sockets:
                fields = line.split(maxsplit=7)
                if (len(fields) == 8 and fields[7].strip() == endpoint and
                        fields[3:6] == ['00010000', '0005', '01']):
                    return True
    except OSError:
        pass
    return False


def preference():
    base = os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config'
    path = Path(base) / 'fedorardp' / 'delinea-key'
    try:
        if path.is_file() and not path.is_symlink() and path.stat().st_uid == os.getuid():
            with path.open(encoding='ascii') as settings:
                return settings.read(32).strip()
    except (OSError, UnicodeError):
        pass
    return 'ask'


def confirm():
    if os.environ.get('DPM_COMPACT_EDGE') != '1':
        return False
    header = sys.stdin.buffer.read(4)
    if len(header) != 4:
        return False
    length, = struct.unpack('=I', header)
    if not 0 < length <= 128 or json.loads(sys.stdin.buffer.read(length)) != {'prompt': True}:
        return False
    if not channel_ready():
        return False
    mode = preference()
    if mode in ('prefer-rdp', 'off'):
        return mode == 'prefer-rdp'
    try:
        answer = subprocess.run(['/usr/bin/kdialog', '--title', 'Delinea · FedoraRdp',
                                 '--yesno', 'Use the security key on your RDP computer for one sign-in?\n\n'
                                 'You will be asked to confirm the website separately.',
                                 '--yes-label', 'Use RDP key', '--no-label', 'Continue without'],
                                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, timeout=22, check=False)
        return answer.returncode == 0
    except (OSError, subprocess.TimeoutExpired):
        return False


if __name__ == '__main__':
    if len(sys.argv) < 2 or sys.argv[1] != ORIGIN:
        sys.exit(2)
    try:
        approved = confirm()
    except (ValueError, OSError):
        approved = False
    data = json.dumps({'approved': approved}).encode()
    sys.stdout.buffer.write(struct.pack('=I', len(data)) + data)
