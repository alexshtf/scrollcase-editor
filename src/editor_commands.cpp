#include "editor.hpp"
#include <algorithm>
#include <regex>

void Editor::set_math_macros(MathMacros macros) {
    gtk_shortcut_set_trigger(math_shortcut, gtk_keyval_trigger_new(macros.key, macros.modifiers));
    math_macros = std::move(macros);
}

std::string Editor::math_macro_shortcut_label() const {
    g_autofree char *label = gtk_accelerator_get_label(math_macros.key, math_macros.modifiers);
    return label;
}

bool Editor::expand_math_macro() {
    if (gtk_text_buffer_get_has_selection(active_buffer()))
        return false;
    int caret = selection_range().start;
    for (auto body : doc.math_input) {
        if (auto expansion = math_macros.expand(contents, caret, body)) {
            replace(expansion->trigger, expansion->text, expansion->cursor);
            return true;
        }
    }
    return false;
}

void Editor::undo(bool redo) {
    if (!(redo ? gtk_text_buffer_get_can_redo(history) : gtk_text_buffer_get_can_undo(history)))
        return;
    empty_fence_prefix.reset();
    close_cell();
    if (!source)
        ensure_current();
    if (redo)
        gtk_text_buffer_redo(history);
    else
        gtk_text_buffer_undo(history);
    if (source)
        return;
    // Measure the restored caret in the folded layout. An on-screen undo
    // leaves the viewport alone, including the line's position on screen.
    auto tv = GTK_TEXT_VIEW(view);
    auto tb = active_buffer();
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(tb, &cursor, gtk_text_buffer_get_insert(tb));
    GdkRectangle caret, visible;
    gtk_text_view_get_iter_location(tv, &cursor, &caret);
    gtk_text_view_get_visible_rect(tv, &visible);
    if (visible.height > 0 && (caret.y < visible.y || caret.y + caret.height > visible.y + visible.height))
        gtk_text_view_scroll_to_mark(tv, gtk_text_buffer_get_insert(tb), .1, false, 0, 0);
}
bool Editor::find(GtkSourceSearchContext *source_search, bool forward) {
    ensure_current();
    auto tb = active_buffer();
    GtkTextIter a, b, start, end;
    gtk_text_buffer_get_selection_bounds(tb, &a, &b);
    include_previews(a, b);
    auto from = history_iter(source_offset(forward ? b : a));
    bool found = forward ? gtk_source_search_context_forward(source_search, &from, &start, &end, nullptr)
                         : gtk_source_search_context_backward(source_search, &from, &start, &end, nullptr);
    if (!found)
        return false;
    if (!source) {
        auto first = source_offset(start), last = source_offset(end);
        // Reveal the match before selecting it. An ordinary drag keeps the previous
        // projection stable, and revealing a formula can move its child anchor.
        a = from_source_offset(first);
        gtk_text_buffer_place_cursor(tb, &a);
        refresh();
        start = from_source_offset(first);
        end = from_source_offset(last);
    }
    gtk_text_buffer_select_range(tb, &end, &start);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(active_view()), gtk_text_buffer_get_selection_bound(tb),
                                 .1, false, 0, 0);
    return true;
}

std::string Editor::selected_text() {
    auto range = selection_range();
    return contents.substr(range.start, range.length());
}

void Editor::copy(bool cut) {
    auto range = selection_range();
    if (range.empty())
        return;
    auto raw = contents.substr(range.start, range.length());
    gdk_clipboard_set_text(gtk_widget_get_clipboard(active_view()), raw.c_str());
    if (cut)
        replace(range, "");
}
Editor::SelectionBookmark Editor::bookmark_selection() {
    auto target = selection_range();
    struct Request {
        Editor *editor;
        std::weak_ptr<AsyncScope> session;
        GtkTextBuffer *buffer;
        GtkTextMark *start, *end;
        ~Request() {
            gtk_text_buffer_delete_mark(buffer, start);
            gtk_text_buffer_delete_mark(buffer, end);
            g_object_unref(buffer);
        }
    };
    auto bookmark = [&](int byte, bool left) {
        auto at = history_iter(positions.source({byte}));
        return gtk_text_buffer_create_mark(history, nullptr, &at, left);
    };
    std::shared_ptr<Request> request(new Request{
        this, document_session, GTK_TEXT_BUFFER(g_object_ref(history)),
        bookmark(target.start, false), bookmark(target.end, !target.empty())});
    return [request]() -> std::optional<Range> {
        if (request->session.expired())
            return std::nullopt;
        auto e = request->editor;
        e->ensure_current();
        auto position = [&](GtkTextMark *mark) {
            GtkTextIter at;
            gtk_text_buffer_get_iter_at_mark(request->buffer, &at, mark);
            return e->byte(at);
        };
        int start = position(request->start);
        return Range{start, std::max(start, position(request->end))};
    };
}

