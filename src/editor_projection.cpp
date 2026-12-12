#include "editor.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>

void Editor::color_code(const CodeBlock &code) {
    auto lang = language(code.id);
    if (!lang || code.body.b <= code.body.a)
        return;
    auto key = code.id + "\n" + contents.substr(code.body.a, code.body.b - code.body.a);
    int base = std::lower_bound(offsets.begin(), offsets.end(), code.body.a) - offsets.begin();
    auto paint = [&](const std::vector<Token> &runs) {
        for (auto &t : runs)
            apply(t.tag, {offsets[base + t.start], offsets[base + t.end]});
    };
    if (auto found = tokens.find(key); found != tokens.end()) {
        paint(found->second);
        return;
    }
    if (tokens.size() > 256)
        tokens.clear();
    auto &runs = tokens[key];
    auto tmp = gtk_source_buffer_new_with_language(lang);
    gtk_source_buffer_set_style_scheme(tmp, gtk_source_buffer_get_style_scheme(buffer));
    auto tb = GTK_TEXT_BUFFER(tmp);
    gtk_text_buffer_set_text(tb, contents.data() + code.body.a, code.body.b - code.body.a);
    GtkTextIter a, z;
    gtk_text_buffer_get_bounds(tb, &a, &z);
    gtk_source_buffer_ensure_highlight(tmp, &a, &z);

    while (!gtk_text_iter_is_end(&a)) {
        auto end = a;
        gtk_text_iter_forward_to_tag_toggle(&end, nullptr);
        auto tags = gtk_text_iter_get_tags(&a);
        for (auto l = tags; l; l = l->next) {
            gboolean has = false;
            g_object_get(l->data, "foreground-set", &has, nullptr);
            if (!has)
                continue;
            GdkRGBA *rgba = nullptr;
            g_object_get(l->data, "foreground-rgba", &rgba, nullptr);
            if (!rgba)
                continue;
            auto color = gdk_rgba_to_string(rgba);
            std::string key = "token-" + std::string(color);
            auto tag = named(key);
            if (!tag)
                tag = gtk_text_buffer_create_tag(GTK_TEXT_BUFFER(buffer), key.c_str(), "foreground-rgba",
                                                 rgba, nullptr);
            g_free(color);
            gdk_rgba_free(rgba);
            runs.push_back({gtk_text_iter_get_offset(&a), gtk_text_iter_get_offset(&end), tag});
        }
        g_slist_free(tags);
        a = end;
    }
    g_object_unref(tmp);
    paint(runs);
}

