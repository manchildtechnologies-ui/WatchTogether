# Third-party notices

## Credits and acknowledgements

| Project | Role |
| --- | --- |
| [ps5-payload-dev/sdk](https://github.com/ps5-payload-dev/sdk) | Public PS5 headers, libc++ headers, sysroot, and Clang target support |
| [ps5-payload-dev/pacbrew-repo](https://github.com/ps5-payload-dev/pacbrew-repo) | Optional prebuilt PS5 ports and static libraries |
| [SvenGDK/SharpProspero](https://github.com/SvenGDK/SharpProspero) | Source of the ELF converter and FSELF writer in `tooling/native/` (GPL-3.0) |
| [SvenGDK/UFS2Tool](https://github.com/SvenGDK/UFS2Tool) | Optional UFS2 `.ffpkg` generation |
| [PSBrew/MkPFS](https://github.com/PSBrew/MkPFS) | Optional compressed `.ffpfsc` generation |
| [sinajet/PSFFPKG](https://github.com/sinajet/PSFFPKG) | Public `.ffpkg` procedure used as a format reference |
| [LLVM/Clang](https://github.com/llvm/llvm-project) | Native compiler |
| [GoogleTest](https://github.com/google/googletest) | Pinned host-only C++ unit-test framework |
| [zlib](https://zlib.net/) | Pinned source-built compression library used by the host FSELF tool |
| [Microsoft DirectXTex](https://github.com/microsoft/DirectXTex) | `texconv` presentation-image preparation |
| [FFmpeg](https://ffmpeg.org/) | Developer-supplied selection-audio preparation |
| [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) | Directory-style deployment and hardware validation |

## Native build dependencies

The application build uses LLVM/Clang/lld, zlib 1.3.2, and the public
[PS5 payload SDK](https://github.com/ps5-payload-dev/sdk). The bootstrapper
downloads SDK v0.42 after verifying SHA-256
`8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da`.
It downloads zlib 1.3.2 from the upstream source archive after verifying
SHA-256 `bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16`
and compiles its static archive locally. Both dependencies remain under ignored
`.deps/native/`, retain their upstream licenses, and are not distributed by
this repository. No Sony SDK file is included.

The room helper (`helper/gateway.c`, shipped as `assets/gateway.elf`) is built with, and contains the
start-up code of, the same [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) at v0.50 (GPL-3.0).

Target C++ compilation uses the LLVM libc++ headers distributed by the public
SDK. Those headers retain the Apache-2.0 WITH LLVM-exception license recorded
upstream. The application does not redistribute or dynamically load the
complete libc++ or libc++abi archives.

The PS5 ELF converter and FSELF writer in `tooling/native/` are derived from
[SharpProspero](https://github.com/SvenGDK/SharpProspero), Copyright (C) 2026
SvenGDK, GPL-3.0, and were translated to C++ and modified by BlackBearReloaded.

## Host test dependency

The host unit-test target downloads
[GoogleTest](https://github.com/google/googletest) 1.17.0 after verifying
SHA-256 `65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c`.
It remains under ignored `.deps/test/`, retains its BSD-3-Clause license, and
is not linked into any PS5 application, runtime, or package artifact.

## Optional PacBrew dependencies

When selected through `PACBREW_*` build variables, the build downloads the prebuilt ports image
from [ps5-payload-dev/pacbrew-repo](https://github.com/ps5-payload-dev/pacbrew-repo)
release `v0.40.2`, verifies its published SHA-256, and extracts only the
`target/user/homebrew` prefix under ignored `.deps/pacbrew/`. It does not
replace the pinned SDK or install files globally. PacBrew recipes and every
linked third-party library retain their upstream licenses; applications must
review those terms before redistribution.

## Optional UFS2Tool dependency

When `.ffpkg` output is requested, the platform bootstrapper fetches
[SvenGDK/UFS2Tool](https://github.com/SvenGDK/UFS2Tool) at commit
`b5307a60d5b4e3a68ba680e0e33cfadf05017c77` into the ignored
`.deps/UFS2Tool` cache and builds it with the host .NET SDK. UFS2Tool is
BSD-2-Clause software and is not distributed by this repository.

## Optional MkPFS dependency

When `.ffpfsc` output is requested, the platform bootstrapper fetches
[PSBrew/MkPFS](https://github.com/PSBrew/MkPFS) at commit
`6cb8313dfe0c988ac52617794553f343243d3a56` into the ignored `.deps/MkPFS`
cache and installs its Python dependencies into an ignored virtual environment
there. MkPFS and its dependencies retain their own licenses and are not
distributed by this repository.

## Independently authored runtime shim

`tooling/native/libc_builder.cpp` and the manifests under
`tooling/native/runtime/` are independently authored for this project and
licensed under GPL-3.0-or-later. The generated `runtime/libc.prx` contains
project-authored compatibility stubs, startup code, and semantic loader
metadata. It contains no Sony runtime implementation.

Original ps5-native-app-boilerplate code is Copyright (C) 2026
BlackBearReloaded and licensed under GPL-3.0-or-later. Source and script files
carry matching SPDX identifiers.

## Watch Together

Linked into `eboot.bin` from the PacBrew v0.40.2 prebuilt libraries: FFmpeg
(with x264 and other GPL parts, so the app as a whole is GPL-3.0-or-later),
curl, OpenSSL, zlib, zstd, bzip2, xz/lzma, libiconv, libpsl and
[MiniUPnPc](https://miniupnp.tuxfamily.org/) (BSD-3-Clause).

- `src/third_party/stb_truetype.h`: Sean Barrett / RAD Game Tools, public
  domain or MIT, in the slightly modified Dear ImGui copy.
- `assets/Inter-*.ttf`: the Inter typeface, SIL Open Font License 1.1
  (`assets/Inter-LICENSE.txt`).
- `assets/avatars.jpg`: drawn for this app by `art/make-avatars.mjs`.
- `assets/ui/*` and the last 18 pictures in `assets/avatars.jpg`: made by `art/make-ui.py` from the
  screen designs `art/ui-*.webp`, supplied by the app's owner.
- `assets/over.jpg`: made from `art/party-over.webp`, supplied by the app's owner.
- `assets/intro.mp4`, `sce_sys/icon0.png` and `sce_sys/pic0.dds`/`pic1.dds`: supplied by the app's owner.
- `assets/cacert.pem`: Mozilla's CA list as published by the curl project (MPL-2.0).
- The YouTube, networking and log code started as parts of Stackfall.

This is an independent, non-commercial homebrew project. It is not made, endorsed or supported by
Sony Interactive Entertainment, YouTube or Google. PlayStation, PS5 and DualSense are trademarks of
Sony Interactive Entertainment; YouTube is a trademark of Google LLC.

No proprietary runtime module, encryption key, or game file is included.

## libsmb2

Watch Together reads shared folders with [libsmb2](https://github.com/sahlberg/libsmb2) 6.1.0,
Copyright (C) Ronnie Sahlberg and contributors, LGPL-2.1-or-later, linked statically from the
PacBrew ports image above. This application is GPL-3.0-or-later, so it can be rebuilt with another
version of the library from its own source.