void Editor::paste() {
    auto clipboard = gtk_widget_get_clipboard(active_view());
    g_autoptr(GdkContentFormats) formats = gdk_content_formats_union_deserialize_gtypes(
        gdk_content_formats_ref(gdk_clipboard_get_formats(clipboard)));
    bool image = gdk_content_formats_contain_gtype(formats, GDK_TYPE_TEXTURE);
    if (image && gtk_widget_activate_action(active_view(), "win.paste-asset-image", nullptr))
        return;

    auto paste_text = [this, selection = bookmark_selection()](GObject *object, GAsyncResult *result) {
        g_autofree char *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(object), result, nullptr);
        auto target = selection();
        if (!text || !*text || !target)
            return;
        std::string normalized;
        for (auto p = text; *p; ++p) {
            if (*p == '\r') {
                normalized += '\n';
                if (p[1] == '\n')
                    ++p;
            } else
                normalized += *p;
        }
        replace(*target, normalized);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(active_view()),
                                           gtk_text_buffer_get_insert(active_buffer()));
    };
    document_session->run(gdk_clipboard_read_text_async, std::move(paste_text), clipboard);
}
static size_t longest_backticks(const std::string &text) {
    size_t longest = 0, run = 0;
    for (char c : text) {
        run = c == '`' ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    return longest;
}

Range Editor::line_range() {
    auto selection = selection_range();
    int a = selection.start;
    while (a > 0 && contents[a - 1] != '\n')
        --a;
    int b = selection.end;
    if (b > selection.start && contents[b - 1] == '\n')
        --b;
    else
        while (b < int(contents.size()) && contents[b] != '\n')
            ++b;
    return {a, b};
}

void Editor::select_bytes(Range range) {
    ensure_current();
    auto a = iter(range.start), b = iter(range.end);
    gtk_text_buffer_select_range(active_buffer(), &b, &a);
    gtk_widget_grab_focus(active_view());
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(active_view()), gtk_text_buffer_get_insert(active_buffer()));
}

bool Editor::select_block_contents() {
    auto selection = selection_range();
    auto inside = [&](Range block) {
        return block.contains_caret(selection.start) && block.contains_caret(selection.end);
    };
    for (const auto &code : doc.code)
        if (code.literal && inside(code.range)) {
            select_bytes(code.body);
            // Adjacent fences have no body line. Defer creating it until the user types.
            if (code.fenced && code.literal->empty() && code.body.start < code.range.end) {
                auto marker = contents.find_first_not_of(" \t>", code.body.start);
                empty_fence_prefix = contents.substr(code.body.start, marker - code.body.start);
            }
            return true;
        }
    for (const auto &object : doc.objects)
        if (auto display = object.as<DisplayMath>(); display && inside(object.range)) {
            auto body = display->body;
            if (!source && !object.range.contains_caret(byte_cursor)) {
                // Reveal the LaTeX before a selection freezes the current projection.
                auto at = iter(body.start);
                gtk_text_buffer_place_cursor(active_buffer(), &at);
                refresh();
            }
            select_bytes(body);
            return true;
        }
    return false;
}

void Editor::select_lines() {
    auto lines = line_range();
    if (lines.end < int(contents.size()))
        ++lines.end;
    select_bytes(lines);
}

