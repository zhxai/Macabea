=======
Macabéa
=======

`English <README.rst>`_ | `简体中文 <README_zh.rst>`_ | Español | `Português <README_pt.rst>`_ | `Italiano <README_it.rst>`_ | `Français <README_fr.rst>`_ | `Deutsch <README_de.rst>`_ | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Ventana principal de Macabéa

El nombre
---------

Macabéa lleva el nombre de la mecanógrafa de la novela brasileña *A Hora da
Estrela* (La hora de la estrella) de Clarice Lispector: una joven pobre del
noreste de Brasil que trabaja como mecanógrafa y sueña con las estrellas de
cine. Este editor es una herramienta de escritura silenciosa y concentrada
para quienes trabajan todo el día con texto.

Qué es Macabéa
--------------

Macabéa 1.0.0 es un editor WYSIWYG ligero para documentos técnicos en
Windows, escrito en C++20 con FLTK. Edita cuatro lenguajes de documentación
—Markdown, reStructuredText, Scribble y AsciiDoc— en un único panel: los
títulos, fórmulas, código, tablas e imágenes se muestran compuestos en su
lugar y el código fuente aparece donde está el cursor. Los documentos siguen
siendo texto plano; no hay modo fuente, ni exportación, ni conexión con
modelos de lenguaje.

Características
---------------

* **Un solo panel WYSIWYG** para Markdown, reStructuredText, Scribble y
  AsciiDoc; el lenguaje se deduce de la extensión y puede cambiarse en la
  barra de estado.
* **Matemáticas compuestas** con RaTeX: fórmulas LaTeX en línea y en bloque en
  los cuatro lenguajes, incluso dentro de celdas de tabla, con composición en
  segundo plano y una caché limitada.
* **Resaltado de sintaxis** con más de 600 lexers de Pygments; la etiqueta de
  lenguaje de un bloque de código abre un selector con búsqueda.
* **Tablas editables** (tablas de tuberías de Markdown, grid/simple/list-table/
  csv-table de reST, `@tabular` de Scribble, `|===` de AsciiDoc) con menús
  de filas y columnas.
* **Escritura estructurada**: listas anidadas, citas, bloques de código, reglas,
  notas al pie, notas al margen, los nueve admonitions de reST (con una barra
  izquierda continua en cajas de varios párrafos) y los cinco de AsciiDoc.
* **Imágenes**: inserte un archivo o pegue una captura directamente en la
  página. Las imágenes se copian a la carpeta de imágenes del documento
  (`assets` por defecto, creada automáticamente); al insertar un archivo
  existente se puede enlazar en su lugar a la ruta original. Una captura de
  pantalla no tiene archivo original y siempre se guarda como PNG.
* **Archivos y espacio de trabajo**: pestañas, barra lateral de carpetas,
  esquema, buscar y reemplazar, archivos recientes, autoguardado, temas
  (claro, oscuro, sepia, Solarized), 8 idiomas de interfaz y recuperación de
  errores.
* **Análisis incremental** y composición solo de las filas visibles para que
  los documentos grandes sigan siendo ágiles.

Compilación
-----------

Requiere Windows con MSYS2 UCRT64 (g++ 16, FLTK 1.4.5, FreeType, PCRE2) y
PowerShell 7. Desde la raíz del proyecto::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

El resultado es `build/Macabea.exe` con sus recursos de ejecución.

Licencia y avisos de terceros
-----------------------------

Macabéa es copyright (c) 2027, H. Zhan, y se distribuye bajo la GNU General
Public License, versión 3 o posterior (GPL-3.0-or-later). El texto completo
está en `LICENSE`.

Macabéa usa los siguientes componentes de terceros:

* **RaTeX** — composición de fórmulas LaTeX (MIT, Copyright (c) erweixin).
* **Pygments** — datos de lexers para resaltado (BSD-2-Clause, Copyright (c)
  2006-2022 los autores de Pygments).
* **Fuentes KaTeX** — fuentes de fórmulas (SIL Open Font License 1.1).
* **PCRE2** — expresiones regulares (BSD-3-Clause con excepción PCRE2).
* **FLTK** — kit de interfaz gráfica (LGPL v2 con las excepciones de FLTK).
  Macabéa is based in part on the work of the FLTK project
  (https://www.fltk.org).
* **FreeType, libpng, libjpeg-turbo, zlib, bzip2, Brotli, HarfBuzz, GLib,
  Graphite2, libiconv, gettext-runtime** — rasterización de fuentes, decodificación
  de imágenes, compresión, composición de texto y conversión de caracteres,
  bajo sus respectivas licencias.
* **Bibliotecas de tiempo de ejecución de GCC y winpthreads** — incluidas con
  el binario de Windows bajo GPLv3 con la GCC Runtime Library Exception y la
  licencia permisiva de winpthreads.

Los avisos completos y los textos de licencia están en `THIRD_PARTY_NOTICES.md`
y en el directorio `licenses/`; también se copian junto al ejecutable.

Desarrollado con DeepSeek-Flash-1214.
