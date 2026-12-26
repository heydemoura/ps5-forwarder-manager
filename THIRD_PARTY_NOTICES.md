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
| [ArkSama/PS5-Lapy-JB-Daemon](https://github.com/ArkSama/PS5-Lapy-JB-Daemon) | Original Lapy project and owned-root design |
| [mpereiraesaa/PS5-Lapy-JB-Daemon](https://github.com/mpereiraesaa/PS5-Lapy-JB-Daemon) | Exact-title one-shot helper and cooperative elevation protocol |
| [Thealexbarney/LibAtrac9](https://github.com/Thealexbarney/LibAtrac9) | Software ATRAC9 decoder (MIT) vendored in `src/third_party/libatrac9/`, used to play a forwarder's selection music in the edit screen's live preview; the encoder shares its code tables |
| [BlackBearRevived/ps5-at9-converter](https://github.com/BlackBearRevived/ps5-at9-converter) | The ATRAC9 encoder and the loudness and resampling steps before it (BlackBearReloaded, GPL-3.0-or-later), ported in `src/audio/at9_encode.cpp`, `loudness.cpp` and `music_file.cpp` |
| [elripalda/psgfx](https://github.com/elripalda/psgfx) | C++ version of that encoder (GPL-3.0-or-later), the port's starting point |
| [lieff/minimp3](https://github.com/lieff/minimp3) | MP3 decoder (CC0) vendored in `src/third_party/minimp3/`, used to convert selection music |
| [mackron/dr_libs](https://github.com/mackron/dr_libs) | `dr_flac`, FLAC decoder (public domain or MIT-0) vendored in `src/third_party/dr_libs/`, used to convert selection music |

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

## Bundled PS5-Lapy-JB-Daemon helper

Forwarder Manager's build (`APP_LAPY_HELPER=1`, the default) and the
sandbox-elevation example fetch
[mpereiraesaa's PS5-Lapy-JB-Daemon](https://github.com/mpereiraesaa/PS5-Lapy-JB-Daemon)
at commit `b48b7d7236eca25c7b9dfd6c040c763ae05dde80`, invokes its unmodified
`owned-helper` target for the selected application's exact title and packages
the generated helper ELF as `lapy.elf`, with its manifest and Lapy's MIT
license (`licenses/Lapy-MIT.txt`), in every release ZIP. The shared protocol header
published upstream is LGPL-2.1-or-later; this repository's application-side
wire implementation is GPL-3.0-or-later.

Lapy was created by
[ArkSama / Team PHU](https://github.com/ArkSama/PS5-Lapy-JB-Daemon). Credit
belongs to ArkSama, mpereiraesaa and the Lapy contributors. No Lapy kernel
source is copied or modified here.

The helper build also uses the pinned `ps5log/1` header from
[mpereiraesaa/ps5-agc-gears](https://github.com/mpereiraesaa/ps5-agc-gears/tree/1ae1f9182abd2770c131b97419034fb85173c2dc/native/ps5log),
GPL-3.0-or-later, and the official PS5 Payload SDK v0.42 (the first release
whose startup supports firmware 13.60). Those build inputs remain under ignored
`.deps/lapy/`, separate from the application's own copy of the SDK.

## Optional PacBrew dependencies

When selected through `PACBREW_*` build variables, the build downloads the prebuilt ports image
from [ps5-payload-dev/pacbrew-repo](https://github.com/ps5-payload-dev/pacbrew-repo)
release `v0.40.2`, verifies its published SHA-256, and extracts only the
`target/user/homebrew` prefix under ignored `.deps/pacbrew/`. It does not
replace the pinned SDK or install files globally. PacBrew recipes and every
linked third-party library retain their upstream licenses; applications must
review those terms before redistribution.

The update-check example (`make update-check-example`) selects `libcurl`, which
statically links these PacBrew libraries into the example title. Its build
output stays under ignored `dist/` and is not distributed by this repository; an
application that ships the update check ships them and must carry their notices:

| Component | Version in PacBrew v0.40.2 | License |
| --- | --- | --- |
| [libcurl](https://curl.se/) | 8.18.0 | curl license (MIT/X derivative) |
| [OpenSSL](https://www.openssl.org/) | 3.5.2 | Apache License 2.0 |
| [zlib](https://zlib.net/) | 1.3.2 | zlib license |
| [zstd](https://github.com/facebook/zstd) | 1.5.6 | BSD-3-Clause (dual-licensed with GPL-2.0) |
| [libpsl](https://github.com/rockdaboot/libpsl) | 0.21.5 | MIT; built-in Public Suffix List data MPL-2.0 |

`examples/update-check/console_curl.c`, which makes these libraries run in a
native title, is original BlackBearReloaded code (GPL-3.0-or-later), taken from
the ProsperoRadio and ProsperoLichess projects. Its `gmtime_r` follows Howard
Hinnant's public-domain `civil_from_days` algorithm.

## Vendored miniz

`third_party/miniz/` holds [miniz](https://github.com/richgel999/miniz) 3.0.2
(commit `293d4db1b7d0ffee9756d035b9ac6f7431ef8492`), MIT, unmodified, with its
`LICENSE`; `SOURCE.json` records each file's SHA-256. Only the self-update
helper (`examples/self-update-helper`) and its host test link it; an
application that ships that helper ships miniz and must carry its notice. The
helper's archive validation and file helpers are original BlackBearReloaded
code (GPL-3.0-or-later), taken from the ProsperoStore project.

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

## Original presentation assets

The BlackBear icon, selection artwork, and default selection track
`sce_sys/snd0.at9` are original assets supplied by BlackBearReloaded, Copyright
(C) 2026 BlackBearReloaded, and distributed under GPL-3.0-or-later. The track
is titled `Night Drive`.

No proprietary runtime module, encryption key, or game file is included.

## ps5fwdgen additions

This application is a native port of the web tool
[ps5-forwarder.mph.am](https://ps5-forwarder.mph.am/) by Martin Pham. The
forwarder template (`assets/forwarder-template/eboot.bin` and
`sce_module/libc.prx`) and the generated `forwarder.json` / `param.json`
layout follow that project's format; the shared launcher binaries are
distributed by it and are not built here. The BC7 DDS and 512x512 PNG image
encoders in `src/fwd/image.cpp` are a C++ transcription of that site's
client-side encoder.

The companion runtime, [ps5-app-launcher](https://github.com/MartinPham/ps5-app-launcher),
must be loaded on the console for a forwarder tile to launch its target.

| Project | Role |
| --- | --- |
| [blackbearreloaded/ps5-homebrew-ui](https://github.com/blackbearreloaded/ps5-homebrew-ui) | OpenGL UI kit (`src/{gfx,ui,audio,core,runtime,platform/ps5}`, baked fonts, sound sets); GPL-3.0-or-later |
| [blackbearreloaded/ps5-opengl](https://github.com/blackbearreloaded/ps5-opengl) | OpenGL 4.6 runtime for PS5, fetched to `.deps/ps5-opengl/` |
| [nothings/stb](https://github.com/nothings/stb) | `stb_image`, `stb_image_write`, `stb_image_resize2` (public domain / MIT), in `third_party/stb/` |
| [SteamGridDB](https://www.steamgriddb.com/) | Game artwork, via its public API v2 with a user-supplied key |
| [curl](https://curl.se/) / [OpenSSL](https://www.openssl.org/) | HTTPS client for SteamGridDB, linked from PacBrew |
| [darkxex/SwanStationPS5](https://github.com/darkxex/SwanStationPS5) | `src/fwd/psx_library.cpp` follows its game library rules (`src/main.c`, `src/library.c`, `src/covers.c`): the folders it scans, the image it starts a game from, its titles and covers; GPL-3.0-or-later |
| [FAAD2](https://github.com/knik0/faad2) | AAC decoder for the theme-music preview (`src/audio/mp4_aac.cpp`), linked from PacBrew; GPL-2.0-or-later |
| [OMGDuke/SDH-GameThemeMusic](https://github.com/OMGDuke/SDH-GameThemeMusic) | The theme-music search follows its approach (search "<game> Theme Music", pick the best audio-only stream); no code is copied |
| [YouTube](https://www.youtube.com/) | Theme-music search and audio, via its InnerTube API (`src/net/youtube.cpp`); the client settings follow [yt-dlp](https://github.com/yt-dlp/yt-dlp)'s `visionos` client |
| [BrinooTk/PS5X360](https://github.com/BrinooTk/PS5X360) | `src/fwd/x360_library.cpp` follows its library scan, default game folders and STFS package header reading (`src/launcher.cpp`, `include/xbox360ps5/game_paths.hpp`), to list the games it finds; MIT, Copyright (c) 2026 Xbox360PS5 contributors |

The pinned ps5-opengl SDK 1.0.0 archive is downloaded from the
[MyLuxy/overdrive-deps mirror](https://github.com/MyLuxy/overdrive-deps/releases/tag/ps5-opengl-v1.0.0)
because the original repository is unavailable. The original archive and SDK
manifest SHA-256 pins are retained.

Artwork fetched from SteamGridDB is contributed by its community and belongs to
its uploaders; it is used here only to build a personal home-screen tile. Music
fetched from YouTube belongs to its rights holders; the app keeps only a short
clip, as a personal tile's selection music.
