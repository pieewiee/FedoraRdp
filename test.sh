#!/bin/bash
# Smoke test on a separate loopback port using a disposable account.
set -u
d="$(readlink -f ~)/.local/share/krdpserver"; pw=$(openssl rand -hex 12)
test -z "$(ss -ltH '( sport = :33899 )')" || { echo "Test port is in use"; exit 1; }
bin="${1:-$(readlink -f ~)/.local/opt/krdp/bin/krdpserver}"
"$bin" --plasma --mode SharedAccess --monitor 0 --address 127.0.0.1 --port 33899 \
  --certificate "$d/krdp.crt" --certificate-key "$d/krdp.key" -u test -p "$pw" >/dev/null 2>&1 &
trap 'kill $! 2>/dev/null' EXIT; sleep 3
log=$(SDL_VIDEODRIVER=dummy SDL_VIDEO_DRIVER=dummy timeout 8 sdl-freerdp \
  /args-from:file:<(printf '%s\n' /v:127.0.0.1:33899 /u:test "/p:$pw" /cert:ignore /gfx:AVC420 /log-level:DEBUG) 2>&1)
n=$(grep -c 'Got GFX' <<<"$log")
[ "$n" -gt 0 ] && echo "OK: $n frames from $bin" || { echo "ERROR: no frames from $bin"; grep ERROR <<<"$log" | tail -5; exit 1; }
