#include "markdown.hpp"
#include <cmark-gfm.h>
#include <cmark-gfm-core-extensions.h>
#include <algorithm>
#include <cctype>
#include <memory>
#include <regex>
#include <string_view>
#include <cmark-gfm/houdini.h>

namespace {
std::string plain(cmark_node *n) {
    auto type = cmark_node_get_type(n);
    if (type == CMARK_NODE_SOFTBREAK || type == CMARK_NODE_LINEBREAK)
        return " ";
    if (auto s = cmark_node_get_literal(n))
        return s;
    std::string result;
    for (auto c = cmark_node_first_child(n); c; c = cmark_node_next(c))
        result += plain(c);
    return result;
}
struct Reader {
    const std::string &s;
    int size;
    std::vector<int> lines{0};
    // cmark identifies the container. The text after each physical quote prefix
    // is what belongs to TeX; the editor still addresses the original bytes.
    std::vector<int> content_start;
    struct QuotePrefix {
        int id, end;
    };
    std::vector<std::vector<QuotePrefix>> quotes;
    Document doc;
    std::vector<bool> protected_text;
    std::vector<bool> math_text;
    std::vector<signed char> inline_level; // -1 outside inline text, 0 in prose, 1–6 in headings.
    explicit Reader(const std::string &src)
        : s(src), size(src.size()), protected_text(size), math_text(size), inline_level(size, -1) {
        for (int i = 0; i < size; ++i)
            if (s[i] == '\n')
                lines.push_back(i + 1);
        content_start = lines;
        quotes.resize(lines.size());
    }
    int start(int line) const {
        return line > 0 && line <= int(lines.size()) ? lines[line - 1] : size;
    }
    int end(int line) const {
        return line < int(lines.size()) ? lines[line] - 1 : size;
    }
    std::optional<Range> range(cmark_node *n) const {
        int l = cmark_node_get_start_line(n), r = cmark_node_get_end_line(n);
        if (l < 1 || r < l || r > int(lines.size()))
            return std::nullopt;
        return Range{std::clamp(start(l) + cmark_node_get_start_column(n) - 1, start(l), end(l)),
                     std::clamp(start(r) + cmark_node_get_end_column(n), start(r), end(r))};
    }
    void protect(Range r) {
        if (!r.empty())
            std::fill(protected_text.begin() + r.start, protected_text.begin() + r.end, true);
    }
    void hide(int a, int b, Range owner) {
        if (b > a)
            doc.syntax.push_back({{a, b}, owner});
    }
    void object(Range r, Object::Content content) {
        doc.objects.push_back({r, std::move(content)});
    }
    void node(cmark_node *n) {
        auto position = range(n);
        if (!position)
            return;
        auto r = *position;
        auto t = cmark_node_get_type(n);
        const std::string name = cmark_node_get_type_string(n);
        int l = cmark_node_get_start_line(n), last = cmark_node_get_end_line(n);
        auto first = cmark_node_first_child(n);
        auto style = [&](std::string id) { doc.spans.push_back({r, std::move(id)}); };
        auto hide_edges = [&] {
            // The autolink extension can synthesize children with no source position.
            if (!first)
                return;
            if (auto left = range(first); left && r.contains_caret(left->start))
                hide(r.start, left->start, r);
            if (auto right = range(cmark_node_last_child(n)); right && r.contains_caret(right->end)) {
                hide(right->end, r.end, r);
                if (t == CMARK_NODE_LINK)
                    protect({right->end, r.end});
            }
        };
        if (!r.empty() && protected_text[r.start] && t != CMARK_NODE_DOCUMENT)
            return;
        int level = t == CMARK_NODE_HEADING ? cmark_node_get_heading_level(n) : 0;
        if ((t == CMARK_NODE_PARAGRAPH || t == CMARK_NODE_HEADING) && !r.empty())
            std::fill(inline_level.begin() + r.start, inline_level.begin() + r.end, level);
        if (t == CMARK_NODE_HEADING) {
            style("h" + std::to_string(level));
            doc.headings.push_back({r.start, level, plain(n)});
            hide_edges();
        } else if (t == CMARK_NODE_EMPH || t == CMARK_NODE_STRONG || name == "strikethrough") {
            style(t == CMARK_NODE_EMPH ? "em" : t == CMARK_NODE_STRONG ? "strong" : "strike");
            hide_edges();
        } else if (t == CMARK_NODE_CODE) {
            // cmark reports the contents of a code span, excluding its backticks.
            int a = r.start, b = r.end;
            while (a > 0 && s[a - 1] == '`')
                --a;
            while (b < size && s[b] == '`')
                ++b;
            Range full{a, b};
            hide(a, r.start, full);
            hide(r.end, b, full);
            if (r.length() >= 2 && s[r.start] == ' ' && s[r.end - 1] == ' ' &&
                s.find_first_not_of(' ', r.start) < size_t(r.end)) {
                hide(r.start, r.start + 1, full);
                hide(r.end - 1, r.end, full);
            }
            protect(full);
            style("inline-code");
        } else if (t == CMARK_NODE_CODE_BLOCK) {
            int len = 0, off = 0;
            char marker = 0;
            bool fenced = cmark_node_get_fenced(n, &len, &off, &marker);
            int a = r.start, b = r.end, info = a, info_end = a;
            if (fenced) {
                info = a;
                while (info < end(l) && s[info] == marker)
                    ++info;
                while (info < end(l) && (s[info] == ' ' || s[info] == '\t'))
                    ++info;
                info_end = info;
                while (info_end < end(l) && !isspace((unsigned char)s[info_end]))
                    ++info_end;
                a = std::min(r.end, start(l + 1));
                int j = content_start[last - 1];
                while (j < r.end && (s[j] == ' ' || s[j] == '\t'))
                    ++j;
                // cmark omits the closing fence from its literal and ends each
                // body line with a newline, even for a file ending mid-line.
                std::string_view literal(cmark_node_get_literal(n));
                bool closed = j < r.end && s[j] == marker &&
                              last - l == 1 + std::count(literal.begin(), literal.end(), '\n');
                if (closed) {
                    b = std::max(a, start(last) - 1);
                    // Keep the body's final newline with its code line. Folding
                    // the closing fence and its newline removes the phantom row.
                    // An empty block keeps one visible row for its panel.
                    hide(start(last), a == start(last) ? r.end : std::min(size, end(last) + 1), r);
                }
                int opening = r.start;
                if (s.find_first_not_of(" \t", content_start[l - 1]) == size_t(r.start))
                    opening = start(l);
                hide(opening, std::min(a, r.end), r);
                if (last > l)
                    a = std::min(b, content_start[l]);
            } else {
                // cmark's source range can include blank separators after indented code.
                while (last > l && s.find_first_not_of(" \t", content_start[last - 1]) >= size_t(end(last)))
                    b = r.end = end(--last);
            }
            doc.code.push_back({r,
                                {a, b},
                                {info, info_end},
                                s.substr(info, info_end - info),
                                fenced,
                                static_cast<unsigned>(quotes[l - 1].size()),
                                cmark_node_get_literal(n)});
            protect(r);
            style("code-block");
            return;
        } else if (t == CMARK_NODE_BLOCK_QUOTE) {
            style("quote");
            for (int row = l; row <= last; ++row) {
                auto &prefix = content_start[row - 1];
                int i = row == l ? std::max(prefix, r.start) : prefix;
                while (i < end(row) && (s[i] == ' ' || s[i] == '\t'))
                    ++i;
                if (i < end(row) && s[i] == '>') {
                    int next = i + 1;
                    if (next < end(row) && (s[next] == ' ' || s[next] == '\t'))
                        ++next;
                    hide(i, next, {start(row), end(row)});
                    prefix = next;
                }
                quotes[row - 1].push_back({r.start, prefix});
            }
        } else if (t == CMARK_NODE_ITEM || name == "tasklist") {
            int i = r.start;
            if (i < r.end && s[i] >= '0' && s[i] <= '9' && name == "tasklist") {
                auto mark = s.find('[', i);
                if (mark != s.npos && mark + 2 < size_t(end(l)) && s[mark + 2] == ']')
                    object({int(mark), int(mark + 3)}, Task{s[mark + 1] != ' '});
            } else if (i < r.end && (s[i] == '-' || s[i] == '*' || s[i] == '+')) {
                int j = i + 1;
                while (j < end(l) && s[j] == ' ')
                    ++j;
                if (name == "tasklist" && j + 2 < end(l) && s[j] == '[' && s[j + 2] == ']')
                    object({i, j + 3}, Task{s[j + 1] != ' '});
                else
                    object({i, i + 1}, Bullet{});
            }
        } else if (t == CMARK_NODE_LINK && first) {
            style("link");
            doc.links.push_back({r, cmark_node_get_url(n)});
            hide_edges();
            // An autolink displays its address. Only a Markdown link label
            // can contain authored math.
            if (r.start < size && s[r.start] != '[')
                protect(r);
        } else if (t == CMARK_NODE_IMAGE) {
            object(r, Image{cmark_node_get_url(n), plain(n)});
            protect(r);
            return;
        } else if (name == "table") {
            Table table;
            auto aligns = cmark_gfm_extensions_get_table_alignments(n);
            if (aligns)
                table.align.assign(reinterpret_cast<const char *>(aligns), cmark_gfm_extensions_get_table_columns(n));
            for (auto row = first; row; row = cmark_node_next(row)) {
                auto row_range = range(row);
                if (!row_range)
                    continue;
                Table::Row parsed{row_range->end, {}};
                for (auto cell = cmark_node_first_child(row); cell; cell = cmark_node_next(cell)) {
                    auto span = cmark_node_get_start_column(cell) ? range(cell) : std::nullopt;
                    if (span) {
                        while (!span->empty() && s[span->start] == ' ')
                            ++span->start;
                        while (!span->empty() && s[span->end - 1] == ' ')
                            --span->end;
                    }
                    parsed.cells.push_back({plain(cell), span});
                }
                table.rows.push_back(std::move(parsed));
            }
            object(r, std::move(table));
            protect(r);
            return;
        } else if (t == CMARK_NODE_THEMATIC_BREAK)
            object(r, Rule{});
        else if (t == CMARK_NODE_HTML_INLINE || t == CMARK_NODE_HTML_BLOCK) {
            protect(r);
            style("syntax");
        } else if (t == CMARK_NODE_FOOTNOTE_REFERENCE && r.length() > 3) {
            hide(r.start, r.start + 2, r);
            hide(r.end - 1, r.end, r);
            style("footnote");
        } else if (t == CMARK_NODE_FOOTNOTE_DEFINITION) {
            int a = start(l);
            doc.spans.push_back({{a, r.start}, "footnote"});
        } else if (t == CMARK_NODE_TEXT && !r.empty() && plain(n) != s.substr(r.start, r.length())) {
            for (int i = r.start; i + 1 < r.end; ++i) {
                if (math_text[i])
                    continue;
                if (s[i] == '\\' && ispunct((unsigned char)s[i + 1])) {
                    hide(i, i + 1, {i, i + 2});
                    ++i;
                } else if (s[i] == '&') {
                    cmark_strbuf decoded;
                    cmark_strbuf_init(cmark_get_default_mem_allocator(), &decoded, 8);
                    int count =
                        houdini_unescape_ent(&decoded, (const uint8_t *)s.data() + i + 1, r.end - i - 1);
                    if (count > 0) {
                        object({i, i + count + 1}, Literal{cmark_strbuf_cstr(&decoded)});
                        i += count;
                    }
                    cmark_strbuf_free(&decoded);
                }
            }
        }
        for (auto c = first; c; c = cmark_node_next(c))
            node(c);
    }
    bool escaped(int p) const {
        int k = p;
        while (k > 0 && s[k - 1] == '\\')
            --k;
        return (p - k) % 2;
    }
    // Strip exactly the containers surrounding the opening delimiter. A leading
    // greater-than sign on a later TeX line can be a comparison operator.
    int math_start(int row, int first) const {
        auto depth = quotes[first].size();
        if (depth == 0)
            return lines[row];
        if (quotes[row].size() < depth || quotes[row][depth - 1].id != quotes[first].back().id)
            return -1;
        return quotes[row][depth - 1].end;
    }
    void fold_separators(int first, int last) {
        for (int row : {first - 1, last + 1}) {
            if (row < 0 || row >= int(lines.size()) || quotes[row].size() != quotes[first].size() ||
                math_start(row, first) < 0)
                continue;
            int e = end(row + 1);
            if (e < size && s.find_first_not_of(" \t", content_start[row]) >= size_t(e))
                doc.block_spacing.push_back({lines[row], e + 1});
        }
    }
    std::vector<Range> math() {
        std::vector<Range> bodies;
        for (int i = 0; i < size; ++i) {
            if (inline_level[i] < 0 || protected_text[i])
                continue;
            bool dollar = s[i] == '$', back = s.compare(i, 2, "\\[") == 0 || s.compare(i, 2, "\\(") == 0;
            if ((!dollar && !back) || escaped(i))
                continue;
            bool block = s.compare(i, 2, "$$") == 0 || s.compare(i, 2, "\\[") == 0;
            int k = block || back ? 2 : 1;
            if (!block && dollar && (i + 1 >= size || isspace((unsigned char)s[i + 1])))
                continue;
            std::string close = back ? (block ? "\\]" : "\\)") : (block ? "$$" : "$");
            int first = std::upper_bound(lines.begin(), lines.end(), i) - lines.begin() - 1;
            int row = first;
            int j = i + k;
            bool unfinished = true, tex_command = false;
            for (; j < size; ++j) {
                if (s[j] == '\n') {
                    if (!block || row + 1 == int(lines.size()) || math_start(row + 1, first) < 0)
                        break;
                    ++row;
                    j = math_start(row, first) - 1;
                    continue;
                }
                if (protected_text[j])
                    break;
                if (s[j] == '\\' && j + 1 < size && isalpha((unsigned char)s[j + 1]) && !escaped(j))
                    tex_command = true;
                if (s.compare(j, k, close) == 0 && !escaped(j) && j > i + k) {
                    unfinished = false;
                    // Never scan across another opening dollar in prose such as "$5. Let $x$".
                    // TeX commands may leave a separator space before a closing dollar.
                    if (k == 1 && ((!tex_command && isspace((unsigned char)s[j - 1])) ||
                                   (j + 1 < size && isdigit((unsigned char)s[j + 1]))))
                        break;
                    bool own_line = s.find_first_not_of(" \t", content_start[first]) == size_t(i) &&
                                    s.find_first_not_of(" \t", j + k) >= size_t(end(row + 1));
                    bool display = block && (own_line || (first != row && s[i + k] == '\n'));
                    std::string tex;
                    for (int line = first; line <= row; ++line) {
                        int a = line == first ? i + k : math_start(line, first);
                        int b = line == row ? j : end(line + 1);
                        if (line != first)
                            tex += '\n';
                        tex.append(s, a, b - a);
                    }
                    int body_start = i + k, body_end = j;
                    if (first != row) {
                        if (s.find_first_not_of(" \t", body_start) == size_t(end(first + 1)))
                            body_start = math_start(first + 1, first);
                        if (s.find_first_not_of(" \t", math_start(row, first)) == size_t(j))
                            body_end = std::max(body_start, lines[row] - 1);
                    }
                    Equation formula{std::move(tex), {body_start, body_end}};
                    if (display) {
                        std::optional<Range> standalone;
                        if (own_line && s.find_first_not_of(" \t>", lines[first]) == size_t(i))
                            standalone = Range{lines[first], end(row + 1)};
                        object({i, j + k}, DisplayMath{std::move(formula), standalone});
                    } else {
                        object({i, j + k}, InlineMath{std::move(formula), inline_level[i]});
                    }
                    bodies.push_back({i + k, j});
                    i = j + k - 1;
                    break;
                }
            }
            if (unfinished && i + k < j)
                bodies.push_back({i + k, j});
        }
        return bodies;
    }
    Document run() {
        std::string shadow = s;
        auto delimiter = [&](int row, std::string_view marker) {
            std::string_view line(s.data() + start(row), end(row) - start(row));
            return line.substr(0, marker.size()) == marker &&
                   line.find_first_not_of(" \t", marker.size()) == line.npos;
        };
        if (delimiter(1, "---")) {
            for (int l = 2; l <= int(lines.size()); ++l) {
                if (!delimiter(l, "---") && !delimiter(l, "..."))
                    continue;
                Range r{0, end(l)};
                protect(r);
                doc.spans.push_back({r, "front"});
                doc.code.push_back({r, {start(2), start(l)}, {0, 0}, "yaml", false});
                for (int i = 0; i < r.end; ++i)
                    if (shadow[i] != '\n')
                        shadow[i] = ' ';
                break;
            }
        }
        // Recognize the literal site-relative asset expression used by Jekyll posts.
        // Padding keeps all following source positions exact. No template is executed.
        static const std::regex asset(
            R"rx(\(\{\{\s*["']([^"'\n]+)["']\s*\|\s*(?:absolute_url|relative_url)\s*\}\}\))rx");
        bool expanded_assets = false;
        for (std::sregex_iterator it(s.begin(), s.end(), asset), end; it != end; ++it) {
            auto m = *it;
            std::string url = "<" + m[1].str() + ">";
            if (url[1] != '/')
                url.insert(1, "/");
            int room = m.length() - 2;
            if (int(url.size()) > room)
                continue;
            url.resize(room, ' ');
            shadow.replace(m.position() + 1, room, url);
            expanded_assets = true;
        }
        auto front = doc;
        auto front_protected = protected_text;
        cmark_gfm_core_extensions_ensure_registered();
        auto walk = [&] {
            auto parser = cmark_parser_new(CMARK_OPT_FOOTNOTES | CMARK_OPT_SOURCEPOS);
            for (auto id : {"table", "tasklist", "strikethrough", "autolink", "tagfilter"})
                cmark_parser_attach_syntax_extension(parser, cmark_find_syntax_extension(id));
            cmark_parser_feed(parser, shadow.data(), shadow.size());
            auto root = cmark_parser_finish(parser);
            node(root);
            cmark_node_free(root);
            cmark_parser_free(parser);
        };
        walk();
        // Template examples inside code must retain their original text in the literal.
        bool restore_code = false;
        if (expanded_assets) {
            for (const auto &code : doc.code) {
                int start = code.range.start, length = code.range.length();
                if (code.literal && shadow.compare(start, length, s, start, length) != 0) {
                    shadow.replace(start, length, s, start, length);
                    restore_code = true;
                }
            }
        }
        auto before = doc.objects.size();
        auto math_input = math();
        if (doc.objects.size() > before || restore_code) {
            // TeX subscripts, asterisks and escapes belong to TeX. Mask the islands
            // without moving cmark’s byte columns or altering the editable source.
            std::vector<Object> formulas(doc.objects.begin() + before, doc.objects.end());
            auto titles = doc.headings;
            for (auto &o : formulas) {
                int line = std::upper_bound(lines.begin(), lines.end(), o.range.start) - lines.begin() - 1;
                int first = line;
                for (int i = o.range.start; i < o.range.end; ++i) {
                    math_text[i] = true;
                    if (shadow[i] == '\n')
                        ++line;
                    else if (i >= math_start(line, first))
                        shadow[i] = 'x';
                }
            }
            doc = std::move(front);
            protected_text = std::move(front_protected);
            content_start = lines;
            for (auto &line : quotes)
                line.clear();
            walk();
            auto old = titles.begin();
            for (auto &heading : doc.headings) {
                while (old != titles.end() && old->offset < heading.offset)
                    ++old;
                if (old != titles.end() && old->offset == heading.offset)
                    heading.title = std::move(old->title);
            }
            for (auto &o : formulas)
                doc.objects.push_back(std::move(o));
        }
        doc.math_input = std::move(math_input);
        auto row_of = [&](int byte) {
            return int(std::upper_bound(lines.begin(), lines.end(), byte) - lines.begin()) - 1;
        };
        for (const auto &code : doc.code)
            if (code.fenced)
                fold_separators(row_of(code.range.start), row_of(code.range.end));
        for (auto &o : doc.objects) {
            auto row = row_of(o.range.start);
            o.quoted = !quotes[row].empty();
            if (auto math = o.as<DisplayMath>(); math && math->lines) {
                int closing = row_of(o.range.end);
                o.preview_offset = lines[closing];
                if (s[o.range.start] == '$')
                    fold_separators(row, closing);
            } else if (o.quoted && o.range.start == content_start[row] &&
                       s.find_first_not_of(" \t>", lines[row]) == size_t(o.range.start)) {
                o.preview_offset = lines[row];
            }
        }
        return std::move(doc);
    }
};
} // namespace
Document parse_markdown(const std::string &source) {
    return Reader(source).run();
}