void Editor::refresh() {
    if (refreshing)
        return;
    refreshing = true;
    auto tb = GTK_TEXT_BUFFER(buffer);
    bool edited = changed;
    changed = false;
    if (edited) {
        contents = text();
        offsets.clear();
        for (auto p = contents.c_str(); *p; p = g_utf8_next_char(p))
            offsets.push_back(p - contents.c_str());
        offsets.push_back(contents.size());
        doc = parse_markdown(contents);
        if (!source && projection_stale) {
            synchronize_projection();
            projection_stale = false;
            GtkTextIter insert, bound;
            gtk_text_buffer_get_iter_at_mark(history, &insert, gtk_text_buffer_get_insert(history));
            gtk_text_buffer_get_iter_at_mark(history, &bound, gtk_text_buffer_get_selection_bound(history));
            insert = from_source_offset(gtk_text_iter_get_offset(&insert));
            bound = from_source_offset(gtk_text_iter_get_offset(&bound));
            gtk_text_buffer_select_range(tb, &insert, &bound);
        } else if (!source)
            index_anchors();
    }
    if (source) {
        refreshing = false;
        if (edited && updated)
            updated(true);
        return;
    }
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(tb, &cursor, gtk_text_buffer_get_insert(tb));
    // Keep the projection stable under a drag or a Shift+arrow selection.
    int pos = gtk_text_buffer_get_has_selection(tb) && !edited ? byte_cursor : byte(cursor);
    byte_cursor = pos;
    std::vector<int> signature;
    for (int i = 0; i < int(doc.syntax.size()); ++i)
        if (doc.syntax[i].owner.contains(pos))
            signature.push_back(i);
    for (int i = 0; i < int(doc.objects.size()); ++i)
        if (doc.objects[i].range.contains(pos))
            signature.push_back(-i - 1);
    int old_code = active_code;
    active_code = -1;
    for (int i = 0; i < int(doc.code.size()); ++i)
        if (doc.code[i].fenced && doc.code[i].range.contains(pos))
            active_code = i;
    if (!edited && !force && !geometry_changed && old_code == active_code &&
        signature == active_signature) {
        refreshing = false;
        return;
    }
    bool reset = force || edited;
    active_signature = std::move(signature);
    bool modified = gtk_text_buffer_get_modified(tb);
    GtkTextIter first, last;
    gtk_text_buffer_get_bounds(tb, &first, &last);
    if (reset)
        gtk_text_buffer_remove_all_tags(tb, &first, &last);
    else {
        gtk_text_buffer_remove_tag(tb, named("conceal"), &first, &last);
        gtk_text_buffer_remove_tag(tb, named("formula-source"), &first, &last);
        gtk_text_buffer_remove_tag(tb, named("inline-formula-source"), &first, &last);
        gtk_text_buffer_remove_tag(tb, named("fence-margin"), &first, &last);
    }
    gtk_widget_set_visible(languages, active_code >= 0);
    if (active_code >= 0) {
        auto l = language(doc.code[active_code].id);
        std::string id = l ? gtk_source_language_get_id(l) : "";
        if (id == "python")
            id = "python2";
        else if (id == "python3")
            id = "python";
        auto f = std::find(language_ids.begin(), language_ids.end(), id);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(languages), f - language_ids.begin());
    }
    if (reset) {
        for (auto &s : doc.spans)
            apply(named(s.style), s.range);
        for (auto &c : doc.code)
            color_code(c);
    }
    for (auto &h : doc.syntax)
        if (!h.owner.contains(pos))
            apply(named("conceal"), h.range);
    for (auto r : doc.block_spacing)
        apply(named("conceal"), r);
    std::vector<Preview> previews;
    std::unordered_map<std::string, Visual> used;
    int monitor_scale = gtk_widget_get_scale_factor(view);
    for (auto &o : doc.objects) {
        bool editing = o.range.contains(pos);
        bool math = o.kind == Kind::DisplayMath || o.kind == Kind::InlineMath;
        if (editing && math) {
            apply(named(o.kind == Kind::DisplayMath ? "formula-source" : "inline-formula-source"), o.range);
        }
        bool below = editing && o.kind == Kind::DisplayMath;
        int available = std::max(1, column - (o.quoted ? 14 : 0));
        // Tables rewrap and equation numbers align to the column. Other objects
        // have an intrinsic size and can keep their surface across allocations.
        bool reflow = o.kind == Kind::Table || o.kind == Kind::Rule ||
                      (o.kind == Kind::DisplayMath && o.value.find("\\tag") != std::string::npos);
        int render_width = reflow ? std::max(1, available * 100 / zoom) : 780;
        std::string key = std::to_string(int(o.kind)) + "/" + std::to_string(render_width) + "/" +
                          std::to_string(zoom) + "/" + prose_family + " " +
                          contents.substr(o.range.a, o.range.b - o.range.a);
        key += (dark ? "/dark/" : "/light/") + std::to_string(monitor_scale);
        // A reference definition can change the destination without touching the image markup.
        if (o.kind == Kind::Picture)
            key += '\0' + folder + '\0' + workspace + '\0' + o.value;
        if (editing && !below) {
            if (auto cached = pictures.find(key); cached != pictures.end())
                used.emplace(key, cached->second);
            continue;
        }
        auto existing = used.find(key);
        auto cached = pictures.find(key);
        auto drawable = o;
        const std::string *base = &folder;
        if (o.kind == Kind::Picture && !workspace.empty() && !o.value.empty() && o.value[0] == '/') {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(o.value, ec)) {
                drawable.value = std::filesystem::path(o.value).relative_path().string();
                base = &workspace;
            }
        }
        auto vis = existing != used.end()     ? existing->second
                   : cached != pictures.end() ? cached->second
                                              : paint_object(drawable, *base, render_width, dark,
                                                             prose_family, monitor_scale * zoom / 100.);
        if (cached == pictures.end() && existing == used.end())
            vis.depth = std::lround(vis.depth * zoom / 100.);
        used.emplace(key, vis);
        if (!vis.surface && !vis.texture)
            continue;
        if (!below) {
            if (o.display_lines.b > o.display_lines.a) {
                // Keep the closing line's newline with the drawing. The opening
                // line, TeX and quoting syntax collapse to zero-height lines.
                apply(named("conceal"), {o.display_lines.a, o.preview_offset});
                apply(named("conceal"), {o.preview_offset, o.display_lines.b});
            } else {
                apply(named("conceal"), o.range);
            }
        }
        previews.push_back({o.range, o.kind, below ? o.range.b : o.preview_offset, available,
                            !below, vis, key, o.description});
    }
    reconcile(previews);
    // Give both forms of a fence the same paragraph margins. The closing
    // fence and an optional separator may each be a zero-height paragraph.
    auto margin = named("fence-margin");
    auto space_above = [&](GtkTextIter at) {
        gtk_text_iter_set_line_offset(&at, 0);
        auto end = at;
        gtk_text_iter_forward_line(&end);
        gtk_text_buffer_apply_tag(tb, margin, &at, &end);
    };
    for (const auto &code : doc.code) {
        if (!code.fenced)
            continue;
        space_above(iter(code.range.contains(pos) ? code.range.a : code.body.a));
        auto next = iter(code.range.b);
        if (gtk_text_iter_forward_visible_line(&next))
            space_above(next);
    }
    pictures.swap(used);
    if (reset || old_code != active_code)
        update_decorations();
    queue_copy_buttons();
    geometry_changed = false;
    gtk_text_buffer_set_modified(tb, modified);
    force = false;
    refreshing = false;
    gtk_widget_queue_draw(view);
    if (updated)
        updated(edited);
}
void Editor::queue_copy_buttons() {
    if (source || pending_buttons || (doc.code.empty() && copy_buttons.empty()))
        return;
    // Resolve the visible lines after the text projection and layout have updated.
    pending_buttons = g_idle_add(+[](gpointer p) -> gboolean {
        auto e = static_cast<Editor *>(p);
        e->pending_buttons = 0;
        if (!e->source)
            e->update_copy_buttons();
        return G_SOURCE_REMOVE;
    }, this);
}

