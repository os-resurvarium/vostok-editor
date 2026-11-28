# Third-party notices

Vostok Editor includes the following work by others. Their licences apply to those parts only; everything else is
under the Mozilla Public License 2.0 (`LICENSE`). The full texts sit next to the code in `external/`; the release
package holds the same files (fonts under `fonts/`, the others under `external/`).

## Python 3.13.17 (release package only)

Python Software Foundation License Version 2, Copyright (c) 2001 Python Software Foundation; All Rights Reserved.
The release package ships python.org's Windows embeddable package (x64) unmodified in `python/`, to run the bake and
play test tools. Its `python/LICENSE.txt` holds the full licence and those of the libraries in that build (bzip2,
libffi, OpenSSL, SQLite, xz, zlib and others) and of the Microsoft runtime files (`vcruntime140*.dll`). Not in this
repository: `scripts/package.py` downloads it and checks its SHA-256.

## Dear ImGui 1.91.5 (docking branch)

MIT licence, Copyright (c) 2014-2024 Omar Cornut. Full text: `external/imgui/LICENSE.txt`. Compiled in, with its
Direct3D 11 and Win32 backends and `imgui_stdlib`.

## stb

Public domain, or MIT at your choice (the text ends each file).

- `stb_vorbis` v1.23 by Sean Barrett: the Ogg Vorbis decoder (`external/stb/stb_vorbis.c`).
- `stb_truetype`, `stb_rect_pack` and `stb_textedit`, as bundled with Dear ImGui (`external/imgui/imstb_*.h`).

## IconFontCppHeaders

zlib licence, Copyright (c) 2017 Juliette Foucaut and Doug Binks. Full text:
`external/IconFontCppHeaders/licence.txt`. `IconsLucide.h` holds the icon names, made from Lucide 1.17.0.

## Lucide icons

ISC licence, Copyright (c) 2026 Lucide Icons and Contributors; the icons derived from Feather are MIT. Full text:
`external/fonts/lucide/LICENSE`. Shipped unmodified as `fonts/lucide/lucide.ttf`.

## Fonts

SIL Open Font Licence 1.1, shipped whole and unmodified, each with its licence file:

- Play, Copyright (c) 2011 Jonas Hecksher, Playtypes, e-types AS (`external/fonts/play/OFL.txt`)
- PT Mono, Copyright (c) 2011 ParaType Ltd. (`external/fonts/ptmono/OFL.txt`)
- Russo One, Copyright (c) 2011-2012 Jovanny Lemonad (`external/fonts/russoone/OFL.txt`)
