=======
Macabéa
=======

`English <README.rst>`_ | `简体中文 <README_zh.rst>`_ | `Español <README_es.rst>`_ | `Português <README_pt.rst>`_ | `Italiano <README_it.rst>`_ | Français | `Deutsch <README_de.rst>`_ | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Fenêtre principale de Macabéa

Le nom
------

Macabéa doit son nom à la dactylo du roman brésilien *A Hora da Estrela*
(L'Heure de l'étoile) de Clarice Lispector : une jeune femme pauvre du Nordeste
brésilien qui travaille comme dactylo et rêve des étoiles du cinéma. Cet
éditeur est un outil d'écriture sobre et concentré pour celles et ceux qui
travaillent toute la journée avec du texte.

Qu'est-ce que Macabéa
---------------------

Macabéa 1.0.0 est un éditeur WYSIWYG léger pour documents techniques sous
Windows, écrit en C++20 avec FLTK. Il modifie quatre langages de documentation
— Markdown, reStructuredText, Scribble et AsciiDoc — dans un panneau unique :
titres, formules, code, tableaux et images sont composés sur place et le source
apparaît là où se trouve le curseur. Les documents restent du texte brut ; il
n'y a ni mode source, ni export, ni connexion à un modèle de langage.

Fonctionnalités
---------------

* **Un panneau WYSIWYG unique** pour Markdown, reStructuredText, Scribble et
  AsciiDoc ; le langage suit l'extension du fichier et peut être changé depuis
  la barre d'état.
* **Mathématiques composées** avec RaTeX : formules LaTeX en ligne et en bloc
  dans les quatre langages, y compris dans les cellules de tableau, avec une
  composition en arrière-plan et un cache borné.
* **Coloration syntaxique** grâce à plus de 600 lexers Pygments ; l'étiquette
  de langage d'un bloc de code ouvre un sélecteur avec recherche.
* **Tableaux modifiables** (tableaux pipe Markdown, grid/simple/list-table/
  csv-table reST, `@tabular` Scribble, `|===` AsciiDoc) avec menus de lignes
  et de colonnes.
* **Écriture structurée** : listes imbriquées, citations, blocs de code,
  filets, notes de bas de page, notes marginales, les neuf admonitions reST
  (avec barre latérale continue sur les encadrés à plusieurs paragraphes) et
  les cinq d'AsciiDoc.
* **Images** : insérez un fichier ou collez une capture d'écran directement dans
  la page. Les images sont copiées dans le dossier d'images du document
  (`assets` par défaut, créé automatiquement) ; pour un fichier existant, vous
  pouvez plutôt lier le chemin d'origine. Une capture d'écran n'a pas de fichier
  d'origine et est toujours enregistrée en PNG.
* **Fichiers et espace de travail** : onglets, barre latérale de dossiers,
  plan, rechercher et remplacer, fichiers récents, enregistrement automatique,
  thèmes (clair, sombre, sépia, Solarized), 8 langues d'interface et
  récupération après erreur.
* **Analyse incrémentale** et composition des seules lignes visibles pour garder
  les gros documents réactifs.

Compilation
-----------

Nécessite Windows avec MSYS2 UCRT64 (g++ 16, FLTK 1.4.5, FreeType, PCRE2) et
PowerShell 7. Depuis la racine du projet::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

Le résultat est `build/Macabea.exe` avec ses ressources d'exécution.

Licence et avis des tiers
-------------------------

Macabéa est copyright (c) 2027, H. Zhan, et distribué sous la GNU General
Public License, version 3 ou ultérieure (GPL-3.0-or-later). Le texte complet
se trouve dans `LICENSE`.

Macabéa utilise les composants tiers suivants :

* **RaTeX** — composition de formules LaTeX (MIT, Copyright (c) erweixin).
* **Pygments** — données de lexers pour la coloration (BSD-2-Clause, Copyright
  (c) 2006-2022 les auteurs de Pygments).
* **Polices KaTeX** — polices pour les formules (SIL Open Font License 1.1).
* **PCRE2** — expressions régulières (BSD-3-Clause avec exception PCRE2).
* **FLTK** — boîte à outils graphique (LGPL v2 avec les exceptions FLTK).
  Macabéa is based in part on the work of the FLTK project
  (https://www.fltk.org).
* **FreeType, libpng, libjpeg-turbo, zlib, bzip2, Brotli, HarfBuzz, GLib,
  Graphite2, libiconv, gettext-runtime** — rasterisation des polices, décodage
  des images, compression, mise en forme du texte et conversion de caractères,
  selon leurs licences respectives.
* **Bibliothèques d'exécution GCC et winpthreads** — liées dans le binaire
  Windows sous GPLv3 avec l'exception GCC Runtime Library Exception et la
  licence permissive de winpthreads.

Les avis complets et les textes des licences se trouvent dans
`THIRD_PARTY_NOTICES.md` et le dossier `licenses/` ; ils sont aussi copiés à
côté de l'exécutable.

Développé avec DeepSeek-Flash-1214.