void Editor::update_copy_buttons() {
    if (doc.code.empty() && copy_buttons.empty())
        return;
    auto tv = GTK_TEXT_VIEW(view);
    GdkRectangle clip;
    gtk_text_view_get_visible_rect(tv, &clip);
    if (!gtk_widget_get_mapped(view) || clip.height <= 0)
        return;
    GtkTextIter top, bottom;
    gtk_text_view_get_line_at_y(tv, &top, clip.y, nullptr);
    gtk_text_view_get_line_at_y(tv, &bottom, clip.y + clip.height, nullptr);
    if (!gtk_text_iter_ends_line(&bottom))
        gtk_text_iter_forward_to_line_end(&bottom);
    int first = byte(top), last = byte(bottom);
    auto block = std::lower_bound(doc.code.begin(), doc.code.end(), first,
                                  [](const CodeBlock &c, int p) { return c.range.b < p; });
    auto unused = copy_buttons;
    for (; block != doc.code.end() && block->range.a <= last; ++block) {
        if (!block->literal)
            continue;
        size_t index = block - doc.code.begin();
        GtkTextIter at;
        gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(buffer), &at, decorations[index].start);
        if (gtk_text_iter_get_line(&at) < gtk_text_iter_get_line(&top))
            continue;
        GdkRectangle glyph;
        gtk_text_view_get_iter_location(tv, &at, &glyph);
        auto &button = copy_buttons[index];
        if (!button) {
            button = gtk_button_new_from_icon_name("edit-copy-symbolic");
            gtk_widget_set_tooltip_text(button, "Copy code");
            gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                           "Copy code", -1);
            gtk_widget_add_css_class(button, "flat");
            gtk_widget_add_css_class(button, "copy-code-button");
            gtk_widget_set_focus_on_click(button, false);
            g_signal_connect_swapped(button, "clicked", G_CALLBACK(+[](Editor *e, GtkButton *b) {
                                         e->copy_code(GTK_WIDGET(b));
                                     }), this);
            gtk_widget_set_halign(button, GTK_ALIGN_END);
            gtk_widget_set_valign(button, GTK_ALIGN_START);
            gtk_overlay_add_overlay(GTK_OVERLAY(write_overlay), button);
        }
        GtkRequisition size;
        gtk_widget_get_preferred_size(button, nullptr, &size);
        int width = size.width - gtk_widget_get_margin_end(button);
        int height = size.height - gtk_widget_get_margin_top(button);
        constexpr int gap = 6;
        if (width + 2 * gap > copy_gutter) {
            copy_gutter = width + 2 * gap;
            resized(gtk_widget_get_width(view));
        }
        int y;
        gtk_text_view_buffer_to_window_coords(tv, GTK_TEXT_WINDOW_WIDGET, 0, glyph.y, nullptr, &y);
        gtk_widget_set_margin_end(button, gtk_text_view_get_right_margin(tv) - width - gap);
        gtk_widget_set_margin_top(button, std::max(0, y + (glyph.height - height) / 2));
        unused.erase(index);
    }
    for (auto [index, button] : unused) {
        gtk_overlay_remove_overlay(GTK_OVERLAY(write_overlay), button);
        copy_buttons.erase(index);
    }
}

