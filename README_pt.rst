=======
Macabéa
=======

`English <README.rst>`_ | `简体中文 <README_zh.rst>`_ | `Español <README_es.rst>`_ | Português | `Italiano <README_it.rst>`_ | `Français <README_fr.rst>`_ | `Deutsch <README_de.rst>`_ | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Janela principal do Macabéa

O nome
------

Macabéa vem do nome da datilógrafa do romance brasileiro *A Hora da Estrela*,
de Clarice Lispector: uma moça pobre do Nordeste que trabalha como
datilógrafa e sonha com estrelas de cinema. Este editor é uma ferramenta de
escrita silenciosa e focada para quem trabalha o dia inteiro com texto.

O que é o Macabéa
-----------------

Macabéa 1.0.0 é um editor WYSIWYG leve para documentos técnicos no Windows,
escrito em C++20 com FLTK. Edita quatro linguagens de documentação — Markdown,
reStructuredText, Scribble e AsciiDoc — em um único painel: títulos, fórmulas,
código, tabelas e imagens aparecem compostos no lugar, e o código-fonte
aparece onde o cursor está. Os documentos continuam em texto simples; não há
modo fonte, exportação nem conexão com modelos de linguagem.

Recursos
--------

* **Um único painel WYSIWYG** para Markdown, reStructuredText, Scribble e
  AsciiDoc; a linguagem segue a extensão do arquivo e pode ser trocada na
  barra de status.
* **Matemática composta** com RaTeX: fórmulas LaTeX na linha e em bloco nas
  quatro linguagens, inclusive dentro de células de tabela, com composição em
  segundo plano e cache limitada.
* **Realce de sintaxe** com mais de 600 lexers do Pygments; o rótulo de
  linguagem de um bloco de código abre um seletor pesquisável.
* **Tabelas editáveis** (tabelas de barras do Markdown, grid/simple/list-table/
  csv-table do reST, `@tabular` do Scribble, `|===` do AsciiDoc) com menus de
  linhas e colunas.
* **Escrita estruturada**: listas aninhadas, citações, blocos de código, réguas,
  notas de rodapé, notas na margem, os nove admonitions do reST (com uma barra
  esquerda contínua em caixas de vários parágrafos) e os cinco do AsciiDoc.
* **Imagens**: insira um arquivo ou cole uma captura de tela direto na página.
  As imagens são copiadas para a pasta de imagens do documento (`assets` por
  padrão, criada automaticamente); ao inserir um arquivo existente é possível
  vincular ao caminho original. Uma captura de tela não tem arquivo original e
  é sempre salva como PNG.
* **Arquivos e área de trabalho**: abas, barra lateral de pastas, estrutura,
  localizar e substituir, arquivos recentes, salvamento automático, temas
  (claro, escuro, sépia, Solarized), 8 idiomas de interface e recuperação de
  falhas.
* **Análise incremental** e composição apenas das linhas visíveis mantêm
  documentos grandes responsivos.

Compilação
----------

Requer Windows com MSYS2 UCRT64 (g++ 16, FLTK 1.4.5, FreeType, PCRE2) e
PowerShell 7. Na raiz do projeto::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

O resultado é `build/Macabea.exe` com seus recursos de execução.

Licença e avisos de terceiros
-----------------------------

Macabéa é copyright (c) 2027, H. Zhan, e é distribuído sob a GNU General
Public License, versão 3 ou posterior (GPL-3.0-or-later). O texto completo
está em `LICENSE`.

Macabéa usa os seguintes componentes de terceiros:

* **RaTeX** — composição de fórmulas LaTeX (MIT, Copyright (c) erweixin).
* **Pygments** — dados de lexers para realce (BSD-2-Clause, Copyright (c)
  2006-2022 os autores do Pygments).
* **Fontes KaTeX** — fontes de fórmulas (SIL Open Font License 1.1).
* **PCRE2** — expressões regulares (BSD-3-Clause com exceção PCRE2).
* **FLTK** — kit de interface gráfica (LGPL v2 com as exceções da FLTK).
  Macabéa is based in part on the work of the FLTK project
  (https://www.fltk.org).
* **FreeType, libpng, libjpeg-turbo, zlib, bzip2, Brotli, HarfBuzz, GLib,
  Graphite2, libiconv, gettext-runtime** — rasterização de fontes, decodificação
  de imagens, compressão, composição de texto e conversão de caracteres, sob
  suas respectivas licenças.
* **Bibliotecas de execução do GCC e winpthreads** — incluídas com o binário do
  Windows sob GPLv3 com a GCC Runtime Library Exception e a licença permissiva
  do winpthreads.

Os avisos completos e os textos das licenças estão em `THIRD_PARTY_NOTICES.md`
e no diretório `licenses/`; também são copiados junto ao executável.

Desenvolvido com DeepSeek-Flash-1214.
