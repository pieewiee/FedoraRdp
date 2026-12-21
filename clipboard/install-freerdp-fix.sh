#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build the upstream channel reassembly fix only for Fedora's affected RPM.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
srpm=freerdp-3.34.2-1.fc45.src.rpm
lib=libfreerdp3.so.3
if [[ $(rpm -qf --qf '%{SOURCERPM}' "/usr/lib64/$lib") != "$srpm" ]]; then
    echo "Skipping the FreeRDP workaround. It only applies to $srpm."
    exit 0
fi

base="$HOME/.local/opt/fedorardp-fixes"
dest="$base/${srpm%.src.rpm}"
mkdir -p "$base"
tmp=$(mktemp -d "$base/.build.XXXXXXXX")
cleanup() {
    for f in "$tmp"/{"$srpm",fix.patch,fragments,"$lib"}; do
        if [[ -f $f ]]; then unlink "$f"; fi
    done
    rmdir "$tmp"
}
trap cleanup EXIT

# Keep the host's WinPR, client and server libraries and Fedora's build flags.
dnf -q --repo=updates-source download --destdir="$tmp" "${srpm%.rpm}"
rpmkeys --checksig "$tmp/$srpm"
curl --fail --silent --show-error --location --proto '=https' \
    https://github.com/FreeRDP/FreeRDP/commit/ad1dbac0a175c85d9158c8322167ce84369500e2.patch -o "$tmp/fix.patch"
(cd "$tmp" && sha256sum --check <<'HASHES'
6e2cb24de5756571532fa664c9c508fb7f467fd7923919764c2364fecb9f6149  freerdp-3.34.2-1.fc45.src.rpm
27c6c655081864a603e69ded1fea3b28474c427c561c3424fd550b248fc8fb96  fix.patch
HASHES
)

podman run --rm -i --security-opt label=disable \
    -v "$tmp:/out" -v "$PWD/tests/fragments.cpp:/fragments.cpp:ro" \
    -v fedorardp-dnf:/var/cache/libdnf5 registry.fedoraproject.org/fedora:45 bash -es <<'BUILD'
set -euo pipefail
opts=(-y -q --repo=fedora --repo=updates --setopt=keepcache=1 --setopt=install_weak_deps=0)
dnf "${opts[@]}" install --allowerasing rpm-build redhat-rpm-config dnf5-plugins gcc-c++ make patch cpio freerdp-devel
mkdir /build
cd /build
rpm2cpio /out/*.src.rpm > source.cpio
cpio -idmu --quiet < source.cpio
cp /out/fix.patch .
sed -i -e '/^Source0:/iPatch0: fix.patch' -e 's/^%cmake_build$/%cmake_build --target freerdp/' freerdp.spec
dnf "${opts[@]}" builddep freerdp.spec
rpmbuild -bc --define '_sourcedir /build' --define '_builddir /build/work' \
    --define '_smp_build_ncpus 4' freerdp.spec >build.log 2>&1 || { tail -40 build.log; exit 1; }
cd work/*/FreeRDP-*/redhat-linux-build
# Use CMake's install step to remove the temporary build directory from RUNPATH.
cmake -DCMAKE_INSTALL_LOCAL_ONLY=1 -DCMAKE_INSTALL_PREFIX=/installed -P libfreerdp/cmake_install.cmake
strip --strip-unneeded -o /out/libfreerdp3.so.3 /installed/lib64/libfreerdp3.so.3
g++ -std=c++20 -Wall -Wextra /fragments.cpp $(pkg-config --cflags --libs freerdp3 winpr3) -o /out/fragments
BUILD

# Run against the actual host's remaining libraries before installing anything.
LD_LIBRARY_PATH="$tmp" LD_BIND_NOW=1 timeout 10 "$tmp/fragments"
LD_LIBRARY_PATH="$tmp" LD_BIND_NOW=1 QT_QPA_PLATFORM=offscreen "$HOME/.local/opt/krdp/bin/krdpserver" --version
mkdir -p "$dest"
mv -T "$tmp/$lib" "$dest/$lib"
echo "Installed $dest/$lib. Restart FedoraRdp when ready to disconnect."
