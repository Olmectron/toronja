#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Builds the deko3d shader compiler of the Switch 1 version: libuamrt (Mesa's NAK, SPIR-V to DKSH,
# the compiler dekopon uses) as the dlink module uamrt.dnro, and libnx-dlink, which loads it.
# Runs in the same image as the Switch 1 build:
#
#   docker run --rm -v "$PWD:/src" dekopon-switch2 docker/switch1/build-uamrt.sh
#
# Leaves externals/libuamrt (with build-dnro/source/uamrt.dnro and uamrt_dnro_imports.c) and
# externals/libnx-dlink (with lib/libdlink.a), which CMakeModules/Uamrt.cmake links and packs.
# Mesa is cloned on the first go, so this needs the network. The commits are pinned here: CI keeps
# what this builds in its cache, keyed by this file.
set -euo pipefail

: "${DEVKITPRO:=/opt/devkitpro}"
export DEVKITPRO
UAMRT_COMMIT=d9a3f2a8c99327ae3cc0a80b9374abc4bb55f573 # "Multiply using xmad rather than imul"
DLINK_COMMIT=32853aa62700701073c926d5e250a01e0fbfbbb7 # TLS-support
cd /src

echo ">>> Tools for libuamrt ..."
apt-get update -qq
apt-get install -y -qq --no-install-recommends build-essential ninja-build python3-pip \
  python3-mako python3-yaml python3-packaging libclang-dev clang curl ca-certificates \
  bison flex pkg-config >/dev/null
# Mesa wants meson 1.7 or later.
python3 -m pip install -q --break-system-packages 'meson>=1.7' 2>/dev/null ||
  python3 -m pip install -q 'meson>=1.7'
export PATH="$HOME/.local/bin:/usr/local/bin:$PATH"
meson --version

if ! command -v cargo >/dev/null 2>&1; then
  curl -fsSL --retry 5 https://sh.rustup.rs | sh -s -- -y -q --profile minimal --component rust-src
fi
export PATH="$HOME/.cargo/bin:$PATH"
rustup component add rust-src >/dev/null
rustc -V
# Mesa NAK makes its bindings with bindgen and its headers with cbindgen.
if ! command -v cbindgen >/dev/null 2>&1; then
  cargo install -q --locked cbindgen
fi
if ! command -v bindgen >/dev/null 2>&1; then
  cargo install -q --locked bindgen-cli
fi

fetch() { # dir url commit
  if [ "$(git -C "$1" rev-parse HEAD 2>/dev/null || true)" != "$3" ]; then
    rm -rf "$1"
    git clone -q "$2" "$1"
    git -C "$1" checkout -q "$3"
  fi
}
fetch externals/libnx-dlink https://github.com/PalindromicBreadLoaf/libnx-dlink.git "$DLINK_COMMIT"
fetch externals/libuamrt https://github.com/PalindromicBreadLoaf/libuamrt.git "$UAMRT_COMMIT"

echo ">>> libdlink ..."
make -C externals/libnx-dlink -j"$(nproc)"
ls -la externals/libnx-dlink/lib/libdlink.a

echo ">>> uamrt.dnro ..."
cd externals/libuamrt
# Newer cargo no longer leaves the std rlibs in target/<target>/release/deps, where the script
# copies them from: take them from wherever the target's build put them.
if grep -q 'release/deps/"\*\.rlib' cross/rust/build-std-sysroot.sh; then
  perl -0pi -e 's{cp "\$work/target/\$tgt/release/deps/"\*\.rlib "\$work/target/\$tgt/release/deps/"\*\.rmeta \\\r?\n\s*"\$sysroot/lib/rustlib/\$tgt/lib/"}{find "\$work/target" -path "*/\$tgt/*" \\( -name "*.rlib" -o -name "*.rmeta" \\) -exec cp -t "\$sysroot/lib/rustlib/\$tgt/lib/" {} +}' \
    cross/rust/build-std-sysroot.sh
  grep -q 'exec cp -t' cross/rust/build-std-sysroot.sh
fi
cross/rust/build-std-sysroot.sh
ls "cross/rust/sysroot/lib/rustlib/aarch64-switch-horizon/lib/" | head
rm -rf build-dnro
meson setup build-dnro --cross-file cross/switch-dnro.cross -Druntime=true -Ddnro=true \
  -Ddlink_dir=/src/externals/libnx-dlink
ninja -C build-dnro
ls -la build-dnro/source/uamrt.dnro build-dnro/source/uamrt_dnro_imports.c
