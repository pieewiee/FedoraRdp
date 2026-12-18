#!/bin/bash
# Open only a disposable loopback test session. Do not query or sign with any key.
set -euo pipefail
cd "$(dirname "$0")"
prefix="$(readlink -f ~)/.local/opt/krdp"
d="$(readlink -f ~)/.local/share/krdpserver"
[[ -z $(ss -ltH '( sport = :33899 )') ]] || { echo 'Port 33899 already in use'; exit 1; }
[[ -z $(ss -tnH state established '( sport = :3389 )') ]] || { echo 'Run from the local desktop while disconnected'; exit 1; }
pw=$(openssl rand -hex 18)
FEDORARDP_WEBAUTHN=1 "$prefix/bin/krdpserver" --plasma --mode SharedAccess --monitor 0 --address 127.0.0.1 --port 33899 \
    --certificate "$d/krdp.crt" --certificate-key "$d/krdp.key" -u test -p "$pw" >/dev/null 2>&1 &
srv=$!
cleanup() {
    if [[ -n ${client:-} ]]; then kill "$client" 2>/dev/null || true; fi
    kill "$srv" 2>/dev/null || true
    wait "$srv" 2>/dev/null || true
}
trap cleanup EXIT
sleep 2
kill -0 "$srv"
SDL_VIDEODRIVER=dummy SDL_VIDEO_DRIVER=dummy timeout 16 sdl-freerdp \
    /args-from:file:<(printf '%s\n' /v:127.0.0.1:33899 /u:test "/p:$pw" /cert:ignore /gfx:AVC420 /dvc:rdpewa) >/dev/null 2>&1 &
client=$!
for i in {1..50}; do
    kill -0 "$client"
    if grep -Fq "@org.fedorardp.webauthn.$UID" /proc/net/unix; then
        python3 native.py --connected
        exit
    fi
    sleep .2
done
echo 'The WebAuthn channel did not become ready' >&2
exit 1
