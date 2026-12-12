# How Scrollcase edits a document

Open a file containing `café $x^2$`. Write mode can replace the equation on screen, Source mode can edit its delimiters, and saving either view must produce the same Markdown. Scrollcase keeps a text-only GtkSourceBuffer called `history` for that purpose. The Write view has a second buffer with the same Markdown plus GTK child anchors. The parser describes how to present the text. Saving reads the text directly from `Editor::text()`.

## Source map

| Location | Responsibility |
| --- | --- |
| `src/main.cpp` | GTK application startup and resource loading. |
| `data/scrollcase.css` | Widget styles grouped by UI area. Search for a class name in `src/` to find the widget that uses it. |
| `src/window.cpp` | Composes the UI, registers actions and shortcuts, and coordinates the document and macro tabs. Each action declares where it is enabled. |
| `src/document_session.*` | Keeps the path, normalized saved text, original file format and disk revision together. Performs file reads and writes without a GTK window. |
| `src/document_controller.*` | Coordinates the session, editor and sidebar on open, save, rename and removal. Handles unsaved edits and cancels obsolete Save As requests. |
| `src/workspace_sidebar.*`, `src/workspace_files.*` | The sidebar maintains the Files tree, folder history and Outline. Workspace commands handle creation, rename, Trash and permanent deletion. |
| `src/search_controller.*` | Owns the search bar, shared query, match navigation and feedback. |
| `src/dialogs.*`, `src/async_scope.hpp` | File choosers, confirmation dialogs and the lifetimes of asynchronous requests. |
| `src/editor.hpp`, `src/editor.cpp`, `src/text_index.*` | Both editing views, signal wiring, coordinate conversion, source synchronization and mode switches. |
| `src/editor_projection.cpp` | Text tags, code highlighting, preview caches, anchor reconciliation, table editing and custom drawing. |
| `src/editor_commands.cpp` | Shared undo, clipboard, formatting, indentation and Enter behavior. |
| `src/markdown.hpp`, `src/markdown.cpp` | `parse_markdown` converts a UTF-8 string to a `Document`. Its ranges describe formatting, syntax to conceal, links, headings, code and renderable objects. It can run without a GTK display. |
| `src/visual.hpp`, `src/visual.cpp` | `paint_object` typesets TeX with MicroTeX, draws tables and markers with Cairo/Pango, and decodes local images into GDK textures. `Visual` carries logical size, the drawable and any baseline depth or table row heights. |
| `src/file_format.*` | Translates disk bytes to normalized editor text and back while retaining the file convention. |
| `src/local_link.*` | Decodes local link paths and fragments and maps heading anchors to byte offsets. |
| `src/filename_dialog.*` | Folder-scoped name entry and filename validation. `WorkspaceFiles` performs the requested operation after the dialog accepts the name. |
| `src/fonts.*` | Reads and writes font preferences under the user's configuration directory and applies them through the editor. |
| `src/math_macros.*`, `src/math_macro_tab.*` | Compile JSON rules, expand commands within the parser's math ranges, and edit the configuration in a separate GtkSourceView with its own buffer and disk revision. |
| `Makefile`, `patches/`, `data/` | Fetch and build pinned MicroTeX, apply the local layout patch to a build copy, install runtime fonts and the desktop entry. Change the patch for engine fixes. Generated sources live under `build/`. |
| `tests/document_session.cpp`, `tests/editor.cpp`, `tests/files.cpp` | Disk state, parsing, encoding, GTK editing and filesystem integration through window actions. |
| `tests/e2e/` | Catch2 scenarios drive a separate Scrollcase executable through XTest and inspect accessible controls, clipboard contents and saved files. |

## From a keystroke to a preview

1. In Write mode the buffer's insert/delete signals mirror the edit to `history`. GTK user-action boundaries group the mirrored operations for undo. In Source mode the user edits `history` directly.
2. Each edit advances the document revision. `Editor::request_refresh` coalesces work on the GTK main loop. `refresh` reads and parses the text when the parsed revision falls behind. The status bar and outline use that same snapshot. Caret movement, layout changes and restyling are ordered by how much work they require. A pending restyle survives a later request to update the caret.
3. The parser walks cmark-gfm nodes for Markdown. It protects literal regions such as code before scanning for math. When it finds math it masks the islands in a same-length parse copy and walks Markdown again, so TeX punctuation retains its original meaning. Quote prefixes are stripped from the TeX passed to the renderer. Their positions still belong to the editable Markdown.
4. Write mode applies text tags and conceals syntax outside the active construct. It obtains each preview from its rendering cache or calls `paint_object`. A failed render leaves the source available for editing. `reconcile` reuses anchors that still match and mounts new widgets in descending source order. `ScopedOrigin` distinguishes user input, command replacements and projection changes so displaying a preview cannot enter undo history.
5. The projected revision tracks the text in Write. It can lag behind while editing in Source. `synchronize_projection` indexes the live anchors, then patches the changed UTF-8 span. GTK undo and redo synchronize the visible Write buffer before the next keystroke. An unaffected equation widget can survive both an undo and a mode switch. `toggle` maps the cursor, selection and top visible position between the two views.

## Positions and ranges

