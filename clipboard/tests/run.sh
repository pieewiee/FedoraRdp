#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/clipboard"; rmdir "$tmp"' EXIT
g++ -std=c++20 -Wall -Wextra -I. tests/clipboard.cpp IncomingClipboard.cpp OutgoingClipboard.cpp \
  $(pkg-config --cflags --libs Qt6Core freerdp-client3 freerdp-server3 freerdp3 winpr3) -o "$tmp/clipboard"
timeout 20s "$tmp/clipboard" "$@"
