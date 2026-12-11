# How Scrollcase edits a document

Open a file containing `café $x^2$`. Write mode can replace the equation on screen, Source mode can edit its delimiters, and saving either view must produce the same Markdown. Scrollcase keeps a text-only GtkSourceBuffer called `history` for that purpose. The Write view has a second buffer with the same Markdown plus GTK child anchors. The parser describes how to present the text. Saving reads the text directly from `Editor::text()`.

## Source map

| Location | Responsibility |
| --- | --- |
| `src/main.cpp` | GTK application startup and resource loading. |
| `data/scrollcase.css` | Widget styles grouped by UI area. Search for a class name in `src/` to find the widget that uses it. |
| `src/window.cpp` | The `Window` controller owns the editor, active path, saved text, disk revision, workspace tree, dialogs, search and window actions. |
| `src/editor.hpp`, `src/editor.cpp` | Both editing views, signal wiring, coordinate conversion, source synchronization and mode switches. |
| `src/editor_projection.cpp` | Text tags, code highlighting, preview caches, anchor reconciliation, table editing and custom drawing. |
| `src/editor_commands.cpp` | Shared undo, clipboard, formatting, indentation and Enter behavior. |
| `src/markdown.hpp`, `src/markdown.cpp` | `parse_markdown` converts a UTF-8 string to a `Document`. Its ranges describe formatting, syntax to conceal, links, headings, code and renderable objects. It can run without a GTK display. |
| `src/visual.hpp`, `src/visual.cpp` | `paint_object` typesets TeX with MicroTeX, draws tables and markers with Cairo/Pango, and decodes local images into GDK textures. `Visual` carries logical size, the drawable and any baseline depth or table row heights. |
| `src/file_format.*` | Translates disk bytes to normalized editor text and back while retaining the file convention. |
| `src/local_link.*` | Decodes local link paths and fragments and maps heading anchors to byte offsets. |
| `src/filename_dialog.*` | Folder-scoped name entry and filename validation. The window performs the requested disk operation after the dialog accepts the name. |
| `src/fonts.*` | Reads and writes font preferences under the user's configuration directory and applies them through the editor. |
| `src/math_macros.*`, `src/math_macro_tab.*` | Compile JSON rules, expand commands within the parser's math ranges, and edit the configuration in a separate GtkSourceView with its own buffer and disk revision. |
| `Makefile`, `patches/`, `data/` | Fetch and build pinned MicroTeX, apply the local layout patch to a build copy, install runtime fonts and the desktop entry. Change the patch for engine fixes. Generated sources live under `build/`. |
| `tests/editor.cpp`, `tests/files.cpp` | Parser, encoding and GTK editing regressions, plus filesystem integration checks through live GTK window actions. |

## From a keystroke to a preview

1. In Write mode the buffer's insert/delete signals mirror the edit to `history`. GTK user-action boundaries group the mirrored operations for undo. In Source mode the user edits `history` directly.
2. `Editor::queue` coalesces work on the GTK main loop. On text changes, `refresh` reads the current text, indexes its UTF-8 character boundaries and reparses it. A caret move can change which delimiters are visible without reparsing the document.
3. The parser walks cmark-gfm nodes for Markdown. It protects literal regions such as code before scanning for math. When it finds math it masks the islands in a same-length parse copy and walks Markdown again, so TeX punctuation retains its original meaning. Quote prefixes are stripped from the TeX passed to the renderer. Their positions still belong to the editable Markdown.
4. Write mode applies text tags and conceals syntax outside the active construct. It obtains each preview from its rendering cache or calls `paint_object`. A failed render leaves the source available for editing. `reconcile` reuses anchors that still match and mounts new widgets in descending source order. The `refreshing` guard prevents these presentation edits from entering undo history.
5. Undo and redo operate on `history`. `synchronize_projection` patches the changed UTF-8 span in the Write buffer. An unaffected equation widget can survive both an undo and a mode switch. `toggle` maps the cursor, selection and top visible position between the two views.

## Positions and ranges

