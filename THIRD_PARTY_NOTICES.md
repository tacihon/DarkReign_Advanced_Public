# Third-Party Notices and Legal Disclaimer

## Trademark and Asset Notice

*Dark Reign: The Future of War* and related names, trademarks, artwork, maps,
audio, video, and commercial middleware are the property of their respective
owners (including Activision and Auran). This project is an independent
reverse-engineering and preservation effort and is not affiliated with,
endorsed by, or supported by Activision or Auran.

This repository does **not** distribute commercial game assets, maps, audio,
middleware DLLs, the original
`dkreign.exe` binary, or static data extracted from `dkreign.exe`. Building and
running `dkreign-re.exe` requires your own legitimate copy of *Dark Reign*
v1.4 (for example, the GOG release) to generate `src/re/dk_data.cpp` locally and
provide runtime assets.

---

## Bundled Third-Party Software

### zlib 1.0.4 (`src/re/third_party/zlib-1.0.4/`)

Licensed under the zlib License:

```text
Copyright (C) 1995-1996 Jean-loup Gailly and Mark Adler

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
```

---

## External Build & Runtime Dependencies (Fetched Locally, Not Bundled)

- **Microsoft Detours 4.0.1** (fetched by `tools/project.py` for the comparison
  harness) — MIT License. Copyright (c) Microsoft Corporation.
- **SDL3 (`release-3.4.22`)** (fetched by `tools/project.py` and statically
  linked) — [zlib License](https://github.com/libsdl-org/SDL/blob/release-3.4.22/LICENSE.txt).
  It is built with DirectX and the SDL renderers disabled; only the OpenGL
  window path is used.
- **SDL3_mixer (`release-3.2.6`)** (statically linked for WAV and Ogg Vorbis) —
  [zlib License](https://github.com/libsdl-org/SDL_mixer/blob/release-3.2.6/LICENSE.txt).
  Its built-in Ogg backend uses `stb_vorbis`; see the license at the end of
  `src/stb_vorbis/stb_vorbis.h` in the pinned source.
- **libsmacker (`76094fb9c8e98bd5fac982c504e8d9aeff3ece01`)** (statically linked) —
  [LGPL 2.1](https://github.com/greg-kennedy/libsmacker/blob/76094fb9c8e98bd5fac982c504e8d9aeff3ece01/COPYING).
  `tools/patches/libsmacker-bounded-records.patch` is applied locally. The
  local test package does not provide the source and relinking materials
  required to redistribute a statically linked build.
- **ANet 0.10** (Activision / Dan Kegel) — LGPL 2.1 or later. Fetched by
  `tools/project.py`, patched with `tools/patches/anet-0.10-win64-static.patch`,
  and statically linked with its UDP drivers. Redistribution of the resulting
  binary must satisfy the LGPL source and relinking requirements.
- **cnc-ddraw** (fetched by `tools/project.py deploy` for Windows Sandbox
  baseline and hybrid display compatibility) — zlib / MIT License.
