=======
Macabéa
=======

English | `简体中文 <README_zh.rst>`_ | `Español <README_es.rst>`_ | `Português <README_pt.rst>`_ | `Italiano <README_it.rst>`_ | `Français <README_fr.rst>`_ | `Deutsch <README_de.rst>`_ | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Macabéa main window

About the name
--------------

Macabéa is named after the typist in the Brazilian novel *A Hora da Estrela*
(The Hour of the Star) by Clarice Lispector: a poor young woman from the
northeast of Brazil who works as a typist and dreams of movie stars. This
editor is a quiet, focused writing tool for people who work with text all
day.

What Macabéa is
---------------

Macabéa 1.0.0 is a lightweight WYSIWYG editor for technical documents on
Windows, written in C++20 with FLTK. It edits four documentation languages —
Markdown, reStructuredText, Scribble and AsciiDoc — in one pane: headings,
formulas, code, tables and images sit typeset in place, and the source shows
wherever the cursor goes. Documents stay plain text; there is no source mode,
no export and no connection to language models.

Features
--------

* **One WYSIWYG pane** for Markdown, reStructuredText, Scribble and AsciiDoc.
  The language follows the file extension and can be switched from the status
  bar.
* **Typeset mathematics** via RaTeX: inline and display LaTeX formulas in all
  four languages, including formulas in table cells, with background
  typesetting and a bounded cache, so memory follows the visible page even in
  documents with tens of thousands of formulas.
* **Syntax highlighting** with more than 600 Pygments lexers; the language
  label of a code block opens a searchable picker.
* **In-place tables** (Markdown pipe tables, reST grid/simple/list-table/
  csv-table, Scribble `@tabular`, AsciiDoc `|===`), with row and column
  menus.
* **Structured writing**: nested lists, quotes, code blocks, rules, footnotes,
  margin notes, reST's nine admonitions (with a continuous left bar on
  multi-line boxes) and AsciiDoc's five admonitions.
* **Images**: insert a file or paste a screenshot straight into the page.
  Images are copied into the document's image folder (`assets` by default,
  created automatically); inserting an existing file can instead link to its
  original path. A screenshot has no original file and is always saved as PNG.
* **Files and workspace**: tabs, folder sidebar, outline, find and replace,
  recent files, autosave, themes (light, dark, sepia, Solarized), 8 interface
  languages, crash recovery.
* **Incremental parsing** and layout of only the visible rows keep large
  documents responsive.

Building
--------

Requires Windows with MSYS2 UCRT64 (g++ 16, FLTK 1.4.5, FreeType, PCRE2) and
PowerShell 7. From the project root::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

The result is `build/Macabea.exe` together with its runtime resources.

License and third-party notices
-------------------------------

Macabéa is copyright (c) 2027, H. Zhan, and is released under the GNU General
Public License, version 3 or later (GPL-3.0-or-later). The full text is in
`LICENSE`.

Macabéa uses the following third-party components:

* **RaTeX** — LaTeX formula typesetting (MIT, Copyright (c) erweixin).
* **Pygments** — syntax lexer data (BSD-2-Clause, Copyright (c) 2006-2022 the
  Pygments authors).
* **KaTeX fonts** — formula fonts (SIL Open Font License 1.1).
* **PCRE2** — regular expressions (BSD-3-Clause with PCRE2 exception).
* **FLTK** — GUI toolkit (LGPL v2 with the FLTK exceptions). Macabéa is based
  in part on the work of the FLTK project (https://www.fltk.org).
* **FreeType, libpng, libjpeg-turbo, zlib, bzip2, Brotli, HarfBuzz, GLib,
  Graphite2, libiconv, gettext-runtime** — font rasterisation, image decoding,
  compression, text shaping and character-set conversion, under their
  respective licenses.
* **GCC runtime libraries and winpthreads** — bundled with the Windows binary
  under GPLv3 with the GCC Runtime Library Exception and the winpthreads
  permissive license.

Full third-party notices and license texts are in `THIRD_PARTY_NOTICES.md`
and the `licenses/` directory; they are also staged next to the executable.

Developed with DeepSeek-Flash-1214.