void Editor::copy_code(GtkWidget *button) {
    auto found = std::find_if(copy_buttons.begin(), copy_buttons.end(),
                              [&](const auto &entry) { return entry.second == button; });
    if (source || found == copy_buttons.end() || found->first >= decorations.size())
        return;
    // A keystroke can precede the idle reparse. Follow the panel's mark to its current block.
    GtkTextIter at;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(buffer), &at, decorations[found->first].start);
    int offset = source_offset(at);
    if (changed)
        refresh();
    for (const auto &code : doc.code)
        if (code.literal && code.range.contains(offsets.at(offset))) {
            gdk_clipboard_set_text(gtk_widget_get_clipboard(view), code.literal->c_str());
            return;
        }
}
static void track_mark(GtkTextMark *&mark, const GtkTextIter &at, bool left_gravity) {
    auto buffer = gtk_text_iter_get_buffer(&at);
    if (!mark) {
        mark = gtk_text_buffer_create_mark(buffer, nullptr, &at, left_gravity);
        return;
    }
    GtkTextIter old;
    gtk_text_buffer_get_iter_at_mark(buffer, &old, mark);
    if (!gtk_text_iter_equal(&old, &at))
        gtk_text_buffer_move_mark(buffer, mark, &at);
}

void Editor::trim_decorations(size_t count) {
    while (decorations.size() > count) {
        auto &unused = decorations.back();
        gtk_text_buffer_delete_mark(GTK_TEXT_BUFFER(buffer), unused.start);
        gtk_text_buffer_delete_mark(GTK_TEXT_BUFFER(buffer), unused.end);
        decorations.pop_back();
    }
}

void Editor::update_decorations() {
    // GTK can snapshot after an edit but before refresh reparses the Markdown.
    // Marks follow the text during that interval, even when an earlier paragraph moves.
    size_t count = 0;
    auto track = [&](Range range, Decoration::Style style) {
        if (count == decorations.size())
            decorations.emplace_back();
        auto &d = decorations[count++];
        d.style = style;
        d.draw_when_empty = range.a == range.b; // An empty fenced block still has a panel.
        track_mark(d.start, iter(range.a), false);
        track_mark(d.end, iter(range.b), true);
    };
    for (const auto &code : doc.code) {
        Range painted = code.fenced && !code.range.contains(byte_cursor) ? code.body : code.range;
        track(painted, code.fenced ? Decoration::FencedPanel : Decoration::Panel);
    }
    for (const auto &span : doc.spans) {
        if (span.style == "quote")
            track(span.range, Decoration::QuoteBar);
        else if (span.style == "h1" || span.style == "h2")
            track(span.range, Decoration::HeadingRule);
    }
    trim_decorations(count);
}

