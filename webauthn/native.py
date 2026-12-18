#!/usr/bin/python3 -I
"""Single-use native messaging endpoint for the browser's WebAuthn API."""
import json
import os
from pathlib import Path
import select
import socket
import struct
import sys

NAME = 'org.fedorardp.webauthn'
ROOT = Path(__file__).resolve().parent
ORIGIN = 'chrome-extension://' + (ROOT / 'extension.id').read_text().strip() + '/'


def write(data):
    sys.stdout.buffer.write(struct.pack('=I', len(data)) + data)
    sys.stdout.buffer.flush()


def main():
    if len(sys.argv) < 2 or sys.argv[1] != ORIGIN:
        return 2
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as peer:
        peer.settimeout(3)
        peer.connect('\0' + NAME + '.' + str(os.getuid()))
        pid, uid, _ = struct.unpack('3i', peer.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))
        server = Path.home() / '.local/opt/krdp/bin/krdpserver'
        if uid != os.getuid() or not server.samefile(f'/proc/{pid}/exe') or peer.recv(32) != b'ready':
            return 1
        write(b'{"ready":true}')
        header = sys.stdin.buffer.read(4)
        if len(header) != 4:
            return 0
        size, = struct.unpack('=I', header)
        if not 0 < size <= 32768:
            return 1
        data = sys.stdin.buffer.read(size)
        if len(data) != size or not isinstance(json.loads(data), dict):
            return 1
        peer.settimeout(100)
        if peer.send(data) != size:
            return 1
        # A browser cancellation closes stdin. Drop the pending request immediately.
        readable, _, _ = select.select([peer, sys.stdin.buffer], [], [], 100)
        if peer not in readable or sys.stdin.buffer in readable:
            return 1
        answer = peer.recv(65536)
        if answer:
            write(answer)
        return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, RecursionError):
        sys.exit(1)
