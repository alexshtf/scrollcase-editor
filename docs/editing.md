# Editing in Scrollcase

| Interaction | Result |
| --- | --- |
| Choose **Insert image asset** from the main menu or the editor’s right-click menu | Pick an image to insert at the cursor or replace the selection in Write or Source mode. Scrollcase generates `![plot]({{ "assets/plot.png" \| absolute_url }})`. Images outside the site’s `assets/` folder are copied there with an available filename. |
| Ctrl+A in a code block or display equation | Select the block contents. The surrounding fences or math delimiters stay in place when you type over the selection. |
| Copy or cut a selection | Put the selected Markdown on the clipboard. Selecting a rendered equation copies its delimiters and LaTeX. |
| Click **Copy code** in the right margin of a code block in Write mode | Copy the code body, including indentation and blank lines. Markdown fences and the language specifier are omitted. |
| Press Ctrl+V in the editor | If the clipboard offers an image, choose a PNG filename in the site’s `assets/` folder. Saving inserts a Jekyll image reference at the caret or replaces the selection. Text-only clipboards paste as plain text. |
| Choose **Paste asset image** from the main menu or the editor’s right-click menu | Open the same PNG save dialog for a clipboard image. |
| Tab or Shift+Tab inside a code block | Indent or unindent the selected code lines. Backspace in leading spaces moves to the preceding indent stop. |
| Ctrl+L, Ctrl+Shift+D, Ctrl+Shift+K | Select whole lines, duplicate the selection or current line, or delete the touched lines. Alt+Up and Alt+Down move them. |
| Ctrl+F, then F3 or Shift+F3 | Search for the selected text and jump to the next or previous match. |
| Move into emphasis, a heading or a link | Edit the Markdown delimiters in place. Hold Ctrl while clicking a link to follow it. |
| Press Enter in prose | Start a paragraph. Inside a list or quotation, Enter continues the marker. Enter on an empty item exits it. |
| Type three backticks and press Enter | Insert a matching fence. The language selector at the bottom of the editor sets the fence info string and highlighting. |
| Type `$$` on its own line and press Enter | Start a display equation. Its preview updates beneath the LaTeX as you type. |
| Click a rendered equation | Edit its source. Inline math accepts `$…$`, `\(…\)` and double-dollar math within prose. |
| Click a table cell | Edit that cell directly. Enter returns to the document. Source mode exposes the full pipe table. |
| Click a task checkbox | Toggle its Markdown marker. |
| Type a math macro and press Tab | Expand the command at the caret in Write or Source mode. Type `\nrm`, Tab, `\vu`, Tab to write the norm of a bold vector. |
| Click **New File…** in Files | Create and open a document in the workspace. A name without an extension gets `.md`. |
| Right-click a file or folder, or open its **⋮** menu | Choose **New File Here…** to create a document in that folder or beside that file. Choose **Rename…** to edit the filename or **Move to Trash…** to remove the file. |
| Press **F2** on a focused file row | Rename the file in its folder. The stem is selected. Enter a new stem to keep the extension, or enter the full filename to change it. |
| Select a heading in Outline | Jump to that section. |

The menu includes formatting commands, find, and file operations. **Ctrl+/** toggles source mode, **F9** toggles the sidebar, **Ctrl+O** opens a file, **Ctrl+Shift+O** opens a folder, and **Ctrl+S** saves. **Ctrl+Z** and **Ctrl+Shift+Z** undo and redo. **Ctrl++** (or **Ctrl+=**) and **Ctrl+-** zoom the editor in and out. **Ctrl+0** restores 100%. The same controls are available in the status bar.

Choose **Fonts…** in the main menu to set the writing font and the font for code and Source mode. The code font picker lists monospace families by default. Check **Show all fonts** to choose any installed family. Scrollcase remembers these choices between sessions. Write mode folds one optional blank line on each side of a fenced code block or a standalone double-dollar equation, including inside block quotes. Blank lines within code keep their height. Source mode shows the original spacing and quote markers.

Scrollcase parses CommonMark and GitHub Flavored Markdown with cmark-gfm, including tables, task lists, strikethrough and autolinks. It additionally recognizes YAML front matter, footnotes and math. Local image previews support relative paths and literal Jekyll asset paths using `absolute_url` or `relative_url`. Raw HTML, other template expressions and remote images remain editable as source. MicroTeX supports math notation and environments, including aligned equations, matrices and fractions. Formulas it cannot typeset stay visible as LaTeX.

TeX commands and environments defined inside an equation apply only to that equation.

Files are saved as UTF-8 Markdown. The editor preserves a UTF-8 byte-order mark and handles LF, CRLF, CR, and mixed line endings. It prompts before discarding unsaved edits and checks the loaded file revision when replacing it on disk.

If another program changes a file, click its name in Files to reload it. If the original file has moved or been deleted, Save keeps your edits open. Use Save As to choose a new path.

See the [math macro guide](math-macros.md) to customize equation shortcuts.
