#!/bin/sh
# File paste defaults to on for the private SSH tunnel. WebAuthn is opt-in.
if [ "${RDP_ADDRESS:-127.0.0.1}" = 127.0.0.1 ]; then
  export FEDORARDP_CLIPBOARD_FILES="${FEDORARDP_CLIPBOARD_FILES:-1}"
else
  unset FEDORARDP_CLIPBOARD_FILES FEDORARDP_WEBAUTHN
fi
own="$HOME/.local/opt/krdp/bin/krdpserver"
if [ "${RDP_VERBOSE:-0}" != 1 ]; then
  export QT_LOGGING_RULES="${QT_LOGGING_RULES:+$QT_LOGGING_RULES;}com.freerdp.info=false;com.freerdp.debug=false"
fi
common="--plasma --static-quality --address ${RDP_ADDRESS:-127.0.0.1}"
if LD_BIND_NOW=1 "$own" --version >/dev/null 2>&1; then
  exec "$own" $common --mode RemoteAccess
fi
echo "Local build unavailable. Falling back to shared display mode."
exec /usr/bin/krdpserver $common --mode SharedAccess --monitor 0
