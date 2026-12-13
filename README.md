# ABOUT

_dhewm 3_ is a _Doom 3_ GPL source port. **This fork runs on macOS, Windows, Linux and
in the browser (WebAssembly)**, on the [eacp](https://github.com/eyalamirmusic/eacp)
platform layer, and renders through Metal, Direct3D 12, Vulkan and WebGPU rather than
OpenGL. Its step-by-step record lives in git history at `git show b2212f9:plan.md`.

**This fork is hosted at:** https://github.com/eyalamirmusic/dhewm3

**Play the Doom 3 demo in your browser:** https://eyalamirmusic.github.io/dhewm3/ (needs WebGPU)

## Supported platforms

| Platform | Renderer | Sys_ layer | Status |
| -------- | -------- | ---------- | ------ |
| macOS 11.0+ (arm64, x86_64, universal) | Metal | `sys/posix/` + `sys/eacp/Platform-Apple.mm` | supported, tested; not built by CI |
| Windows 10+ (x86_64, arm64) | Direct3D 12 | `sys/win32/` | supported, tested; not built by CI |
| Linux (X11 or Wayland) | Vulkan | `sys/posix/` | supported, tested; not built by CI |
| Web (wasm32, Emscripten) | WebGPU | `sys/posix/` + `sys/web/` | built and deployed by CI |

eacp owns the window, the input, the GPU and the main loop on all four, and
`sys/eacp/Sys.cpp` is the Sys_ layer they share on top of it (paths, directories, game
libraries, clipboard, URLs, processes, the fatal-error alert); only what eacp has no
word for (the clock, crash handlers, the terminal, sockets) differs per platform. CI ([.github/workflows/pages.yml](.github/workflows/pages.yml))
builds only the web version and publishes it to GitHub Pages; the native builds are not
built by CI. Any other platform is rejected at configure time.

The goal of _dhewm 3_ is bring _DOOM 3_ to all suitable platforms.

Bugs present in the original _DOOM 3_ will be fixed (when identified) without
altering the original gameplay.

The links below are **upstream** dhewm3's. Upstream's releases, FAQ and issue tracker
are about upstream's OpenGL builds, not this fork.

**The official homepage is:** https://dhewm3.org

**Mods supported by dhewm3:** https://dhewm3.org/mods.html

**Mod SDK for dhewm3:**  https://github.com/dhewm/dhewm3-sdk

**Upstream is hosted at:** https://github.com/dhewm

**Download the latest release:** https://github.com/dhewm/dhewm3/releases/latest

**Consult the FAQ at:** https://github.com/dhewm/dhewm3/wiki/FAQ

**Report bugs here:** https://github.com/dhewm/dhewm3/issues


# CHANGES

Compared to the original _DOOM 3_, the changes of _dhewm 3_ worth mentioning are:

- 64-bit port
- [eacp](https://github.com/eyalamirmusic/eacp) for low-level OS support and input handling,
  and Metal / Direct3D 12 / Vulkan / WebGPU for rendering, in place of upstream's
  platform layer and OpenGL renderer. There is one renderer, not several: the shaders are
  written once against eacp's shader graph and it emits each backend's shading language.
- Two sound backends, chosen at configure time with `DHEWM3_SOUND_BACKEND`:
  - `MakeASound` (the default): Doom 3's own software mixer, revived, with a software
    EAX reverb, played through [MakeASound](https://github.com/eyalamirmusic/MakeASound)'s
    device I/O. It does not need or link OpenAL.
  - `OpenAL`: OpenAL Soft doing the mixing, spatialization (with HRTF) and EFX reverb
    (EAX-like sound effects on all platforms/hardware).
- A browser build: WebAssembly + WebGPU, which streams the free Doom 3 demo into the page,
  keeps settings, savegames and the demo data between visits, and has on-screen touch
  controls on phones and tablets
- Better support for widescreen (and arbitrary display resolutions)
- A build system based on CMake

**Gamepads** come from eacp's `GameInput` on every platform, the browser's Gamepad API
included, and behave as upstream's did, with the stock `gamepad.cfg` bindings applied
when nothing is bound to the pad yet and no rumble; see
[Configuration.md](./Configuration.md#using-gamepads). The web build's touch stick
reuses the gamepad's left stick, so `joy_deadZone` applies to it.

No host has an **early console window**: upstream's Windows build had `win_syscon.cpp`,
a window that showed the log before the renderer came up, and this fork's
`Sys_ShowConsole` is a no-op everywhere. Reading the **terminal** (`in_tty`, with tab
completion and history) is still in `sys/posix/`, so macOS and Linux read the tty they
are started from, when there is one (not when the app is launched from Finder or a
desktop launcher). Windows does not read a terminal, and the web build has no stdin at
all. The game's own console, on the tilde key, is unaffected;
a fatal error puts up a message box on Windows so that it is not silent. The log is
`Documents/My Games/dhewm3/dhewm3log.txt` on Windows,
`Library/Application Support/dhewm3/dhewm3log.txt` on macOS and
`~/.local/share/dhewm3/dhewm3log.txt` (or `$XDG_DATA_HOME/dhewm3/`) on Linux.

See [Changelog.md](./Changelog.md) for upstream dhewm3's more complete changelog (it
does not cover this fork's port; git history does).


# GENERAL NOTES

## Game data and patching

This source release does not contain any game data, the game data is still
covered by the original EULA and must be obeyed as usual.

You must patch the game to the latest version (1.3.1). See the FAQ for details, including
how to get the game data from Steam on Linux or OSX.

Note that the original _Doom 3_ and _Doom 3: Resurrection of Evil_ (together with
_DOOM 3: BFG Edition_, which is *not* supported by dhewm3) are available from the Steam Store at

https://store.steampowered.com/app/208200/DOOM_3/

See https://dhewm3.org/#how-to-install for game data installation instructions.

## Configuration

See [Configuration.md](./Configuration.md) for dhewm3-specific configuration.

## Compiling

This fork builds for **macOS**, **Windows**, **Linux** and the **web** (Emscripten). The
build system is [CMake](http://cmake.org/) 3.21 or newer, and **3.31 or newer** for the
default `MakeASound` sound backend (CMake stops with an error otherwise; use
`-DDHEWM3_SOUND_BACKEND=OpenAL` on an older one). Always configure from the repository
root, not from `neo/`.

Fetched by CMake ([CPM](https://github.com/cpm-cmake/CPM.cmake)) rather than installed:

- [eacp](https://github.com/eyalamirmusic/eacp) (its `develop` branch), the platform layer;
  point `CPM_eacp_SOURCE` at a local checkout to build against one.
- [MakeASound](https://github.com/eyalamirmusic/MakeASound) (its `develop` branch), for the
  default sound backend; `CPM_MakeASound_SOURCE` likewise.

Optional libraries, not part of the tree:

- [OpenAL Soft](https://openal-soft.org/) (Apple's and Creative's OpenAL are made of fail),
  only with `-DDHEWM3_SOUND_BACKEND=OpenAL` (or `-DDHEWM3_BUILD_REVERB_TEST=ON`). Found
  through Homebrew on macOS; on Windows and Linux CMake fetches and builds it, unless it
  finds an installed one first.
- libcurl (optional, required for server downloads)

The build is the usual CMake two-liner, run from the root of the repository:

```
cmake -B build
cmake --build build --parallel
```

The results end up in `build/neo/`: `dhewm3.app` (or `dhewm3.exe`, or `dhewm3` on
Linux), plus the `base` and `d3xp` game libraries next to it. With a multi-config
generator (the Visual Studio one on Windows) they go one level deeper, in
`build/neo/<Config>/`; see [Windows](#windows). The web build is
different, see [Web (WebAssembly)](#web-webassembly) below.

There is no game data in the build. Started without any, dhewm3 downloads the free
Doom 3 demo on its first run instead - 463 MB, with a progress bar in the window -
unpacks `demo00.pk4` into its own Resources folder
(`~/Library/Application Support/dhewm3/Resources` on macOS,
`%APPDATA%\dhewm3\Resources` on Windows,
`~/.local/share/dhewm3/Resources` (or `$XDG_DATA_HOME/dhewm3/Resources`) on Linux),
and runs on that from then on. Pointed at
the retail game, as below, it downloads nothing. The web build streams the same demo
into the page, see below.

To play the full game, point dhewm3 at your own Doom 3 (1.3.1: `base/pak000.pk4` -
`pak008.pk4`). Before downloading the demo it looks in the usual places (Steam's
`steamapps/common/Doom 3`, `/usr/share/games/doom3`, `/Applications/Doom 3`); otherwise
click **Choose your Doom 3 folder...** on the download screen, or use **Use my Doom 3
files...** in the Quick Start panel (F8) or under Settings (F10) > Game Options, which
restarts dhewm3 on it. The folder can be the Doom 3 directory, its `base`, or a Mac
`Doom 3.app`. The choice is kept in `gamedata.txt` next to the config; a `+set fs_basepath`
on the command line still wins. A Resurrection of Evil (`d3xp/`) beside it can be switched
to from the same place. On Linux eacp has no folder dialog yet, so there it is
`+set fs_basepath <your Doom 3 folder>` (or an install in one of the usual places).

Useful options (pass as `-DOPTION=VALUE` to the first command):

| Option | Default | Meaning |
| ------ | ------- | ------- |
| `CMAKE_OSX_ARCHITECTURES` | unset (native) | which architectures to build for |
| `DHEWM3_SOUND_BACKEND` | `MakeASound` | the sound backend: `MakeASound` (software mixer) or `OpenAL` |
| `CMAKE_PREFIX_PATH` | - | where to look for OpenAL Soft |
| `CPM_eacp_SOURCE` | - | build against a local eacp checkout instead of fetching one |
| `CPM_MakeASound_SOURCE` | - | build against a local MakeASound checkout instead of fetching one |
| `DHEWM3_UNITY_BUILD_DEPS` | `ON` for web, `OFF` otherwise | compile the dependencies (not dhewm3 itself) as unity builds |
| `BASE` / `D3XP` | `ON` | build the Doom 3 / Resurrection of Evil game code |
| `HARDLINK_GAME` | `OFF` | link the game code into the executable instead of separate libraries |
| `ASAN` / `UBSAN` | `OFF` | build with the Address / Undefined Behavior Sanitizer |

Run `cmake -LH -B build` for the full list.

### macOS

Install CMake with [Homebrew](https://brew.sh), plus openal-soft if you want the OpenAL
sound backend:

```
brew install cmake
brew install openal-soft   # only for -DDHEWM3_SOUND_BACKEND=OpenAL
```

Homebrew keeps openal-soft keg-only, but CMake finds it anyway - the buildsystem asks
`brew` where it lives.

`CMAKE_OSX_ARCHITECTURES` is set nowhere in this fork, so the two-liner above builds
natively for the machine it runs on, which is what you want while developing. A
**universal** build works: a Release build with `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`
has been built and run locally on Apple Silicon, natively and under Rosetta. Either way
the binaries need macOS 11.0 or newer (`CMAKE_OSX_DEPLOYMENT_TARGET`, `11.0` by default).

Only the OpenAL sound backend (`-DDHEWM3_SOUND_BACKEND=OpenAL`) needs more for a
universal build: a universal OpenAL Soft, since Homebrew ships single-architecture
libraries:

```
cmake -S /path/to/openal-soft -B build-openal -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
      -DCMAKE_INSTALL_PREFIX=$PWD/deps
cmake --build build-openal --parallel && cmake --install build-openal

cmake -B build -DDHEWM3_SOUND_BACKEND=OpenAL -DCMAKE_PREFIX_PATH=$PWD/deps -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build --parallel
```

CMake checks at configure time that OpenAL is universal when you ask for two
architectures, rather than letting the linker fail with something cryptic. CI builds
only the web version
([.github/workflows/pages.yml](.github/workflows/pages.yml)), not the native ones.

Once it's built you can run it right there:

```
./build/neo/dhewm3.app/Contents/MacOS/dhewm3 +set fs_basepath /path/to/your/doom3/
```

*Replace `/path/to/your/doom3/` with the path to your Doom 3 installation - the directory
that contains `base/` with `pak000.pk4` to `pak008.pk4`.*

### Windows

Direct3D 12, so Windows 10 or newer, on x86_64 or arm64. What you need is a C++20
compiler, CMake and Git (CPM uses it to fetch eacp and MakeASound); there are no
dependencies to install, because what the build needs - eacp, MakeASound, and OpenAL
Soft with the OpenAL backend - it fetches and builds itself. MSVC and clang-cl are both
fine. Plain `cmake -B build` picks the Visual Studio generator, which needs no developer
prompt; it is multi-config, so say which configuration to build:

```
cmake -B build
cmake --build build --parallel --config Release
```

`build\neo\Release\dhewm3.exe`, with `base.dll` and `d3xp.dll` beside it (and
`OpenAL32.dll` with the OpenAL backend). Without `--config` it is a Debug build, in
`build\neo\Debug\`. Run it from anywhere:

```
build\neo\Release\dhewm3.exe +set fs_basepath C:\path\to\your\doom3
```

Ninja (`cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release`) works too, but has to be run
from a Visual Studio developer prompt; the output is then in `build\neo\` itself.

It finds the game data on its own if you do not say: next to the executable first, then
a retail install's registry entry, then Steam's. With none of those it downloads the
demo, as above.

The one place the hosts differ that you might notice is `sys/win32/`: it is the
Sys_ layer, the same thirty-odd entry points `sys/posix/posix_main.cpp` answers for
macOS, Linux and the web. Everything above it - the window, the input, the frame, the
renderer - is shared, which is the point of the eacp host.

If the game dies a few seconds into a level with `eacp: no pipeline for state ...`
filling the log, the D3D12 device was removed and the log says why just above it. That
is a graphics driver giving up rather than the game asking for something impossible, and
the way to tell for certain is to run the same binary on Microsoft's software rasterizer:

```
set EACP_D3D12_WARP=1
```

WARP is the D3D12 reference implementation and is far too slow to play on, but it is
right - so anything that misbehaves on a GPU and behaves there is the driver. Virtual
GPUs (Parallels, VMware, some remote-desktop stacks) are where this actually comes up;
see the port's plan at `git show b2212f9:plan.md`, Phase 2 step 11.

### Linux

Vulkan, on X11 or Wayland, through eacp's Linux host. You need a C++20 compiler (GCC or
Clang), CMake, and the development packages eacp's Linux backend builds against -
Vulkan, Wayland (client, protocols, `wayland-scanner`, libdecor), xkbcommon, the xcb
libraries, FreeType, HarfBuzz and fontconfig; eacp's `Docs/Linux.md` and `Dockerfile`
list them. libcurl is optional, as everywhere. Then the two-liner above, and:

```
./build/neo/dhewm3 +set fs_basepath /path/to/your/doom3/
```

Without `fs_basepath` the game data is looked for next to the executable, and with none
there it downloads the demo to `~/.local/share/dhewm3/Resources`, as above. Config and
savegames go to `$XDG_CONFIG_HOME/dhewm3` and `$XDG_DATA_HOME/dhewm3` (`~/.config/dhewm3`
and `~/.local/share/dhewm3` by default).

### Web (WebAssembly)

dhewm3 compiled to wasm32 with [Emscripten](https://emscripten.org/) and drawn with
WebGPU, so it needs a browser with WebGPU; the page checks for it before it starts. It
is single-threaded, with no sockets and no dynamic libraries: the game code is linked
into the executable, and only the base game is built (no Resurrection of Evil). It
plays the free Doom 3 demo, streamed into the page when it
starts; the config, the savegames and the demo data are kept in the browser (IndexedDB)
between visits. On phones and tablets the page draws on-screen touch controls: by
default wherever eacp's `Graphics::primaryPointerIsTouch()` says the primary pointer is a
finger, and always or never with the *Touch: Auto / On / Off* button next to *Full
screen*, the same row in the Quick Start panel, or `in_touchControls` (see
[Configuration.md](./Configuration.md)). The choice is kept with the other settings, and
*delete all stored data* resets it to Auto.

On a desktop browser it can also play the full game from your own copy: the first visit
asks, and **Use my Doom 3 files...** takes the Doom 3 folder, or its nine
`base/pak000.pk4` - `pak008.pk4`, picked or dropped on the page. They are checked, copied
into the browser's private file storage (OPFS, about 1.5 GB; with no OPFS they are used
for that visit only) and read from there on later visits. `?gameData=choose`,
`?gameData=demo` and `?gameData=forget` show the choice again, go back to the demo and
delete the stored files. Phones and tablets get the demo only: the full game does not fit
in the memory their browsers allow a page.

**Delete all stored data**, the link under the start panel, asks first and then deletes
everything the page keeps in the browser: the demo, the settings, the savegames and your
own Doom 3 files. Use it when a setting has left the game unusable, a black screen after
too high a resolution for example. `?clearCache=1` deletes only the stored demo, and
`?clearCache=all` the demo, the settings and the savegames, with no question asked.

This is the build CI makes: [.github/workflows/pages.yml](.github/workflows/pages.yml)
builds it on every push to `master` and deploys it to GitHub Pages, at
https://eyalamirmusic.github.io/dhewm3/. With
[emsdk](https://github.com/emscripten-core/emsdk) installed and activated (CI uses
Emscripten 7.0.0) and Ninja, the same build is:

```
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake" \
  -DEACP_WEB_SINGLE_FILE=OFF
cmake --build build --target dhewm3
```

`build/site/` then holds exactly what a static host serves: `index.html` (from
`neo/sys/web/`), `touch.js`, `GameData.js`, `dhewm3.js` and `dhewm3.wasm`. Serve that folder over
HTTP from `localhost` (any static file server will do) and open it in the browser.

The demo installer's own host sends no CORS headers, so the page fetches it through a
relay: `tools/web-proxy/` is a Cloudflare Worker for exactly that one file, and its
README says how to deploy it. The page fetches from the `DHEWM3_WEB_DEMO_URL` CMake
cache variable (by default the deployed Worker); a `?demoUrl=...` query parameter
overrides it at run time. The relay answers the GitHub Pages origin and `localhost` /
`127.0.0.1`, so a local build works against the default.

## Contributing

Contributions in the form of Pull Requests or by creating (meaningful) bugreports are welcome!

But please note that **only human-written code** is accepted for dhewm3.

#### Do not submit code developed with the assistance of generative "AI"!

... like Microsoft Copilot, Anthropic Claude, ChatGPT, etc.

Don't generate bugreports/issues or comments with "AI" either.

Doing it anyway may get you banned from this project.

This is not open for discussion.

## Back End Rendering of Stencil Shadows

The Doom 3 GPL source code release **did** not include functionality enabling rendering
of stencil shadows via the "depth fail" method, a functionality commonly known as
"Carmack's Reverse".  
It has been restored in dhewm3 1.5.1 after Creative Labs' [patent](https://patents.google.com/patent/US6384822B1/en)
finally expired.

Note that this did not change the visual appearance of the game, and didn't seem to
make a noticeable performance difference (on halfway-recent hardware) either.

## MayaImport

The code for our Maya export plugin is included, if you are a Maya licensee
you can obtain the SDK from Autodesk.


# LICENSE

See COPYING.txt for the GNU GENERAL PUBLIC LICENSE

ADDITIONAL TERMS:  The Doom 3 GPL Source Code is also subject to certain additional terms. You should have received a copy of these additional terms immediately following the terms and conditions of the GNU GPL which accompanied the Doom 3 Source Code.  If not, please request a copy in writing from id Software at id Software LLC, c/o ZeniMax Media Inc., Suite 120, Rockville, Maryland 20850 USA.

EXCLUDED CODE:  The code described below and contained in the Doom 3 GPL Source Code release is not part of the Program covered by the GPL and is expressly excluded from its terms.  You are solely responsible for obtaining from the copyright holder a license for such code and complying with the applicable license terms.

## Dear ImGui

neo/libs/imgui/*

The MIT License (MIT)

Copyright (c) 2014-2024 Omar Cornut

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## PropTree

neo/tools/common/PropTree/*

Copyright (C) 1998-2001 Scott Ramsay

sramsay@gonavi.com

http://www.gonavi.com

This material is provided "as is", with absolutely no warranty expressed
or implied. Any use is at your own risk.

Permission to use or copy this software for any purpose is hereby granted
without fee, provided the above notices are retained on all copies.
Permission to modify the code and to distribute modified code is granted,
provided the above notices are retained, and a notice that the code was
modified is included with the above copyright notice.

If you use this code, drop me an email.  I'd like to know if you find the code
useful.

## Base64 implementation

neo/idlib/Base64.cpp

Copyright (c) 1996 Lars Wirzenius.  All rights reserved.

June 14 2003: TTimo <ttimo@idsoftware.com>

modified + endian bug fixes

http://bugs.debian.org/cgi-bin/bugreport.cgi?bug=197039

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT,
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

## miniz

Linked from eacp (`ThirdParty/miniz`), which this fork builds against; `neo/framework/miniz/minizconf.h` is minizip's.

The MIT License (MIT)

Copyright 2013-2014 RAD Game Tools and Valve Software
Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC

All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

## IO on .zip files using minizip

neo/framework/minizip/*

Copyright (C) 1998-2010 Gilles Vollant (minizip) ( http://www.winimage.com/zLibDll/minizip.html )

Modifications of Unzip for Zip64
Copyright (C) 2007-2008 Even Rouault

Modifications for Zip64 support
Copyright (C) 2009-2010 Mathias Svensson ( http://result42.com )

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.

## MD4 Message-Digest Algorithm

neo/idlib/hashing/MD4.cpp

Copyright (C) 1991-2, RSA Data Security, Inc. Created 1991. All
rights reserved.

License to copy and use this software is granted provided that it
is identified as the "RSA Data Security, Inc. MD4 Message-Digest
Algorithm" in all material mentioning or referencing this software
or this function.

License is also granted to make and use derivative works provided
that such works are identified as "derived from the RSA Data
Security, Inc. MD4 Message-Digest Algorithm" in all material
mentioning or referencing the derived work.

RSA Data Security, Inc. makes no representations concerning either
the merchantability of this software or the suitability of this
software for any particular purpose. It is provided "as is"
without express or implied warranty of any kind.

These notices must be retained in any copies of any part of this
documentation and/or software.

## MD5 Message-Digest Algorithm

neo/idlib/hashing/MD5.cpp

This code implements the MD5 message-digest algorithm.
The algorithm is due to Ron Rivest.  This code was
written by Colin Plumb in 1993, no copyright is claimed.
This code is in the public domain; do with it what you wish.

## CRC32 Checksum

neo/idlib/hashing/CRC32.cpp

Copyright (C) 1995-1998 Mark Adler

## stb_image and stb_vorbis

neo/renderer/stb_image.h
neo/sound/stb_vorbis.h

Used to decode JPEG and OGG Vorbis files.

from https://github.com/nothings/stb/

Copyright (c) 2017 Sean Barrett

Released under MIT License and Unlicense (Public Domain)
