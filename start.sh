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
# A private FreeRDP backport must never mask a later Fedora update.
fixes="$HOME/.local/opt/fedorardp-fixes"
if [ -d "$fixes" ] && src=$(rpm -qf --qf '%{SOURCERPM}' /usr/lib64/libfreerdp3.so.3 2>/dev/null); then
  fix="$fixes/${src%.src.rpm}"
  if [ -f "$fix/libfreerdp3.so.3" ]; then
    libs="$fix${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    if LD_LIBRARY_PATH="$libs" LD_BIND_NOW=1 "$own" --version >/dev/null 2>&1; then
      echo "Using the FedoraRdp clipboard fix for $src"
      LD_LIBRARY_PATH="$libs" exec "$own" $common --mode RemoteAccess
    fi
    echo "Clipboard fix failed the loader check. Trying system FreeRDP." >&2
  fi
fi
if LD_BIND_NOW=1 "$own" --version >/dev/null 2>&1; then
  exec "$own" $common --mode RemoteAccess
fi
echo "Local build unavailable. Falling back to shared display mode."
exec /usr/bin/krdpserver $common --mode SharedAccess --monitor 0
