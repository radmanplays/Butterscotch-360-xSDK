# Third-party notices

Butterscotch itself is licensed under the GNU Affero General Public License v3
(see `LICENSE`). This file records the licenses of third-party code that is
vendored in this tree or linked by the Xbox 360 port. Keep it in sync with
`vendor/` and with `deps/xsdk.rev`.

| Component | Path | License | Upstream |
|---|---|---|---|
| bzip2 1.0.8 | `vendor/bzip2/` | bzip2 license (see `vendor/bzip2/LICENSE`) | <https://sourceware.org/pub/bzip2/> |
| Box2D | `vendor/box2d/` | MIT (`vendor/box2d/LICENSE`) | <https://github.com/erincatto/box2d> |
| miniz | `vendor/miniz/` | MIT (`vendor/miniz/LICENSE`) | <https://github.com/richgel999/miniz> |
| mojoAL | `vendor/mojoal/` | zlib (`vendor/mojoal/LICENSE.txt`) | <https://github.com/icculus/mojoAL> |
| pl_mpeg | `vendor/pl_mpeg/` | MIT (`vendor/pl_mpeg/LICENSE`) | <https://github.com/phoboslab/pl_mpeg> |
| stb (image, ds, vorbis) | `vendor/stb/` | public domain / MIT as declared in each header | <https://github.com/nothings/stb> |
| miniaudio | `vendor/miniaudio/miniaudio.h` | public domain or MIT-0, as declared at the end of the file | <https://github.com/mackron/miniaudio> |
| sha1 | `vendor/sha1/` | public domain | <https://github.com/steve-graham/sha1> |
| md5 | `vendor/md5/` | RSA Data Security license, as stated in `md5.h` | <https://www.openssl.org/> |
| base64 | `vendor/base64/` | public domain (WEI Zhicheng) | <https://github.com/aklomp/base64> |
| Wuffs | `vendor/wuffs/wuffs-v0.4.c` | Apache-2.0 or MIT, at your option | <https://github.com/google/wuffs> |
| tinyfiledialogs | `vendor/tinyfd/` | zlib (`SPDX-License-Identifier: Zlib` in the header) | <https://sourceforge.net/projects/tinyfiledialogs/> |
| glad | `vendor/glad/` | MIT; generated loader, Khronos headers MIT | <https://github.com/Dav1dde/glad> |
| ps3gl headers | `vendor/ps3gl/` | MIT (Khronos GL/GLES headers) | <https://github.com/KhronosGroup/OpenGL-Registry> |
| SDL Game Controller DB | `vendor/gamecontrollerdb.txt` | zlib (SDL_GameControllerDB) | <https://github.com/mdqinc/SDL_GameControllerDB> |
| JetBrains Mono ExtraBold | `src/default_font/` | SIL Open Font License 1.1 (`src/default_font/OFL.txt`) | <https://github.com/JetBrains/JetBrainsMono> |

The Xbox 360 build links [xSDK](https://github.com/xenosworks/xsdk) at the
revision recorded in `deps/xsdk.rev`; xSDK has its own license and is not
vendored here. The cross toolchain is likewise fetched and built separately.
No Microsoft SDK binaries are redistributed: the build produces a title that
runs against the console's own kernel exports.

Commercial-game fixtures that upstream CI downloads from a private bundle
are deliberately not committed here. The test suite skips them unless that
bundle is configured (`.github/workflows/tests.yml`).