void Editor::draw_rules(GtkSnapshot *snapshot) {
    if (source || refreshing || decorations.empty())
        return;
    auto tv = GTK_TEXT_VIEW(view);
    GdkRectangle clip;
    gtk_text_view_get_visible_rect(tv, &clip);
    if (clip.height <= 0)
        return;
    // Query line geometry only for blocks that can paint in this frame.
    // Measuring a distant, unlaid paragraph can change the scroll range during snapshot.
    GtkTextIter first_line, last_line;
    gtk_text_view_get_line_at_y(tv, &first_line, std::max(0, clip.y - 4), nullptr);
    gtk_text_view_get_line_at_y(tv, &last_line, clip.y + clip.height + 4, nullptr);
    gtk_text_iter_set_line_offset(&first_line, 0);
    if (!gtk_text_iter_ends_line(&last_line))
        gtk_text_iter_forward_to_line_end(&last_line);
    int left = gtk_text_view_get_left_margin(tv);
    int width = std::max(0, gtk_widget_get_width(view) - left - gtk_text_view_get_right_margin(tv));
    GdkRGBA color{.49, .49, .49, .28};
    graphene_rect_t rect;
    // Render one panel per block. An empty paragraph has no glyphs on which
    // GTK can paint a paragraph-background tag.
    GdkRGBA panel;
    gdk_rgba_parse(&panel, dark ? "#2a3332" : "#f0f3f0");
    auto tb = GTK_TEXT_BUFFER(buffer);
    for (const auto &d : decorations) {
        GtkTextIter a, b;
        gtk_text_buffer_get_iter_at_mark(tb, &a, d.start);
        gtk_text_buffer_get_iter_at_mark(tb, &b, d.end);
        if (d.draw_when_empty)
            gtk_text_iter_order(&a, &b);
        else if (gtk_text_iter_compare(&a, &b) >= 0)
            continue;
        if (gtk_text_iter_compare(&b, &first_line) < 0 || gtk_text_iter_compare(&a, &last_line) > 0)
            continue;
        int top, h, bottom;
        gtk_text_view_get_line_yrange(tv, &a, &top, &h);
        gtk_text_view_get_line_yrange(tv, &b, &bottom, &h);
        if (bottom + h < clip.y || top > clip.y + clip.height)
            continue;
        if (d.style == Decoration::Panel || d.style == Decoration::FencedPanel) {
            int inset = d.style == Decoration::FencedPanel ? 10 * zoom / 100 : 0;
            graphene_rect_init(&rect, left - 8, top - 3 + inset, width + 16,
                               std::max(1, bottom + h - top + 6 - inset));
            GskRoundedRect rounded;
            gsk_rounded_rect_init_from_rect(&rounded, &rect, 7);
            gtk_snapshot_push_rounded_clip(snapshot, &rounded);
            gtk_snapshot_append_color(snapshot, &panel, &rect);
            gtk_snapshot_pop(snapshot);
        } else {
            if (d.style == Decoration::QuoteBar)
                graphene_rect_init(&rect, left, top, 3, bottom + h - top);
            else
                graphene_rect_init(&rect, left, bottom + h - 2, width, 1);
            gtk_snapshot_append_color(snapshot, &color, &rect);
        }
    }
}
struct AnchorInfo {
    std::string key;
    Range range;
    bool replaces_source;
    GtkWidget *area;
    GtkTextMark *start = nullptr, *end = nullptr;
};
void Editor::include_previews(GtkTextIter &a, GtkTextIter &b) const {
    if (gtk_text_iter_compare(&a, &b) >= 0 || source)
        return;
    auto first = a, last = b;
    for (auto anchor : anchors) {
        if (gtk_text_child_anchor_get_deleted(anchor))
            continue;
        GtkTextIter at;
        gtk_text_buffer_get_iter_at_child_anchor(active_buffer(), &at, anchor);
        if (!gtk_text_iter_in_range(&at, &first, &last))
            continue;
        auto info = static_cast<AnchorInfo *>(g_object_get_data(G_OBJECT(anchor), "preview"));
        // The live preview below editable LaTeX contributes no text to a selection or deletion.
        if (!info->replaces_source)
            continue;
        GtkTextIter start, end;
        gtk_text_buffer_get_iter_at_mark(active_buffer(), &start, info->start);
        gtk_text_buffer_get_iter_at_mark(active_buffer(), &end, info->end);
        if (gtk_text_iter_compare(&start, &a) < 0)
            a = start;
        if (gtk_text_iter_compare(&end, &b) > 0)
            b = end;
    }
}
Range Editor::selection_range() {
    if (changed)
        refresh();
    GtkTextIter a, b;
    gtk_text_buffer_get_selection_bounds(active_buffer(), &a, &b);
    include_previews(a, b);
    return {byte(a), byte(b)};
}
static void release_anchor(GtkTextBuffer *buffer, GtkTextChildAnchor *anchor) {
    auto info = static_cast<AnchorInfo *>(g_object_get_data(G_OBJECT(anchor), "preview"));
    gtk_text_buffer_delete_mark(buffer, info->start);
    gtk_text_buffer_delete_mark(buffer, info->end);
    g_object_unref(anchor);
}

