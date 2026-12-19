#!/bin/bash
# Build the pinned KRdp revision in Fedora and install a per-user copy.
# Set STAGE_ONLY=1 to leave the result in a private staging directory.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
prefix="$(readlink -f ~)/.local/opt/krdp"
fedora=$(. /etc/os-release; echo "$VERSION_ID")
mkdir -p "${prefix%/*}"
out=$(mktemp -d "${prefix%/*}/.krdp-build.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT

# Private Qt interfaces require the host minor version. Try GA, then updates.
podman run --rm --security-opt label=disable \
  -v "$PWD:/src:ro" -v "$out:/out" -v fedorardp-dnf:/var/cache/libdnf5 \
  -e PREFIX="$prefix" -e HOSTQT="$(rpm -q --qf '%{VERSION}' qt6-qtbase | cut -d. -f1,2)" \
  "registry.fedoraproject.org/fedora:$fedora" bash -euo pipefail -c '
    dnf -y -q --disablerepo="*" --enablerepo=fedora --setopt=keepcache=1 --setopt=install_weak_deps=0 install --allowerasing git-core ninja-build cmake gcc-c++ extra-cmake-modules kf6-rpm-macros pipewire-devel \
      "cmake(FreeRDP)" "cmake(FreeRDP-Server)" "cmake(FreeRDP-Client)" "cmake(WinPR)" openssl-devel /usr/bin/winpr-makecert \
      "cmake(KF6Config)" "cmake(KF6CoreAddons)" "cmake(KF6Crash)" "cmake(KF6DBusAddons)" "cmake(KF6GuiAddons)" \
      "cmake(KF6I18n)" "cmake(KF6KCMUtils)" "cmake(KF6StatusNotifierItem)" "cmake(KPipeWire)" \
      "cmake(PlasmaWaylandProtocols)" "cmake(Qt6Quick)" "cmake(Qt6WaylandClient)" "cmake(Qt6Keychain)" \
      qt6-qtbase-private-devel "pkgconfig(epoxy)" "pkgconfig(libei-1.0)" "pkgconfig(pam)" "pkgconfig(xkbcommon)" \
      "pkgconfig(wayland-cursor)" "pkgconfig(wayland-egl)" "pkgconfig(wayland-server)" \
      "qt6qml(org.kde.kirigamiaddons.formcard)" systemd-devel
    qt() { rpm -q --qf "%{VERSION}" qt6-qtbase-devel | cut -d. -f1,2; }
    [ "$(qt)" = "$HOSTQT" ] || { echo "GA Qt $(qt) differs from host $HOSTQT. Trying updates."; dnf -y -q --setopt=keepcache=1 --setopt=install_weak_deps=0 upgrade; }
    [ "$(qt)" = "$HOSTQT" ] || { echo "Container Qt $(qt) differs from host $HOSTQT"; exit 1; }
    git init -q /krdp && cd /krdp
    git fetch -q --depth 1 https://invent.kde.org/plasma/krdp.git "$(cat /src/UPSTREAM)" && git checkout -q FETCH_HEAD
    for p in /src/patches/*.patch; do echo "patch $(basename "$p")"; git apply --index "$p"; done
    cp /src/webauthn/server/*.cpp /src/webauthn/server/*.h src/
    cp /src/clipboard/{Incoming,Outgoing}Clipboard.{cpp,h} src/
    bash /src/clipboard/tests/run.sh
    bash /src/webauthn/tests/run.sh
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX="$PREFIX" \
      -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF > /out/cmake.log 2>&1 || { grep -A12 "CMake Error" /out/cmake.log; exit 1; }
    ninja -C build -j4 > /out/ninja.log 2>&1 || { grep -A8 -E "error|FAILED" /out/ninja.log | head -60; exit 1; }
    DESTDIR=/out/root ninja -C build install >/dev/null
  '
new="$out/root$prefix"
LD_LIBRARY_PATH="$new/lib64" LD_BIND_NOW=1 QT_QPA_PLATFORM=offscreen "$new/bin/krdpserver" --version
if [[ ${STAGE_ONLY:-0} == 1 ]]; then
    trap - EXIT
    echo "Staged at $new"
    exit 0
fi
if [[ -d "$prefix" ]]; then
    backup="$prefix.before-$(date +%Y%m%d-%H%M%S)-$$"
    mv -T --exchange "$new" "$prefix"
    mv -T "$new" "$backup"
    echo "Backup at $backup"
else
    mv -T "$new" "$prefix"
fi
# KWin uses the desktop entry to authorize the screencast interface.
apps=~/.local/share/applications; mkdir -p "$apps"
cat > "$apps/fedorardp.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=FedoraRdp
Exec=$prefix/bin/krdpserver
NoDisplay=true
X-KDE-Wayland-Interfaces=zkde_screencast_unstable_v1
DESK
kbuildsycoca6 2>/dev/null || true
QT_QPA_PLATFORM=offscreen "$prefix/bin/krdpserver" --version
