=======
Macabéa
=======

`English <README.rst>`_ | 简体中文 | `Español <README_es.rst>`_ | `Português <README_pt.rst>`_ | `Italiano <README_it.rst>`_ | `Français <README_fr.rst>`_ | `Deutsch <README_de.rst>`_ | `Русский <README_ru.rst>`_

.. image:: docs/screenshots/macabea-main.png
   :alt: Macabéa 主窗口

名称由来
--------

Macabéa 的名字来自巴西作家克拉丽斯·李斯佩克朵（Clarice Lispector）的小说《星光时刻》（*A Hora da Estrela* / *The Hour of the Star*）中的女打字员：一个从巴西东北部来到里约的贫穷姑娘，做着打字员的工作，梦想着电影明星。这个编辑器也是一个安静、专注的打字工具。

功能
----

Macabéa 1.0.0 是使用 C++20 和 FLTK 编写的 Windows 轻量级所见即所得技术文档编辑器。它在同一个页面中编辑四种文档语言——Markdown、reStructuredText、Scribble 和 AsciiDoc：标题、公式、代码、表格和图片直接排版显示，光标所在处显示对应的源码。文档始终是纯文本；没有单独的源码模式，没有导出功能，也不连接语言模型。

* **单一所见即所得页面**：支持 Markdown、reStructuredText、Scribble 和 AsciiDoc；语言按扩展名识别，也可在状态栏切换。
* **RaTeX 公式排版**：四种语言都支持行内和独立 LaTeX 公式，包括表格单元格中的公式；后台排版并限制缓存大小，即使文档中有数万个公式，内存也随当前可见页面变化。
* **语法高亮**：内置 600 多种 Pygments 语法定义；点击代码块右上角的语言标签可打开可搜索的语言选择器。
* **表格直接编辑**：支持 Markdown 管道表格、reST 网格/简单/list-table/csv-table 表格、Scribble @tabular 和 AsciiDoc |=== 表格，并提供行列操作菜单。
* **结构化写作**：嵌套列表、引用、代码块、分隔线、脚注、旁注，reST 的九种提示块（多行时左侧色条连续）以及 AsciiDoc 的五种提示块。
* **图片**：可以插入图片文件，也可以把剪贴板里的截图直接粘贴到页面。图片会复制到文档旁的图片文件夹（默认 `assets`，不存在时自动创建）；插入已有文件时也可以改为只引用原始文件路径；截图没有原始文件，始终另存为 PNG。
* **文件与工作区**：多标签页、文件夹侧栏、大纲、查找替换、最近文件、自动保存、主题（浅色、深色、棕褐色、Solarized）、8 种界面语言、崩溃恢复。
* **增量解析**：只排版可见行，大文档依然流畅。

构建
----

需要 Windows、MSYS2 UCRT64（g++ 16、FLTK 1.4.5、FreeType、PCRE2）和 PowerShell 7。在项目根目录运行::

   pwsh -NoProfile -File ./build.ps1
   pwsh -NoProfile -File ./build.ps1 -RunTests

生成 `build/Macabea.exe` 及其运行所需的资源。

许可证与第三方声明
------------------

Macabéa 版权所有 (c) 2027, H. Zhan，采用 GNU General Public License version 3 or later（GPL-3.0-or-later）许可。完整许可证文本见 `LICENSE`。

Macabéa 使用以下第三方组件：

* **RaTeX**：LaTeX 公式排版（MIT，Copyright (c) erweixin）。
* **Pygments**：语法高亮词法定义（BSD-2-Clause，Copyright (c) 2006-2022 the Pygments authors）。
* **KaTeX 字体**：公式字体（SIL Open Font License 1.1）。
* **PCRE2**：正则表达式（BSD-3-Clause with PCRE2 exception）。
* **FLTK**：图形界面库（LGPL v2 with the FLTK exceptions）。Macabéa is based in part on the work of the FLTK project (https://www.fltk.org)。
* **FreeType、libpng、libjpeg-turbo、zlib、bzip2、Brotli、HarfBuzz、GLib、Graphite2、libiconv、gettext-runtime**：字体光栅化、图片解码、压缩、文本整形与字符集转换，遵循各自许可证。
* **GCC 运行库和 winpthreads**：随 Windows 程序分发，分别遵循 GPLv3（含 GCC Runtime Library Exception）和 winpthreads 许可。

完整第三方声明和许可证文本见 `THIRD_PARTY_NOTICES.md` 与 `licenses/` 目录，也会随可执行文件一起发布。

由 DeepSeek-Flash-1214 开发。
