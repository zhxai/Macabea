# Third-Party Notices

Macabéa is copyright (c) 2027, H. Zhan, and is licensed under the GNU General
Public License, version 3 or later (GPL-3.0-or-later). The full text is in
`LICENSE`. The third-party components listed below keep their own licenses;
every one of them is compatible with GPLv3.

This file summarizes the components used by the Windows build and where their
full license texts are kept. The corresponding notice and license files are
included with the Windows binary distribution next to `Macabea.exe`.

## RaTeX

- **Used for:** LaTeX formula typesetting through `ratex_ffi.dll` (RaTeX 0.1.16).
- **License:** MIT.
- **Copyright:** Copyright (c) erweixin.
- **Full license text:** `licenses/RaTeX-LICENSE`.

## Pygments

- **Used for:** offline syntax lexer definitions in `resources/lexers.dat`.
- **License:** BSD-2-Clause.
- **Copyright:** Copyright (c) 2006-2022 by the respective authors (see
  `licenses/Pygments-AUTHORS`).
- **Full license text:** `licenses/Pygments-LICENSE`.

## KaTeX fonts

- **Used for:** formula glyph fonts bundled in `resources/fonts/KaTeX_*.ttf`
  (21 TrueType files, unmodified, about 550 KB).
- **License:** SIL Open Font License, version 1.1.
- **Copyright:** KaTeX authors (https://github.com/KaTeX/KaTeX); the provenance
  note is `resources/fonts/FONT_NOTICE.txt`.
- **Full license text:** `licenses/KaTeX-OFL-1.1.txt` (also
  `resources/fonts/OFL.txt`).

## PCRE2

- **Used for:** regular expression parsing in syntax highlighting; the Windows
  build links `libpcre2-8-0.dll` (PCRE2 10.50).
- **License:** BSD-3-Clause WITH PCRE2-exception.
- **Copyright:** Copyright (c) 1997-2007 University of Cambridge; Copyright
  (c) 2007-2024 Philip Hazel; PCRE2 JIT and stack-less JIT (sljit) copyright
  (c) 2009-2024 Zoltan Herczeg; other contributors retain their respective
  copyrights.
- **Full license text:** `licenses/PCRE2-LICENSE.md`.

## FLTK

- **Used for:** GUI toolkit; the Windows build links `libfltk-1.4.dll` and
  `libfltk_images-1.4.dll` (FLTK 1.4.5).
- **License:** GNU Library General Public License (LGPL) v2 with the FLTK
  exceptions.
- **Copyright:** Copyright 1998-2026 by Bill Spitzak and others.
- **Attribution:** Macabéa is based in part on the work of the FLTK project
  (https://www.fltk.org).
- **Full license text:** `licenses/FLTK-COPYING`.

## FreeType

- **Used for:** font rasterisation and metrics; links `libfreetype-6.dll`
  (FreeType 2.15.0).
- **License:** FreeType Project License (FTL), or GNU GPL version 2.
- **Copyright:** Copyright 1996-2026 by David Turner, Robert Wilhelm, Werner
  Lemberg and the FreeType contributors.
- **Full license texts:** `licenses/FreeType-FTL.TXT` and
  `licenses/FreeType-GPLv2.TXT`.

## libpng

- **Used for:** PNG decoding; links `libpng16-16.dll` (libpng 1.6.59).
- **License:** PNG Reference Library License version 2.
- **Copyright:** Copyright 1995-2025 the PNG Reference Library Authors;
  Copyright 2000-2019 Willem van Schaik and contributors.
- **Full license text:** `licenses/libpng-LICENSE`.

## libjpeg-turbo

- **Used for:** JPEG decoding; links `libjpeg-8.dll` (libjpeg-turbo 3.2.2).
- **License:** Independent JPEG Group (IJG) License and BSD-3-Clause; parts
  carry the zlib license.
- **Copyright:** Copyright (C) 1991-1998, Thomas G. Lane; Copyright (C) 2009-2025,
  D. R. Commander; Copyright (C) 2015, 2020, Google, Inc.; Copyright (C) 2015,
  Mozilla Foundation; and others listed in the license.
- **Full license text:** `licenses/libjpeg-turbo-LICENSE.md`.

## zlib

- **Used for:** DEFLATE compression; links `zlib1.dll` (zlib 1.4).
- **License:** zlib License.
- **Copyright:** Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler.
- **Full license text:** `licenses/zlib-LICENSE`.

## bzip2

- **Used for:** bzip2 decompression; links `libbz2-1.dll` (bzip2 1.0.8).
- **License:** bzip2 License (BSD-style).
- **Copyright:** Copyright (C) 1996-2024 Julian R Seward and contributors.
- **Full license text:** `licenses/bzip2-LICENSE`.

## Brotli

- **Used for:** Brotli decompression; links `libbrotlidec.dll` and
  `libbrotlicommon.dll` (Brotli 1.2.1).
- **License:** MIT.
- **Copyright:** Copyright (c) 2009, 2010, 2013-2016 by the Brotli Authors.
- **Full license text:** `licenses/brotli-LICENSE`.

## HarfBuzz

- **Used for:** text shaping; links `libharfbuzz-0.dll` (HarfBuzz 15.2.0).
- **License:** "Old MIT" license.
- **Copyright:** Copyright (c) 2010-2022 Google, Inc., Ebrahim Byagowi, Facebook,
  Inc., Mozilla Foundation and other contributors.
- **Full license text:** `licenses/harfbuzz-COPYING`.

## GLib

- **Used for:** runtime library used by HarfBuzz; links `libglib-2.0-0.dll`
  (GLib 2.90.3).
- **License:** GNU Lesser General Public License, version 2.1 or later.
- **Copyright:** Copyright (C) 1995-2026 the GLib authors (GNOME Foundation and
  contributors).
- **Full license text:** `licenses/LGPL-2.1.txt`.

## Graphite2

- **Used for:** smart-font rendering used by HarfBuzz; links `libgraphite2.dll`
  (Graphite2 1.3.15).
- **License:** GNU Lesser General Public License, version 2.1 or later, or the
  Mozilla Public License 2.0.
- **Copyright:** Copyright 2010, SIL International.
- **Full license texts:** `licenses/graphite2-COPYING` and
  `licenses/graphite2-LICENSE`.

## libiconv and gettext-runtime

- **Used for:** character set conversion and message catalogues; links
  `libiconv-2.dll` (libiconv 1.19.1) and `libintl-8.dll`
  (gettext-runtime 1.0).
- **License:** GNU Lesser General Public License, version 2.1 or later (the
  `libintl` library; the gettext programs are GPL).
- **Copyright:** Copyright (C) Bruno Haible and the Free Software Foundation,
  Inc.
- **Full license texts:** `licenses/libiconv-COPYING.LIB`,
  `licenses/gettext-runtime-COPYING` and `licenses/LGPL-2.1.txt`.

## GCC runtime libraries and winpthreads

These libraries are bundled with the Windows binary distribution:

- `libgcc_s_seh-1.dll` and `libstdc++-6.dll`: GNU GPL v3 or later with the
  GCC Runtime Library Exception 3.1. Copyright Free Software Foundation, Inc.
  Full GPLv3 text: `LICENSE`; runtime exception text:
  `licenses/GCC-RUNTIME-COPYING.RUNTIME`.
- `libwinpthread-1.dll`: permissive license (MIT-style terms with BSD-licensed
  parts). Copyright mingw-w64 project and Lockless Inc. Full license text:
  `licenses/WinPthreads-COPYING`.

## Windows system libraries

GDI+, COM, Common Controls, DWM and the other Windows system DLLs that the
program uses are part of Microsoft Windows and are not redistributed with
Macabéa.