void Editor::duplicate() {
    auto selection = selection_range();
    if (!selection.empty()) {
        auto copy = contents.substr(selection.start, selection.length());
        replace({selection.end, selection.end}, copy);
        select_bytes({selection.end, selection.end + int(copy.size())});
    } else {
        auto line = line_range();
        auto copy = "\n" + contents.substr(line.start, line.length());
        replace({line.end, line.end}, copy);
        select_bytes({selection.start + int(copy.size()), selection.start + int(copy.size())});
    }
}

void Editor::delete_lines() {
    auto lines = line_range();
    if (lines.end < int(contents.size()))
        ++lines.end;
    else if (lines.start > 0)
        --lines.start;
    if (!lines.empty())
        replace(lines, "");
}

void Editor::move_lines(bool down) {
    auto selection = selection_range();
    auto lines = line_range();
    auto block = contents.substr(lines.start, lines.length());
    int delta;
    if (down) {
        if (lines.end == int(contents.size()))
            return;
        auto end = contents.find('\n', lines.end + 1);
        if (end == contents.npos)
            end = contents.size();
        auto next = contents.substr(lines.end + 1, end - lines.end - 1);
        delta = next.size() + 1;
        replace({lines.start, int(end)}, next + "\n" + block);
    } else {
        if (lines.start == 0)
            return;
        int start = lines.start - 1;
        while (start > 0 && contents[start - 1] != '\n')
            --start;
        auto previous = contents.substr(start, lines.start - start - 1);
        delta = start - lines.start;
        replace({start, lines.end}, block + "\n" + previous);
    }
    select_bytes({selection.start + delta, std::min(selection.end + delta, int(contents.size()))});
}

