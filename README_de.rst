=======
Macabéa
=======

`English <README.rst>`_ | `简体中文 <README_zh.rst>`_ | `Español <README_es.rst>`_ | `Português <README_pt.rst>`_ | `Italiano <README_it.rst>`_ | `Français <README_fr.rst>`_ | Deutsch | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Hauptfenster von Macabéa

Der Name
--------

Macabéa ist nach der Schreibkraft aus dem brasilianischen Roman *A Hora da
Estrela* (Die Stunde des Sterns) von Clarice Lispector benannt: eine junge,
arme Frau aus dem Nordosten Brasiliens, die als Schreibkraft arbeitet und von
den Sternen des Kinos träumt. Dieser Editor ist ein stilles, konzentriertes
Schreibwerkzeug für Menschen, die den ganzen Tag mit Text arbeiten.

Was ist Macabéa
---------------

Macabéa 1.0.0 ist ein schlanker WYSIWYG-Editor für technische Dokumente unter
Windows, geschrieben in C++20 mit FLTK. Er bearbeitet vier
Dokumentationssprachen — Markdown, reStructuredText, Scribble und AsciiDoc — in
einem einzigen Bereich: Überschriften, Formeln, Code, Tabellen und Bilder
werden an Ort und Stelle gesetzt, und der Quelltext erscheint dort, wo der
Cursor steht. Die Dokumente bleiben reiner Text; es gibt keinen Quelltextmodus,
keinen Export und keine Verbindung zu Sprachmodellen.

Funktionen
----------

* **Ein einziger WYSIWYG-Bereich** für Markdown, reStructuredText, Scribble und
  AsciiDoc; die Sprache folgt der Dateiendung und lässt sich in der Statusleiste
  wechseln.
* **Gesetzte Mathematik** mit RaTeX: LaTeX-Formeln inline und als Block in allen
  vier Sprachen, auch in Tabellenzellen, mit Hintergrundsatz und begrenztem
  Cache.
* **Syntaxhervorhebung** mit über 600 Pygments-Lexern; das Sprachschild eines
  Codeblocks öffnet eine durchsuchbare Auswahl.
* **Bearbeitbare Tabellen** (Markdown-Pipe-Tabellen, reST grid/simple/list-table/
  csv-table, Scribble `@tabular`, AsciiDoc `|===`) mit Zeilen- und
  Spaltenmenüs.
* **Strukturiertes Schreiben**: verschachtelte Listen, Zitate, Codeblöcke,
  Trennlinien, Fußnoten, Randnotizen, die neun reST-Admonitions (mit
  durchgehendem linken Balken bei mehrteiligen Kästen) und die fünf von
  AsciiDoc.
* **Bilder**: Fügen Sie eine Datei ein oder kleben Sie einen Screenshot direkt
  in die Seite. Bilder werden in den Bildordner des Dokuments kopiert
  (`assets` als Standard, automatisch angelegt); bei einer vorhandenen Datei
  können Sie stattdessen den ursprünglichen Pfad verlinken. Ein Screenshot hat
  keine Ursprungsdatei und wird immer als PNG gespeichert.
* **Dateien und Arbeitsbereich**: Registerkarten, Ordner-Seitenleiste,
  Gliederung, Suchen und Ersetzen, zuletzt geöffnete Dateien, automatisches
  Speichern, Themen (hell, dunkel, Sepia, Solarized), 8 Oberflächensprachen und
  Wiederherstellung nach Fehlern.
* **Inkrementelle Analyse** und Satz nur der sichtbaren Zeilen halten große
  Dokumente reaktionsschnell.

Kompilieren
-----------

Erfordert Windows mit MSYS2 UCRT64 (g++ 16, FLTK 1.4.5, FreeType, PCRE2) und
PowerShell 7. Im Projektstamm::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

Das Ergebnis ist `build/Macabea.exe` mit seinen Laufzeitressourcen.

Lizenz und Hinweise zu Drittkomponenten
---------------------------------------

Macabéa ist Copyright (c) 2027, H. Zhan, und steht unter der GNU General Public
License, Version 3 oder später (GPL-3.0-or-later). Der vollständige Text
befindet sich in `LICENSE`.

Macabéa verwendet die folgenden Drittkomponenten:

* **RaTeX** — Satz von LaTeX-Formeln (MIT, Copyright (c) erweixin).
* **Pygments** — Lexerdaten für die Hervorhebung (BSD-2-Clause, Copyright
  (c) 2006-2022 die Pygments-Autoren).
* **KaTeX-Schriften** — Schriften für Formeln (SIL Open Font License 1.1).
* **PCRE2** — reguläre Ausdrücke (BSD-3-Clause mit PCRE2-Ausnahme).
* **FLTK** — Grafik-Toolkit (LGPL v2 mit den FLTK-Ausnahmen). Macabéa is based
  in part on the work of the FLTK project (https://www.fltk.org).
* **FreeType, libpng, libjpeg-turbo, zlib, bzip2, Brotli, HarfBuzz, GLib,
  Graphite2, libiconv, gettext-runtime** — Rasterisierung von Schriften,
  Bilddekodierung, Kompression, Textformung und Zeichenkonvertierung gemäß
  ihren jeweiligen Lizenzen.
* **GCC-Laufzeitbibliotheken und winpthreads** — im Windows-Binärprogramm
  enthalten unter GPLv3 mit der GCC Runtime Library Exception und der
  permissiven winpthreads-Lizenz.

Die vollständigen Hinweise und Lizenztexte stehen in `THIRD_PARTY_NOTICES.md`
und im Ordner `licenses/`; sie werden auch neben die ausführbare Datei kopiert.

Entwickelt mit DeepSeek-Flash-1214.