static void size_preview(GtkWidget *area, const Visual &image, bool display, int available, int zoom) {
    double scale = std::min(zoom / 100., double(available) / std::max(1, image.width));
    if (image.texture) {
        int w = std::ceil(image.width * scale), h = std::ceil(image.height * scale);
        auto snapshot = gtk_snapshot_new();
        graphene_rect_t bounds;
        graphene_rect_init(&bounds, 0, 0, w, h);
        gtk_snapshot_append_texture(snapshot, image.texture.get(), &bounds);
        auto paintable = gtk_snapshot_free_to_paintable(snapshot, &bounds.size);
        gtk_picture_set_paintable(GTK_PICTURE(area), paintable);
        g_object_unref(paintable);
        return;
    }
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area),
                                       display ? available : std::ceil(image.width * scale));
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area),
                                        std::ceil(image.height * scale) + (display ? 12 : 0));
}
void Editor::index_anchors() {
    auto tb = GTK_TEXT_BUFFER(buffer);
    std::vector<std::pair<int, GtkTextChildAnchor *>> ordered;
    for (auto a : anchors) {
        if (gtk_text_child_anchor_get_deleted(a)) {
            release_anchor(tb, a);
            continue;
        }
        GtkTextIter at;
        gtk_text_buffer_get_iter_at_child_anchor(tb, &at, a);
        ordered.emplace_back(gtk_text_iter_get_offset(&at), a);
    }
    std::sort(ordered.begin(), ordered.end());
    anchors.clear();
    anchor_bytes.clear();
    for (auto [position, anchor] : ordered) {
        anchor_bytes.push_back(offsets.at(position - anchors.size()));
        anchors.push_back(anchor);
    }
}
void Editor::reconcile(std::vector<Preview> &previews) {
    std::map<int, Preview *> desired;
    for (auto &p : previews)
        desired[p.offset] = &p;
    auto tb = GTK_TEXT_BUFFER(buffer);
    bool removed = false;
    for (size_t i = 0; i < anchors.size(); ++i) {
        auto anchor = anchors[i];
        auto at = desired.find(anchor_bytes[i]);
        auto info = static_cast<AnchorInfo *>(g_object_get_data(G_OBJECT(anchor), "preview"));
        GtkTextIter a;
        gtk_text_buffer_get_iter_at_child_anchor(tb, &a, anchor);
        auto b = a;
        gtk_text_iter_forward_char(&b);
        if (at != desired.end() && at->second->key == info->key) {
            auto p = at->second;
            info->range = p->range;
            info->replaces_source = p->replaces_source;
            if (geometry_changed)
                size_preview(info->area, p->image, p->kind == Kind::DisplayMath, p->width, zoom);
            if (p->kind == Kind::InlineMath && p->image.depth > 0) {
                auto tag = named("math-depth-" + std::to_string(p->image.depth));
                if (tag)
                    gtk_text_buffer_apply_tag(tb, tag, &a, &b);
            }
            desired.erase(at);
        } else {
            gtk_text_buffer_delete(tb, &a, &b);
            removed = true;
        }
    }
    if (removed)
        index_anchors();
    // A descending insertion leaves all earlier byte-to-buffer mappings valid.
    for (auto it = desired.rbegin(); it != desired.rend(); ++it)
        mount(*it->second);
    if (!desired.empty())
        index_anchors();
    // These marks follow edits even between a keystroke and the next reparse.
    // Insertions at either edge belong outside the preview's Markdown.
    for (auto anchor : anchors) {
        auto info = static_cast<AnchorInfo *>(g_object_get_data(G_OBJECT(anchor), "preview"));
        auto start = iter(info->range.a), end = iter(info->range.b);
        while (gtk_text_iter_get_child_anchor(&start))
            gtk_text_iter_forward_char(&start);
        track_mark(info->start, start, false);
        track_mark(info->end, end, true);
    }
}
void Editor::clear_anchors() {
    auto tb = GTK_TEXT_BUFFER(buffer);
    for (auto anchor : anchors) {
        if (!gtk_text_child_anchor_get_deleted(anchor)) {
            GtkTextIter a;
            gtk_text_buffer_get_iter_at_child_anchor(tb, &a, anchor);
            auto b = a;
            gtk_text_iter_forward_char(&b);
            gtk_text_buffer_delete(tb, &a, &b);
        }
        release_anchor(tb, anchor);
    }
    anchors.clear();
    anchor_bytes.clear();
}
void Editor::mount(const Preview &preview) {
    auto tb = GTK_TEXT_BUFFER(buffer);
    auto it = iter(preview.offset);
    auto anchor = gtk_text_buffer_create_child_anchor(tb, &it);
    anchors.push_back(GTK_TEXT_CHILD_ANCHOR(g_object_ref(anchor)));
    // Generic drawing areas don't expose their accessible labels to screen readers.
    auto area = preview.image.texture ? gtk_picture_new()
                                     : GTK_WIDGET(g_object_new(GTK_TYPE_DRAWING_AREA, "accessible-role",
                                                               GTK_ACCESSIBLE_ROLE_IMG, nullptr));
    if (preview.image.texture)
        gtk_picture_set_can_shrink(GTK_PICTURE(area), false);
    auto info = new AnchorInfo{preview.key, preview.range, preview.replaces_source, area};
    g_object_set_data_full(
        G_OBJECT(anchor), "preview", info, +[](gpointer p) { delete static_cast<AnchorInfo *>(p); });
    GtkTextIter a;
    gtk_text_buffer_get_iter_at_child_anchor(tb, &a, anchor);
    auto b = a;
    gtk_text_iter_forward_char(&b);
    gtk_text_buffer_remove_all_tags(tb, &a, &b);
    if (preview.kind == Kind::InlineMath && preview.image.depth > 0) {
        auto name = "math-depth-" + std::to_string(preview.image.depth);
        auto tag = named(name);
        if (!tag)
            tag = gtk_text_buffer_create_tag(tb, name.c_str(), "rise", -preview.image.depth * PANGO_SCALE,
                                             nullptr);
        gtk_text_buffer_apply_tag(tb, tag, &a, &b);
    }
    size_preview(area, preview.image, preview.kind == Kind::DisplayMath, preview.width, zoom);
    struct Drawing {
        Visual image;
        double scale;
    };
    if (!preview.image.texture)
        gtk_drawing_area_set_draw_func(
            GTK_DRAWING_AREA(area),
            +[](GtkDrawingArea *, cairo_t *cr, int w, int h, gpointer data) {
                auto d = static_cast<Drawing *>(data);
                auto img = &d->image;
                double scale = std::min(d->scale, double(w) / std::max(1, img->width));
                cairo_scale(cr, scale, scale);
                cairo_set_source_surface(cr, img->surface.get(), (w / scale - img->width) / 2,
                                         (h / scale - img->height) / 2);
                cairo_paint(cr);
            },
            new Drawing{preview.image, zoom / 100.}, +[](gpointer p) { delete static_cast<Drawing *>(p); });
    gtk_accessible_update_property(
        GTK_ACCESSIBLE(area), GTK_ACCESSIBLE_PROPERTY_LABEL,
        preview.description.empty()
            ? contents.substr(preview.range.a, preview.range.b - preview.range.a).c_str()
            : preview.description.c_str(),
        -1);
    if (preview.kind == Kind::Table) {
        auto rows = new std::vector<int>(preview.image.row_heights);
        for (auto &height : *rows)
            height = std::lround(height * zoom / 100.);
        g_object_set_data_full(
            G_OBJECT(area), "heights", rows,
            +[](gpointer p) { delete static_cast<std::vector<int> *>(p); });
    }
    gtk_widget_set_cursor_from_name(area, "text");
    auto gesture = gtk_gesture_click_new();
    struct Hit {
        Editor *editor;
        AnchorInfo *info;
        Kind kind;
        GtkWidget *area;
    };
    auto hit = new Hit{this, info, preview.kind, area};
    g_signal_connect_data(
        gesture, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer p) {
            auto h = *static_cast<Hit *>(p);
            gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
            if (h.kind == Kind::Table)
                h.editor->edit_cell(h.area, h.info->range, x, y);
            else
                h.editor->activate_object(h.info->range, h.kind);
        }),
        hit, +[](gpointer p, GClosure *) { delete static_cast<Hit *>(p); }, G_CONNECT_DEFAULT);
    gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(gesture));
    gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(view), area, anchor);
}
void Editor::edit_cell(GtkWidget *area, Range range, double x, double y) {
    auto heights = static_cast<std::vector<int> *>(g_object_get_data(G_OBJECT(area), "heights"));
    if (!heights || heights->empty())
        return;
    for (auto &o : doc.objects) {
        if (o.kind != Kind::Table || o.range.a != range.a || o.cell_ranges.empty())
            continue;
        int row = 0;
        while (row + 1 < int(heights->size()) && y >= (*heights)[row]) {
            y -= (*heights)[row];
            ++row;
        }
        auto &cells = o.cell_ranges[row];
        if (cells.empty())
            return;
        int col = std::clamp(int(x * cells.size() / std::max(1, gtk_widget_get_width(area))), 0,
                             int(cells.size()) - 1);
        auto cell = cells[col];
        std::string lead, tail;
        if (cell.a < 0) {
            int end = o.row_ends.at(row);
            while (end > range.a && (contents[end - 1] == ' ' || contents[end - 1] == '\t'))
                --end;
            unsigned slashes = 0;
            for (int i = end - 2; i >= range.a && contents[i] == '\\'; --i)
                ++slashes;
            lead = end > range.a && contents[end - 1] == '|' && slashes % 2 == 0 ? " " : " | ";
            for (int i = col - 1; i >= 0 && cells[i].a < 0; --i)
                lead += " | ";
            cell = {end, end};
            tail = " |";
        }
        if (cell.a < range.a || cell.b > range.b) {
            jump(range.a);
            return;
        }
        close_cell();
        // Keep the field outside the text view's input-method and key controllers.
        // The rendered table can now reflow while its cell is being typed.
        int top = 0;
        for (int i = 0; i < row; ++i)
            top += (*heights)[i];
        int cell_width = gtk_widget_get_width(area) / cells.size();
        graphene_point_t local{float(col * cell_width), float(top)}, where;
        if (!gtk_widget_compute_point(area, pane, &local, &where))
            return;
        auto entry = gtk_entry_new();
        cell_entry = entry;
        gtk_widget_set_halign(entry, GTK_ALIGN_START);
        gtk_widget_set_valign(entry, GTK_ALIGN_START);
        gtk_widget_set_margin_start(entry, std::max(0, int(where.x)));
        gtk_widget_set_margin_top(entry, std::max(0, int(where.y)));
        gtk_widget_set_size_request(entry, cell_width, (*heights)[row]);
        gtk_overlay_add_overlay(GTK_OVERLAY(pane), entry);
        gtk_editable_set_text(GTK_EDITABLE(entry), contents.substr(cell.a, cell.b - cell.a).c_str());
        struct Edit {
            Editor *editor;
            Range cell;
            std::string lead, tail;
        };
        g_signal_connect_data(
            entry, "changed", G_CALLBACK(+[](GtkEditable *field, gpointer p) {
                auto edit = static_cast<Edit *>(p);
                auto e = edit->editor;
                std::string value = gtk_editable_get_text(field);
                std::string escaped;
                int slashes = 0;
                for (char c : value) {
                    if (c == '|' && slashes % 2 == 0)
                        escaped += '\\';
                    escaped += c;
                    slashes = c == '\\' ? slashes + 1 : 0;
                }
                if (e->changed)
                    e->refresh();
                auto tb = GTK_TEXT_BUFFER(e->buffer);
                GtkTextIter cursor;
                gtk_text_buffer_get_iter_at_mark(tb, &cursor, gtk_text_buffer_get_insert(tb));
                auto mark = gtk_text_buffer_create_mark(tb, nullptr, &cursor, false);
                auto replacement = edit->lead + escaped + edit->tail;
                e->replace(edit->cell, replacement);
                edit->cell.b = edit->cell.a + replacement.size();
                gtk_text_buffer_get_iter_at_mark(tb, &cursor, mark);
                gtk_text_buffer_place_cursor(tb, &cursor);
                gtk_text_buffer_delete_mark(tb, mark);
            }),
            new Edit{this, cell, std::move(lead), std::move(tail)},
            +[](gpointer p, GClosure *) { delete static_cast<Edit *>(p); }, G_CONNECT_DEFAULT);
        g_signal_connect_swapped(entry, "activate", G_CALLBACK(+[](Editor *e) {
                                     e->close_cell();
                                     gtk_widget_grab_focus(e->view);
                                 }),
                                 this);
        auto focus = gtk_event_controller_focus_new();
        g_signal_connect_swapped(focus, "leave", G_CALLBACK(+[](Editor *e) {
            // GTK is still walking the old focus widget's parents during leave.
            if (!e->cell_entry || e->pending_cell_close)
                return;
            e->pending_cell_close = g_idle_add(+[](gpointer data) -> gboolean {
                auto editor = static_cast<Editor *>(data);
                editor->pending_cell_close = 0;
                if (!(gtk_widget_get_state_flags(editor->cell_entry) & GTK_STATE_FLAG_FOCUS_WITHIN))
                    editor->close_cell();
                return G_SOURCE_REMOVE;
            }, e);
        }), this);
        gtk_widget_add_controller(entry, focus);
        auto key = gtk_event_controller_key_new();
        g_signal_connect(key, "key-pressed",
                         G_CALLBACK(+[](GtkEventControllerKey *, guint sym, guint, GdkModifierType,
                                        gpointer p) -> gboolean {
                             if (sym != GDK_KEY_Escape)
                                 return false;
                             auto e = static_cast<Editor *>(p);
                             e->close_cell();
                             gtk_widget_grab_focus(e->view);
                             return true;
                         }),
                         this);
        gtk_widget_add_controller(entry, key);
        gtk_widget_grab_focus(entry);
        gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
        return;
    }
}
void Editor::close_cell() {
    g_clear_handle_id(&pending_cell_close, g_source_remove);
    if (!cell_entry)
        return;
    auto entry = cell_entry;
    cell_entry = nullptr;
    gtk_overlay_remove_overlay(GTK_OVERLAY(pane), entry);
}
void Editor::activate_object(Range range, Kind kind) {
    if (changed)
        refresh();
    if (kind == Kind::Task) {
        int mark = range.b - 2;
        replace({mark, mark + 1}, contents[mark] == ' ' ? "x" : " ");
        return;
    }
    for (const auto &o : doc.objects)
        if (o.kind == kind && o.range.a == range.a && o.math_body.a >= 0) {
            jump(o.math_body.a);
            return;
        }
    jump(range.a);
}