void Editor::format(const std::string &before, const std::string &after, bool prefix) {
    ensure_current();
    auto tb = active_buffer();
    GtkTextIter a, z;
    if (!gtk_text_buffer_get_selection_bounds(tb, &a, &z)) {
        gtk_text_buffer_get_iter_at_mark(tb, &a, gtk_text_buffer_get_insert(tb));
        z = a;
    }
    if (prefix) {
        const int start = byte(a), end = byte(z);
        gtk_text_iter_set_line_offset(&a, 0);
        int first = byte(a);
        auto block = contents.substr(first, end - first);
        std::string formatted = before;
        for (size_t i = 0; i < block.size(); ++i) {
            formatted += block[i];
            if (block[i] == '\n' && i + 1 < block.size())
                formatted += before;
        }
        replace({first, end}, formatted);
        refresh();
        a = iter(start + before.size());
        z = iter(first + formatted.size());
        gtk_text_buffer_select_range(tb, &z, &a);
        gtk_widget_grab_focus(active_view());
        return;
    }
    auto range = selection_range();
    auto content = contents.substr(range.start, range.length());
    std::string opening = before, closing = after;
    if (before == "\n```\n" && after == before) {
        std::string fence(std::max<size_t>(3, longest_backticks(content) + 1), '`');
        opening = closing = "\n" + fence + "\n";
    }
    if (before == "`" && after == "`" && !content.empty()) {
        opening.assign(longest_backticks(content) + 1, '`');
        closing = opening;
        if (content.front() == '`' || content.back() == '`' ||
            (content.front() == ' ' && content.back() == ' ' && content.find_first_not_of(' ') != content.npos)) {
            opening += ' ';
            closing.insert(0, " ");
        }
    }
    // Match the marker lines themselves so adjacent paragraph separators survive unwrapping.
    if ((before == "\n$$\n" || before == "\n```\n") && before == after) {
        auto left = opening.substr(1);
        auto right = closing.substr(0, closing.size() - 1);
        int start = range.start - int(left.size()), end = range.end + int(right.size());
        if (start >= 0 && end <= int(contents.size()) &&
            (start == 0 || contents[start - 1] == '\n') &&
            (end == int(contents.size()) || contents[end] == '\n') &&
            contents.compare(start, left.size(), left) == 0 &&
            contents.compare(range.end, right.size(), right) == 0) {
            replace({start, end}, content);
            select_bytes({start, start + int(content.size())});
            return;
        }
    }
    if (!content.empty() && !closing.empty() && range.start >= int(opening.size()) &&
        contents.compare(range.start - opening.size(), opening.size(), opening) == 0 &&
        contents.compare(range.end, closing.size(), closing) == 0) {
        range.start -= opening.size();
        range.end += closing.size();
        opening.clear();
        closing.clear();
    }
    if (!opening.empty() && opening.front() == '\n' &&
        (range.start == 0 || contents[range.start - 1] == '\n'))
        opening.erase(0, 1);
    if (!closing.empty() && closing.back() == '\n' &&
        (range.end == int(contents.size()) || contents[range.end] == '\n'))
        closing.pop_back();
    replace(range, opening + content + closing);
    refresh();
    a = iter(range.start + opening.size());
    z = iter(range.start + opening.size() + content.size());
    if (before == "[" && !content.empty() && closing == "](url)") {
        a = iter(range.start + opening.size() + content.size() + 2);
        z = iter(range.start + opening.size() + content.size() + 5);
    }
    gtk_text_buffer_select_range(tb, &z, &a);
    gtk_widget_grab_focus(active_view());
}
bool Editor::indent_code(bool outdent) {
    auto selection = selection_range();
    auto lines = line_range();
    for (const auto &code : doc.code) {
        if (!code.body.contains_caret(selection.start) || lines.end > code.body.end)
            continue;
        auto code_start = [&](int start, int end) {
            for (unsigned depth = 0; depth < code.quote_depth; ++depth) {
                auto marker = contents.find_first_not_of(" \t", start);
                if (marker >= size_t(end) || contents[marker] != '>')
                    break;
                start = marker + 1;
                if (start < end && contents[start] == ' ')
                    ++start;
            }
            return start;
        };
        if (selection.empty() && !outdent) {
            int column = 0;
            for (auto p = contents.c_str() + code_start(lines.start, selection.start);
                 p < contents.c_str() + selection.start; p = g_utf8_next_char(p))
                column += *p == '\t' ? 4 - column % 4 : 1;
            replace(selection, std::string(4 - column % 4, ' '));
            return true;
        }
        std::string result;
        int cursor = selection.start;
        for (int start = lines.start; start <= lines.end;) {
            auto newline = contents.find('\n', start);
            int end = newline == contents.npos ? lines.end : std::min(lines.end, int(newline));
            int indent = code_start(start, end);
            int body = indent;
            result.append(contents, start, indent - start);
            if (outdent) {
                if (body < end && contents[body] == '\t')
                    ++body;
                else
                    while (body < end && body - indent < 4 && contents[body] == ' ')
                        ++body;
                if (selection.empty() && cursor > indent)
                    cursor -= std::min(cursor - indent, body - indent);
            } else
                result += "    ";
            result.append(contents, body, end - body);
            if (end == lines.end)
                break;
            result += '\n';
            start = end + 1;
        }
        if (contents.compare(lines.start, lines.length(), result) != 0) {
            replace(lines, result);
            if (selection.empty())
                select_bytes({cursor, cursor});
            else
                select_bytes({lines.start, lines.start + int(result.size())});
        }
        return true;
    }
    return false;
}
bool Editor::erase_code_indent() {
    auto selection = selection_range();
    if (!selection.empty())
        return false;
    for (const auto &code : doc.code) {
        if (!code.body.contains_caret(selection.start))
            continue;
        auto line = line_range();
        int pos = selection.start;
        int start = pos;
        while (start > line.start && contents[start - 1] == ' ')
            --start;
        if (start != line.start || start == pos)
            return false;
        int count = (pos - start - 1) % 4 + 1;
        replace({pos - count, pos}, "");
        return true;
    }
    return false;
}