Parser positions refer to UTF-8 **bytes in the editor's normalized Markdown**. GTK buffer offsets count Unicode characters. A Write buffer offset additionally counts each child anchor as one character. For example, the four letters in `café` occupy five UTF-8 bytes. Use `Editor::iter` and `byte` to cross this boundary. `source_offset` removes anchors from a GTK character offset and `from_source_offset` maps a source character position back into the active buffer.

`TextIndex` converts between `ByteOffset`, `SourceOffset` and `ProjectionOffset`. At a position shared by several anchors, callers can choose the side of the group. Between an edit and an idle refresh, GTK has already moved the anchors. Mirroring a keystroke therefore uses live GTK positions.

`Range::contains_byte` covers the half-open interval `[start, end)`. `contains_caret` includes the trailing edge so a user can activate a delimiter from either side. An empty range contains one caret position and zero bytes. `Syntax::owner` selects whether to reveal a syntax range. `Object::range` identifies the source to replace, while its preview and edit offsets can differ, as they do for a quoted display equation.

Each object carries one `Object::Content` variant. For example, a display equation has TeX, a body range and optional lines to fold. A table has rows of cells with optional source ranges because cmark pads short rows. `paint_object` dispatches to a renderer for each variant with `std::visit`. Keep source offsets when adding a new construct. Compute widget geometry only after applying the projection.

## Clipboard and selection

Both views send copy, cut and paste through `Editor`. Write mode maps a selection containing a child anchor back to the object's Markdown range. Source mode already has the canonical text. Clipboard reads request plain text. For an asynchronous paste, marks on the history buffer retain the insertion point or selection across view changes. A new document invalidates pending requests. The callback normalizes line endings and performs the replacement inside one GTK user action.

Whole-line commands use the half-open selection in UTF-8 bytes. A selection ending at the beginning of the next line acts on the preceding lines. The terminating newline is handled by the command so moving or duplicating a line also works at the end of a file.

## Disk and workspace operations

Opening a file goes through `DocumentController::open`. Reopening the current file at the same disk revision keeps the editing session. For a different revision or path, `guard` resolves any unsaved edits first. `DocumentSession::load` obtains bytes and their entity tag (ETag) together, validates the text and uses `FileFormat` to record the UTF-8 BOM and original line endings. Only a successful load replaces the session and both buffers. `DocumentSession::save` restores the file convention, passes the loaded revision to GIO when replacing the same path, and changes the saved state only after a successful write. A revision conflict leaves the current edits available.

The workspace root controls the Files tree and site-relative image lookup. The document's parent folder resolves ordinary relative images and local links. `WorkspaceSidebar::branch` enumerates expanded directories. Each file menu binds commands to the clicked path, which can differ from the open document. `WorkspaceFiles` creates files exclusively and renames siblings with Linux `renameat2` and `RENAME_NOREPLACE`. An intervening file creation cannot overwrite another file. Removal offers Trash and handles unsaved edits before clearing the active document. Saving to the same path leaves the tree intact.

## Ownership and callbacks

The GTK window owns its C++ controller. Containers own child widgets. Use `g_autoptr` or `g_autofree` for temporary owned values and `GObjectPtr` for owned GObject members. A shared resource such as a preview surface can outlive a cache entry while a drawing widget still holds it.

`AsyncScope` ties GIO operations to the object that initiated them. Destroying the scope cancels pending requests. Replacing a document also cancels its Save As requests and expires selection bookmarks, even when the new file has the same name. A queued completion checks the original cancellation token before calling back into the controller.

## Choosing a change and checking it

For a Markdown construct, first capture the expected source ranges in a parser test. Extend the cmark walk or math scanner, add a variant or style only if needed, then teach the Write projection how to reveal its source. A new drawn object also needs a renderer and an activation target. For a defect in an already recognized formula's layout, start in `paint_object` and the pinned MicroTeX patch. For fractional image detail, inspect the decoded texture's pixel dimensions separately from its logical layout size.

Run `make -j8 check` for headless tests and `make check-ui` in a graphical session to exercise realized GTK widgets. Use `make check-all` to include the end-to-end suite and isolate graphical tests in Xvfb. See the [contributor guide](contributing.md#checks) for dependencies. Include Unicode, a nearby preview and switching modes in tests that move a cursor. Use a disposable workspace and Trash when testing real file operations.

For a same-directory rename, carry the original loaded revision, saved-text baseline, BOM and newline convention to the new active path. Keep the actual buffers, including the dirty flag, selection, caret and GTK undo stack. A newly queried ETag could belong to an external edit the user has never seen. Keeping the loaded ETag lets the next Save detect that conflict, even on a backend that changes revision tags during a rename. Update the title, tree and path only after the filesystem operation succeeds. Renaming a different row should refresh that row while the open document keeps its identity.

To check a filesystem change end to end, open a scratch folder containing two Markdown files. Edit one without saving, perform the operation on the other row, then verify the active path, buffer contents and undo. Exercise cancellation and a destination-name collision and compare the files on disk. For a move of the active document, change its bytes externally before the move, then try saving the dirty buffer at the new name. The revision check must report the conflict and preserve both versions. For Trash, verify the contents of the recovered file after each unsaved-change choice. These are application-level checks in addition to the parser and editor test targets.