Parser positions refer to UTF-8 **bytes in the editor's normalized Markdown**. GTK buffer offsets count Unicode characters. A Write buffer offset additionally counts each child anchor as one character. For example, the four letters in `café` occupy five UTF-8 bytes. Use `Editor::iter` and `byte` to cross this boundary. `source_offset` removes anchors from a GTK character offset and `from_source_offset` maps a source character position back into the active buffer.

Ranges used to slice text are half open. `Range::contains` includes the end for caret activation, which lets a user edit a delimiter at its trailing edge. `Syntax::owner` selects whether to reveal a syntax range. `Object::range` identifies the source to replace, while its preview and edit offsets can differ, as they do for a quoted display equation. Keep source offsets when adding a new construct. Compute widget geometry only after applying the projection.

## Clipboard and selection

Both views send copy, cut and paste through `Editor`. Write mode maps a selection containing a child anchor back to the object's Markdown range. Source mode already has the canonical text. Clipboard reads request plain text. For an asynchronous paste, marks on the history buffer retain the insertion point or selection across view changes. A new document invalidates pending requests. The callback normalizes line endings and performs the replacement inside one GTK user action.

Whole-line commands use the half-open selection in UTF-8 bytes. A selection ending at the beginning of the next line acts on the preceding lines. The terminating newline is handled by the command so moving or duplicating a line also works at the end of a file.

## Disk and workspace operations

Opening a file goes through `Window::open`, the unsaved-change `guard`, then `load_document`. GIO supplies the contents and their entity tag (ETag). `set_document` uses `FileFormat` to record the UTF-8 BOM and original line endings, normalizes the text, and loads both buffers. `save_to` restores the file convention, passes the loaded revision to GIO when replacing the same path, and changes the saved state only after a successful write. A revision conflict leaves the current edits available.

The workspace root controls the Files tree and site-relative image lookup. The document's parent folder resolves ordinary relative images and local links. `branch` enumerates expanded directories. `file_menu` binds commands to the clicked path, which can differ from the open document. File creation uses an exclusive create. `rename_file` accepts a sibling name and uses Linux `renameat2` with `RENAME_NOREPLACE` so an intervening file creation cannot overwrite another file. It updates the active path only after success. Removal offers Trash and handles unsaved edits before clearing the active document. A new filesystem action belongs with these window operations. Preserve the editor buffers and undo history for an operation that only changes a document's name.

## Choosing a change and checking it

For a Markdown construct, first capture the expected source ranges in a parser test. Extend the cmark walk or math scanner, add an object kind or style only if needed, then teach the Write projection how to reveal its source. A new drawn object also needs a renderer and an activation target. For a defect in an already recognized formula's layout, start in `paint_object` and the pinned MicroTeX patch. For fractional image detail, inspect the decoded texture's pixel dimensions separately from its logical layout size.

Run `make -j8 check` to build the application and run headless tests. Run `make check-ui` in a graphical session to exercise the same application code with realized GTK widgets. Include Unicode, a nearby preview and switching modes in tests that move a cursor. Use a disposable workspace and Trash when testing real file operations.

For a same-directory rename, carry the original loaded revision, saved-text baseline, BOM and newline convention to the new active path. Keep the actual buffers, including the dirty flag, selection, caret and GTK undo stack. A newly queried ETag could belong to an external edit the user has never seen. Keeping the loaded ETag lets the next Save detect that conflict, even on a backend that changes revision tags during a rename. Update the title, tree and path only after the filesystem operation succeeds. Renaming a different row should refresh that row while the open document keeps its identity.

To check a filesystem change end to end, open a scratch folder containing two Markdown files. Edit one without saving, perform the operation on the other row, then verify the active path, buffer contents and undo. Exercise cancellation and a destination-name collision and compare the files on disk. For a move of the active document, change its bytes externally before the move, then try saving the dirty buffer at the new name. The revision check must report the conflict and preserve both versions. For Trash, verify the contents of the recovered file after each unsaved-change choice. These are application-level checks in addition to the parser and editor test targets.