bool Editor::enter() {
    if (source)
        return false;
    ensure_current();
    auto b = GTK_TEXT_BUFFER(buffer);
    if (gtk_text_buffer_get_has_selection(b))
        return false;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
    auto begin = it;
    gtk_text_iter_set_line_offset(&begin, 0);
    int p = byte(it), a = byte(begin);
    std::string line = contents.substr(a, p - a);
    static const std::regex fence(R"(^([ 	]*)(`{3,}|~{3,}))");
    static const std::regex list(
        R"(^([ 	]*)([-+*]|[0-9]{1,9}[.)]|>)([ 	]+)(\[[ xX]\][ 	]+)?)");
    std::smatch m;
    for (const auto &code : doc.code) {
        if (a <= code.range.start || !code.body.contains_caret(p))
            continue;
        size_t start = 0;
        for (unsigned depth = 0; depth < code.quote_depth; ++depth) {
            auto marker = line.find_first_not_of(" \t", start);
            if (marker == line.npos || line[marker] != '>')
                break;
            start = marker + 1;
        }
        auto indentation = line.substr(0, line.find_first_not_of(" \t", start));
        if (indentation.empty())
            return false;
        replace({p, p}, "\n" + indentation);
        return true;
    }
    bool yaml = a == 0 && line == "---";
    if ((yaml || line == "$$" || std::regex_search(line, m, fence)) && gtk_text_iter_ends_line(&it)) {
        // An already paired opener should accept a normal line break.
        for (const auto &code : doc.code)
            if (code.range.start >= a && code.range.contains_byte(p) && code.body.end < code.range.end)
                return false;
        for (const auto &o : doc.objects)
            if (o.as<DisplayMath>() && o.range.start == a && o.range.contains_byte(p))
                return false;
        bool opener =
            yaml ||
            (line == "$$"
                 ? std::none_of(doc.objects.begin(), doc.objects.end(),
                                [&](const Object &o) { return o.as<DisplayMath>() && o.range.end == p; })
                 : std::any_of(doc.code.begin(), doc.code.end(), [&](auto &c) {
                       return c.fenced && c.range.start >= a && c.range.start <= p && c.body.start >= p;
                   }));
        if (opener) {
            auto close = yaml || line == "$$" ? line : m[1].str() + m[2].str();
            if (contents.compare(p, close.size() + 1, "\n" + close) != 0) {
                int off = gtk_text_iter_get_offset(&it);
                replace({p, p}, "\n\n" + close);
                gtk_text_buffer_get_iter_at_offset(b, &it, off + 1);
                gtk_text_buffer_place_cursor(b, &it);
                return true;
            }
        }
    }
    for (auto &c : doc.code)
        if (c.range.contains_caret(p))
            return false;
    for (const auto &span : doc.spans)
        if (span.style == "inline-code" && span.range.contains_caret(p))
            return false;
    for (auto &o : doc.objects) {
        if (o.as<InlineMath>() && o.range.start < p && p < o.range.end)
            return false;
        auto display = o.as<DisplayMath>();
        if (!display || !o.range.contains_caret(p))
            continue;
        if (o.quoted && display->lines && o.range.contains_byte(p)) {
            auto prefix = contents.substr(display->lines->start, o.range.start - display->lines->start);
            replace({p, p}, "\n" + prefix);
            return true;
        }
        return false;
    }
    static const std::regex quote(R"(^((?:[ \t]*>[ \t]?)+))");
    std::string prefix;
    if (std::regex_search(line, m, quote)) {
        prefix = m.str();
        line.erase(0, prefix.size());
        if (line.empty() && gtk_text_iter_ends_line(&it)) {
            replace({a + int(prefix.rfind('>')), p}, "");
            return true;
        }
    }
    if (!std::regex_search(line, m, list)) {
        if (!prefix.empty()) {
            replace({p, p}, "\n" + prefix);
            return true;
        }
        if (line.find_first_not_of(" \t") == std::string::npos)
            return false;
        replace({p, p}, "\n\n");
        return true;
    }
    if (size_t(m.length()) == line.size() && gtk_text_iter_ends_line(&it)) {
        replace({a + int(prefix.size()), p}, "");
        return true;
    }
    auto marker = m[2].str();
    if (g_ascii_isdigit(marker[0])) {
        auto next = std::to_string(std::stol(marker) + 1);
        if (next.size() <= 9) {
            if (next.size() + 1 < marker.size())
                next.insert(0, marker.size() - next.size() - 1, '0');
            marker = next + marker.back();
        }
    }
    replace({p, p}, "\n" + prefix + m[1].str() + marker + m[3].str() + (m[4].matched ? "[ ] " : ""));
    return true;
}
