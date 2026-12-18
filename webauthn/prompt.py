#!/usr/bin/python3 -I
"""Ask once in a compact Delinea window. No site or account data is exchanged."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

ORIGIN = 'chrome-extension://' + Path(__file__).with_name('extension.id').read_text().strip() + '/'


def confirm():
    if os.environ.get('DPM_COMPACT_EDGE') != '1':
        return False
    header = sys.stdin.buffer.read(4)
    if len(header) != 4:
        return False
    length, = struct.unpack('=I', header)
    if not 0 < length <= 128 or json.loads(sys.stdin.buffer.read(length)) != {'prompt': True}:
        return False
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
