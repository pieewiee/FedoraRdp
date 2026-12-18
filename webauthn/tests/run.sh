#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/assertion"; rmdir "$tmp"' EXIT
g++ -std=c++20 -Iserver tests/assertion.cpp server/Assertion.cpp $(pkg-config --cflags --libs Qt6Core) -o "$tmp/assertion"
"$tmp/assertion"
