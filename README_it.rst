=======
Macabéa
=======

`English <README.rst>`_ | `简体中文 <README_zh.rst>`_ | `Español <README_es.rst>`_ | `Português <README_pt.rst>`_ | Italiano | `Français <README_fr.rst>`_ | `Deutsch <README_de.rst>`_ | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Finestra principale di Macabéa

Il nome
-------

Macabéa prende il nome dalla dattilografa del romanzo brasiliano *A Hora da
Estrela* (L'ora della stella) di Clarice Lispector: una giovane povera del
nordest del Brasile che lavora come dattilografa e sogna le stelle del
cinema. Questo editor è uno strumento di scrittura silenzioso e concentrato
per chi lavora tutto il giorno con il testo.

Che cos'è Macabéa
-----------------

Macabéa 1.0.0 è un leggero editor WYSIWYG per documenti tecnici su Windows,
scritto in C++20 con FLTK. Modifica quattro linguaggi di documentazione —
Markdown, reStructuredText, Scribble e AsciiDoc — in un unico pannello:
titoli, formule, codice, tabelle e immagini appaiono composti sul posto e il
sorgente compare dove si trova il cursore. I documenti restano testo semplice;
non ci sono modalità sorgente, esportazione o connessione a modelli linguistici.

Funzioni
--------

* **Un unico pannello WYSIWYG** per Markdown, reStructuredText, Scribble e
  AsciiDoc; il linguaggio segue l'estensione del file e può essere cambiato
  dalla barra di stato.
* **Matematica composta** con RaTeX: formule LaTeX in linea e in blocco in
  tutti e quattro i linguaggi, anche nelle celle delle tabelle, con
  composizione in background e cache limitata.
* **Evidenziazione della sintassi** con oltre 600 lexer di Pygments; l'etichetta
  del linguaggio di un blocco di codice apre un selettore con ricerca.
* **Tabelle modificabili** (tabelle pipe di Markdown, grid/simple/list-table/
  csv-table di reST, `@tabular` di Scribble, `|===` di AsciiDoc) con menu di
  righe e colonne.
* **Scrittura strutturata**: elenchi annidati, citazioni, blocchi di codice,
  righe, note a piè di pagina, note a margine, i nove admonition di reST (con
  barra sinistra continua nei riquadri su più paragrafi) e i cinque di AsciiDoc.
* **Immagini**: inserisci un file o incolla uno screenshot direttamente nella
  pagina. Le immagini vengono copiate nella cartella immagini del documento
  (`assets` per impostazione predefinita, creata automaticamente); inserendo un
  file esistente si può invece collegare il percorso originale. Uno screenshot
  non ha un file originale e viene sempre salvato come PNG.
* **File e area di lavoro**: schede, barra laterale delle cartelle, struttura,
  trova e sostituisci, file recenti, salvataggio automatico, temi (chiaro,
  scuro, seppia, Solarized), 8 lingue dell'interfaccia e recupero dagli errori.
* **Analisi incrementale** e composizione delle sole righe visibili mantengono
  reattivi i documenti grandi.

Compilazione
------------

Richiede Windows con MSYS2 UCRT64 (g++ 16, FLTK 1.4.5, FreeType, PCRE2) e
PowerShell 7. Dalla radice del progetto::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

Il risultato è `build/Macabea.exe` con le sue risorse di esecuzione.

Licenza e avvisi di terze parti
-------------------------------

Macabéa è copyright (c) 2027, H. Zhan, ed è distribuito sotto la GNU General
Public License, versione 3 o successiva (GPL-3.0-or-later). Il testo completo
è in `LICENSE`.

Macabéa usa i seguenti componenti di terze parti:

* **RaTeX** — composizione di formule LaTeX (MIT, Copyright (c) erweixin).
* **Pygments** — dati dei lexer per l'evidenziazione (BSD-2-Clause, Copyright
  (c) 2006-2022 gli autori di Pygments).
* **Font KaTeX** — font per le formule (SIL Open Font License 1.1).
* **PCRE2** — espressioni regolari (BSD-3-Clause con eccezione PCRE2).
* **FLTK** — toolkit grafico (LGPL v2 con le eccezioni FLTK). Macabéa is based
  in part on the work of the FLTK project (https://www.fltk.org).
* **FreeType, libpng, libjpeg-turbo, zlib, bzip2, Brotli, HarfBuzz, GLib,
  Graphite2, libiconv, gettext-runtime** — rasterizzazione dei font,
  decodifica delle immagini, compressione, composizione del testo e conversione
  di caratteri, secondo le rispettive licenze.
* **Librerie runtime GCC e winpthreads** — incluse nel binario Windows sotto
  GPLv3 con la GCC Runtime Library Exception e la licenza permissiva di
  winpthreads.

Gli avvisi completi e i testi delle licenze sono in `THIRD_PARTY_NOTICES.md`
e nella cartella `licenses/`; vengono anche copiati accanto all'eseguibile.

Sviluppato con DeepSeek-Flash-1214.
