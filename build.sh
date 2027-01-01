#!/usr/bin/env bash
# Builds the PS5 app on Linux or WSL (Ubuntu 24.04). Result: dist/PPSA99701
# Needs: clang-18 lld-18 llvm-18 ninja-build pkg-config python3 wget unzip make
# The first run downloads the public PS5 payload SDK, zlib and the PacBrew libraries (about 350 MB)
# into .deps/, each checked against its SHA-256.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
cd "$(dirname "$0")"
# This scaler mode copies its own machine code, which a PS5 answers by killing the app.
if grep -rn "SWS_FAST_BILINEAR" src; then echo "FAIL: fast bilinear scaling crashes on a PS5" >&2; exit 1; fi
bash tools/setup-native-dependencies.sh

# The room helper needs the newer SDK: its start-up code knows more firmwares.
helper=.deps/helper-sdk
if [ ! -x $helper/ps5-payload-sdk/bin/prospero-clang ]; then
  mkdir -p $helper
  [ -f $helper/sdk.zip ] || wget -q https://github.com/ps5-payload-dev/sdk/releases/download/v0.50/ps5-payload-sdk.zip -O $helper/sdk.zip
  echo "2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2  $helper/sdk.zip" | sha256sum -c -
  unzip -q -o $helper/sdk.zip -d $helper
fi
$helper/ps5-payload-sdk/bin/prospero-clang -std=c11 -O2 -Wall -Wextra -Werror -Wl,--build-id=none \
  -o assets/gateway.elf helper/gateway.c
$helper/ps5-payload-sdk/bin/prospero-strip assets/gateway.elf
python3 tools/validate-elevation-helper.py assets/gateway.elf

export USE_CCACHE=0
[ -f runtime/libc.prx ] || bash tools/rebuild-libc.sh
cp LICENSE THIRD_PARTY_NOTICES.md assets/
export PACBREW_PACKAGES="libavformat libavcodec libswscale libswresample libavutil libcurl"
export PACBREW_STATIC_ARCHIVES="lib/libminiupnpc.a lib/libsmb2.a"
bash tools/build.sh Folder
