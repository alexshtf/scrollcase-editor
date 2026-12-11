# Math macros

Inside an equation, Tab expands `\vx` to `\boldsymbol x` and `\mL` to `\boldsymbol L`. Both leave the caret immediately after the letter, ready for a subscript or superscript. The vector rule accepts any lowercase Latin letter and the matrix rule accepts any uppercase Latin letter. Expanding `\nrm` inserts `\| \|` with the caret between the bars. Undo restores the typed command in one step.

Choose **Customize Math Macros…** in the main menu to edit the rules beside your document. Ctrl+S validates the JSON, applies it immediately, and saves it to `$XDG_CONFIG_HOME/scrollcase-editor/math-macros.json` (normally under `~/.config`). If there is an error, the tab shows the reason and the last working rules stay active.

Each `trigger` is a case-sensitive regular expression for the complete command name (the letters after the backslash). The first matching rule wins. In a `template`, `$1`, `$2`, and so on insert captures, `$0` positions the caret, and `$$` inserts a literal dollar sign. JSON spells a literal backslash as `\\`. For example, add `{ "trigger": "abs", "template": "|$0|" }` to the `macros` array for absolute value. To change the expansion key, set `shortcut` to a value such as `"Alt+/"` or `"<Alt>slash"`.
