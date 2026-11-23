#include "editor.hpp"
#include <algorithm>
#include <cmath>
#include <regex>
#include <filesystem>

// The text view owns layout, selection, input methods and accessibility. Only
// paragraph rules and continuous code panels need an extra drawing layer.
struct ManuscriptView {
    GtkTextView parent;
    Editor *editor;
};
struct ManuscriptViewClass {
    GtkTextViewClass parent;
};
G_DEFINE_TYPE(ManuscriptView, manuscript_view, GTK_TYPE_TEXT_VIEW)
static void manuscript_layer(GtkTextView *tv, GtkTextViewLayer layer, GtkSnapshot *snap) {
    if (auto parent = GTK_TEXT_VIEW_CLASS(manuscript_view_parent_class)->snapshot_layer)
        parent(tv, layer, snap);
    auto v = reinterpret_cast<ManuscriptView *>(tv);
    if (layer == GTK_TEXT_VIEW_LAYER_BELOW_TEXT && v->editor)
        v->editor->draw_rules(snap);
}
static void manuscript_allocate(GtkWidget *w, int width, int height, int baseline) {
    auto e = reinterpret_cast<ManuscriptView *>(w)->editor;
    if (e)
        e->resized(width);
    GTK_WIDGET_CLASS(manuscript_view_parent_class)->size_allocate(w, width, height, baseline);
}
void Editor::resized(int width) {
    last_width = width;
    int target = 790 * zoom / 100;
    int margin = std::max(std::min(width / 10, 32), (width - target) / 2);
    auto tv = GTK_TEXT_VIEW(view);
    gtk_text_view_set_left_margin(tv, margin);
    gtk_text_view_set_right_margin(tv, margin);
    int available = std::max(1, std::min(target, width - 2 * margin) - 10);
    if (available != column) {
        column = available;
        geometry_changed = true;
        queue(false);
    }
}
static void manuscript_view_class_init(ManuscriptViewClass *cls) {
    GTK_WIDGET_CLASS(cls)->css_changed = +[](GtkWidget *widget, GtkCssStyleChange *change) {
        GTK_WIDGET_CLASS(manuscript_view_parent_class)->css_changed(widget, change);
        auto e = reinterpret_cast<ManuscriptView *>(widget)->editor;
        if (e)
            e->sync_theme();
    };
    GTK_WIDGET_CLASS(cls)->size_allocate = manuscript_allocate;
    GTK_TEXT_VIEW_CLASS(cls)->snapshot_layer = manuscript_layer;
}
static void manuscript_view_init(ManuscriptView *) {}
static GtkSourceLanguage *language(std::string id) {
    std::transform(id.begin(), id.end(), id.begin(), g_ascii_tolower);
    static const std::map<std::string, std::string> aliases = {
        {"py", "python3"},    {"python", "python3"}, {"python2", "python"}, {"js", "js"},
        {"javascript", "js"}, {"ts", "typescript"},  {"sh", "sh"},          {"bash", "sh"},
        {"c++", "cpp"},       {"c#", "c-sharp"},     {"yml", "yaml"},       {"rb", "ruby"},
        {"rs", "rust"},       {"tex", "latex"},      {"html", "html"}};
    if (auto it = aliases.find(id); it != aliases.end())
        id = it->second;
    return gtk_source_language_manager_get_language(gtk_source_language_manager_get_default(), id.c_str());
}
Editor::Editor() {
    buffer = gtk_source_buffer_new(nullptr);
    view = GTK_WIDGET(g_object_new(manuscript_view_get_type(), "buffer", buffer, nullptr));
    reinterpret_cast<ManuscriptView *>(view)->editor = this;
    g_signal_connect(view, "notify::scale-factor", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer data) {
                         auto editor = static_cast<Editor *>(data);
                         editor->geometry_changed = true;
                         editor->queue(false);
                     }),
                     this);
    pane = gtk_overlay_new();
    auto scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_EXTERNAL,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), view);
    stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(stack), scroller, "write");
    gtk_overlay_set_child(GTK_OVERLAY(pane), stack);
    gtk_widget_set_vexpand(pane, true);
    g_signal_connect_swapped(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller)),
                             "value-changed", G_CALLBACK(+[](Editor *e) { e->close_cell(); }), this);
    gtk_widget_set_hexpand(view, true);
    gtk_widget_set_vexpand(view, true);
    gtk_widget_add_css_class(view, "paper");
    auto v = GTK_TEXT_VIEW(view);
    gtk_text_view_set_wrap_mode(v, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_top_margin(v, 32);
    gtk_text_view_set_bottom_margin(v, 100);

    gtk_text_buffer_set_enable_undo(GTK_TEXT_BUFFER(buffer), false);
    // GTK child anchors participate in buffer mutations. Keep a text-only
    // undo buffer so switching previews never becomes a user undo step.
    history = GTK_TEXT_BUFFER(gtk_source_buffer_new(nullptr));
    source_view = gtk_source_view_new_with_buffer(GTK_SOURCE_BUFFER(history));
    gtk_widget_add_css_class(source_view, "folio-source");
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(source_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(source_view), true);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(source_view), 20);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(source_view), 32);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(source_view), 32);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(source_view), 80);
    gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(source_view), 4);
    gtk_source_view_set_insert_spaces_instead_of_tabs(GTK_SOURCE_VIEW(source_view), true);
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(source_view), true);
    auto source_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(source_scroll), GTK_POLICY_EXTERNAL,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(source_scroll), source_view);
    gtk_stack_add_named(GTK_STACK(stack), source_scroll, "source");
    g_signal_connect_swapped(history, "changed", G_CALLBACK(+[](Editor *e) {
                                 if (e->source && !e->refreshing) {
                                     e->projection_stale = true;
                                     e->queue(true);
                                 }
                             }),
                             this);
    gtk_text_buffer_set_enable_undo(history, true);
    auto b = GTK_TEXT_BUFFER(buffer);
    gtk_text_buffer_create_tag(b, "strong", "weight", PANGO_WEIGHT_BOLD, nullptr);
    gtk_text_buffer_create_tag(b, "em", "style", PANGO_STYLE_ITALIC, nullptr);
    gtk_text_buffer_create_tag(b, "footnote", "rise", 5 * PANGO_SCALE, "scale", .8, nullptr);
    gtk_text_buffer_create_tag(b, "strike", "strikethrough", true, nullptr);
    gtk_text_buffer_create_tag(b, "link", "underline", PANGO_UNDERLINE_SINGLE, nullptr);
    gtk_text_buffer_create_tag(b, "syntax", nullptr);
    gtk_text_buffer_create_tag(b, "quote", "indent", 14, nullptr);
    gtk_text_buffer_create_tag(b, "inline-code", "family", "monospace", "scale", .94, nullptr);
    for (auto id : {"code-block", "front"})
        gtk_text_buffer_create_tag(b, id, "family", "monospace", "scale", .86, "indent", 10,
                                   "pixels-above-lines", 4, nullptr);
    gtk_text_buffer_create_tag(b, "inline-formula-source", "family", "monospace", "scale", .94, nullptr);
    gtk_text_buffer_create_tag(b, "formula-source", "family", "monospace", "scale", .88, nullptr);
    double scales[] = {1.95, 1.58, 1.32, 1.16, 1.08, 1.};
    for (int i = 0; i < 6; ++i)
        gtk_text_buffer_create_tag(b, ("h" + std::to_string(i + 1)).c_str(), "scale", scales[i], "weight",
                                   PANGO_WEIGHT_BOLD, "pixels-above-lines", 10, nullptr);
    gtk_text_buffer_create_tag(b, "fence-margin", "pixels-above-lines", 14, nullptr);
    gtk_text_buffer_create_tag(b, "conceal", "invisible", true, nullptr);
    auto list = gtk_string_list_new(nullptr);
    gtk_string_list_append(list, "Plain text");
    language_ids.emplace_back();
    auto mgr = gtk_source_language_manager_get_default();
    std::vector<std::pair<std::string, std::string>> langs;
    for (auto ids = gtk_source_language_manager_get_language_ids(mgr); *ids; ++ids) {
        auto l = gtk_source_language_manager_get_language(mgr, *ids);
        if (!gtk_source_language_get_hidden(l))
            langs.emplace_back(gtk_source_language_get_name(l), *ids);
    }
    std::sort(langs.begin(), langs.end());
    for (auto &[name, id] : langs) {
        gtk_string_list_append(list, name.c_str());
        language_ids.push_back(id == "python3" ? "python" : id == "python" ? "python2" : id);
    }
    languages = gtk_drop_down_new(G_LIST_MODEL(list),
                                  gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, nullptr, "string"));
    gtk_drop_down_set_enable_search(GTK_DROP_DOWN(languages), true);
    gtk_widget_set_tooltip_text(languages, "Code block language");
    gtk_widget_set_visible(languages, false);
    g_signal_connect_swapped(languages, "notify::selected",
                             G_CALLBACK(+[](Editor *e) { e->change_language(); }), this);
    g_signal_connect_swapped(b, "changed", G_CALLBACK(+[](Editor *e) { e->queue(true); }), this);
    g_signal_connect_swapped(b, "notify::cursor-position", G_CALLBACK(+[](Editor *e) { e->queue(false); }),
                             this);
    g_signal_connect(b, "insert-text",
                     G_CALLBACK(+[](GtkTextBuffer *, GtkTextIter *at, char *text, int n, gpointer data) {
                         auto e = static_cast<Editor *>(data);
                         if (e->refreshing)
                             return;
                         GtkTextIter i;
                         gtk_text_buffer_get_iter_at_offset(e->history, &i, e->source_offset(*at));
                         gtk_text_buffer_insert(e->history, &i, text, n);
                         gtk_text_buffer_place_cursor(e->history, &i);
                     }),
                     this);
    g_signal_connect(b, "delete-range",
                     G_CALLBACK(+[](GtkTextBuffer *, GtkTextIter *from, GtkTextIter *to, gpointer data) {
                         auto e = static_cast<Editor *>(data);
                         if (e->refreshing)
                             return;
                         int a = e->source_offset(*from);
                         int z = e->source_offset(*to);
                         GtkTextIter first;
                         GtkTextIter last;
                         gtk_text_buffer_get_iter_at_offset(e->history, &first, a);
                         gtk_text_buffer_get_iter_at_offset(e->history, &last, z);
                         if (a < z) {
                             gtk_text_buffer_delete(e->history, &first, &last);
                             gtk_text_buffer_place_cursor(e->history, &first);
                         }
                     }),
                     this);
    g_signal_connect(b, "begin-user-action", G_CALLBACK(+[](GtkTextBuffer *tb, gpointer p) {
                         auto e = static_cast<Editor *>(p);
                         GtkTextIter a;
                         GtkTextIter z;
                         gtk_text_buffer_get_iter_at_mark(tb, &a, gtk_text_buffer_get_insert(tb));
                         gtk_text_buffer_get_iter_at_mark(tb, &z, gtk_text_buffer_get_selection_bound(tb));
                         int first = e->source_offset(a);
                         int last = e->source_offset(z);
                         gtk_text_buffer_get_iter_at_offset(e->history, &a, first);
                         gtk_text_buffer_get_iter_at_offset(e->history, &z, last);
                         gtk_text_buffer_select_range(e->history, &a, &z);
                         gtk_text_buffer_begin_user_action(e->history);
                     }),
                     this);
    g_signal_connect_swapped(b, "end-user-action", G_CALLBACK(gtk_text_buffer_end_user_action), history);
    for (auto sig : {"copy-clipboard", "cut-clipboard"}) {
        g_signal_connect(view, sig, G_CALLBACK(+[](GtkTextView *v, gpointer data) {
                             auto name = g_signal_name(g_signal_get_invocation_hint(v)->signal_id);
                             g_signal_stop_emission_by_name(v, name);
                             static_cast<Editor *>(data)->copy(g_str_equal(name, "cut-clipboard"));
                         }),
                         this);
    }
    auto follow = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(follow), GTK_PHASE_CAPTURE);
    g_signal_connect(
        follow, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer p) {
            auto e = static_cast<Editor *>(p);
            auto ctrl = GTK_EVENT_CONTROLLER(g);
            if (!(gtk_event_controller_get_current_event_state(ctrl) & GDK_CONTROL_MASK) || !e->open_link)
                return;
            if (e->changed)
                e->refresh();
            int xx;
            int yy;
            GtkTextIter it;
            auto tv = GTK_TEXT_VIEW(e->view);
            gtk_text_view_window_to_buffer_coords(tv, GTK_TEXT_WINDOW_WIDGET, x, y, &xx, &yy);
            int trailing = 0;
            if (!gtk_text_view_get_iter_at_position(tv, &it, &trailing, xx, yy))
                return;
            int at = e->byte(it);
            for (auto &l : e->doc.links)
                if (l.range.a <= at && at < l.range.b) {
                    auto target = l.style;
                    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
                    e->open_link(target);
                    break;
                }
        }),
        this);
    gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(follow));
    auto keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(
        keys, "key-pressed",
        G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType mods,
                       gpointer p) -> gboolean {
            if ((mods & GDK_CONTROL_MASK) && (key == GDK_KEY_z || key == GDK_KEY_Z || key == GDK_KEY_y)) {
                static_cast<Editor *>(p)->undo((mods & GDK_SHIFT_MASK) || key == GDK_KEY_y);
                return true;
            }
            if (key == GDK_KEY_Tab && !(mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK)))
                return static_cast<Editor *>(p)->indent_code();
            return (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) &&
                   !(mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK)) &&
                   static_cast<Editor *>(p)->enter();
        }),
        this);
    gtk_widget_add_controller(view, keys);
    zoom_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(gtk_widget_get_display(view), GTK_STYLE_PROVIDER(zoom_css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    set_fonts(prose_family, code_family);
    sync_theme();
    queue(true);
}
void Editor::sync_theme() {
    if (!named("formula-source"))
        return;
    GdkRGBA fg{};
    gtk_widget_get_color(view, &fg);
    gboolean prefer_dark = false;
    g_object_get(gtk_widget_get_settings(view), "gtk-application-prefer-dark-theme", &prefer_dark, nullptr);
    bool next = prefer_dark || (fg.red > .7 && fg.green > .7 && fg.blue > .7);
    if (theme_initialized && next == dark)
        return;
    theme_initialized = true;
    dark = next;
    auto scheme = gtk_source_style_scheme_manager_get_scheme(gtk_source_style_scheme_manager_get_default(),
                                                             dark ? "Adwaita-dark" : "Adwaita");
    gtk_source_buffer_set_style_scheme(buffer, scheme);
    gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(history), scheme);
    auto bg = dark ? "#303337" : "#f2f3f4";
    auto muted = dark ? "#acb1b8" : "#686c73";
    g_object_set(named("link"), "foreground", dark ? "#98bdf3" : "#386ca0", nullptr);
    for (auto id : {"syntax", "quote"})
        g_object_set(named(id), "foreground", muted, nullptr);
    for (auto id : {"inline-code", "inline-formula-source"})
        g_object_set(named(id), "background", bg, nullptr);
    g_object_set(named("formula-source"), "paragraph-background", bg, nullptr);
    tokens.clear();
    force = true;
    queue(false);
}
static std::string css_family(const std::string &family) {
    std::string quoted = "\"";
    for (char c : family) {
        if (c == '\\' || c == '"')
            quoted += '\\';
        if (static_cast<unsigned char>(c) >= 32)
            quoted += c;
    }
    return quoted + '"';
}
void Editor::set_location(const std::string &base, const std::string &root) {
    if (folder == base && workspace == root)
        return;
    folder = base;
    workspace = root;
    pictures.clear();
    force = true;
    queue(false);
}
void Editor::set_fonts(std::string prose, std::string code) {
    prose_family = std::move(prose);
    code_family = std::move(code);
    for (auto name : {"code-block", "inline-code", "front", "formula-source", "inline-formula-source"})
        g_object_set(named(name), "family", code_family.c_str(), nullptr);
    set_zoom(zoom);
}
void Editor::set_zoom(int percent) {
    zoom = std::clamp(percent, 60, 220);
    if (last_width >= 0)
        resized(last_width);
    std::string css = "textview.paper {font-family:" + css_family(prose_family) +
                      ",serif;font-size:" + std::to_string(17 * zoom / 100.) +
                      "px;} textview.folio-source {font-family:" + css_family(code_family) +
                      ",monospace;font-size:" + std::to_string(14 * zoom / 100.) + "px;}";
    gtk_css_provider_load_from_string(zoom_css, css.c_str());
    // GTK hit testing below a paragraph uses its unfiltered byte count. Keep
    // inter-paragraph spacing above the layout when Markdown is concealed.
    gtk_text_view_set_pixels_above_lines(GTK_TEXT_VIEW(view), 4 * zoom / 100);
    g_object_set(named("fence-margin"), "pixels-above-lines", 14 * zoom / 100, nullptr);
    auto layout = gtk_widget_create_pango_layout(view, "    ");
    auto font = pango_font_description_new();
    pango_font_description_set_family(font, code_family.c_str());
    pango_font_description_set_absolute_size(font, 17 * zoom / 100. * .86 * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    int spaces;
    pango_layout_get_size(layout, &spaces, nullptr);
    auto tabs = pango_tab_array_new_with_positions(1, false, PANGO_TAB_LEFT, spaces);
    gtk_text_view_set_tabs(GTK_TEXT_VIEW(view), tabs);
    pango_tab_array_free(tabs);
    pango_font_description_free(font);
    g_object_unref(layout);
    force = true;
    queue(false);
}
Editor::~Editor() {
    if (pending)
        g_source_remove(pending);
    for (auto a : anchors)
        g_object_unref(a);
    gtk_style_context_remove_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(zoom_css));
    g_object_unref(zoom_css);
    g_object_unref(history);
    g_object_unref(buffer);
}
GtkTextTag *Editor::named(const std::string &n) const {
    return gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(GTK_TEXT_BUFFER(buffer)), n.c_str());
}
GtkTextIter Editor::iter(int p) const {
    GtkTextIter it;
    auto pos = std::lower_bound(offsets.begin(), offsets.end(), p) - offsets.begin();
    if (!source)
        pos += std::lower_bound(anchor_bytes.begin(), anchor_bytes.end(), p) - anchor_bytes.begin();
    gtk_text_buffer_get_iter_at_offset(active_buffer(), &it, pos);
    return it;
}
int Editor::source_offset(GtkTextIter at) const {
    int offset = gtk_text_iter_get_offset(&at), count = 0;
    if (gtk_text_iter_get_buffer(&at) == history)
        return offset;
    for (auto anchor : anchors) {
        if (gtk_text_child_anchor_get_deleted(anchor))
            continue;
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_child_anchor(GTK_TEXT_BUFFER(buffer), &it, anchor);
        if (gtk_text_iter_get_offset(&it) < offset)
            ++count;
    }
    return offset - count;
}
int Editor::byte(GtkTextIter at) const {
    return offsets.at(source_offset(at));
}
std::string Editor::text() const {
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(history, &a, &b);
    char *raw = gtk_text_buffer_get_text(history, &a, &b, true);
    std::string s(raw);
    g_free(raw);
    return s;
}
void Editor::load(const std::string &str, const std::string &base) {
    close_cell();
    folder = base;
    pictures.clear();
    tokens.clear();
    auto b = GTK_TEXT_BUFFER(buffer);
    refreshing = true;
    clear_anchors();
    gtk_text_buffer_begin_irreversible_action(history);
    gtk_text_buffer_set_text(history, str.data(), str.size());
    gtk_text_buffer_end_irreversible_action(history);
    gtk_text_buffer_begin_irreversible_action(b);
    gtk_text_buffer_set_text(b, str.data(), str.size());
    gtk_text_buffer_end_irreversible_action(b);
    GtkTextIter it;
    gtk_text_buffer_get_start_iter(b, &it);
    gtk_text_buffer_place_cursor(b, &it);
    GtkTextIter home;
    gtk_text_buffer_get_start_iter(history, &home);
    gtk_text_buffer_place_cursor(history, &home);
    gtk_text_buffer_set_modified(history, false);
    projection_stale = source;
    force = true;
    gtk_text_buffer_set_modified(b, false);
    refreshing = false;
    queue(true);
}
void Editor::queue(bool edited) {
    if (refreshing)
        return;
    changed |= edited;
    if (!pending)
        pending = g_idle_add_full(
            G_PRIORITY_HIGH_IDLE,
            +[](gpointer p) -> gboolean {
                auto e = static_cast<Editor *>(p);
                e->pending = 0;
                e->refresh();
                return G_SOURCE_REMOVE;
            },
            this, nullptr);
}
void Editor::apply(GtkTextTag *tag, Range r) {
    if (!tag || r.a >= r.b)
        return;
    auto a = iter(r.a), b = iter(r.b);
    auto same = std::equal_range(anchor_bytes.begin(), anchor_bytes.end(), r.a);
    gtk_text_iter_forward_chars(&a, same.second - same.first);
    gtk_text_buffer_apply_tag(GTK_TEXT_BUFFER(buffer), tag, &a, &b);
}
GtkTextIter Editor::from_source_offset(int offset) const {
    GtkTextIter it;
    if (source)
        gtk_text_buffer_get_iter_at_offset(history, &it, offset);
    else
        it = iter(offsets.at(offset));
    return it;
}
// Patch only the source range that changed. Anchors outside it survive a source edit
// and keep their native widgets, cached images, and measured paragraph layouts.
void Editor::synchronize_projection() {
    auto projected = GTK_TEXT_BUFFER(buffer);
    GtkTextIter a, z;
    gtk_text_buffer_get_bounds(projected, &a, &z);
    char *raw = gtk_text_buffer_get_text(projected, &a, &z, true);
    std::string previous(raw);
    g_free(raw);
    auto common = std::mismatch(previous.begin(), previous.end(), contents.begin(), contents.end());
    size_t start = common.first - previous.begin();
    if (start == previous.size() && start == contents.size())
        return;
    auto continuation = [](char byte) { return (static_cast<unsigned char>(byte) & 0xc0) == 0x80; };
    while (start && start < previous.size() && continuation(previous[start]))
        --start;
    size_t old_end = previous.size(), new_end = contents.size();
    while (old_end > start && new_end > start && previous[old_end - 1] == contents[new_end - 1]) {
        --old_end;
        --new_end;
    }
    while (old_end < previous.size() && continuation(previous[old_end])) {
        ++old_end;
        ++new_end;
    }
    auto at = [&](size_t byte_pos) {
        int chars = g_utf8_pointer_to_offset(previous.data(), previous.data() + byte_pos);
        int objects = std::lower_bound(anchor_bytes.begin(), anchor_bytes.end(), int(byte_pos)) -
                      anchor_bytes.begin();
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_offset(projected, &it, chars + objects);
        return it;
    };
    a = at(start);
    z = at(old_end);
    gtk_text_buffer_delete(projected, &a, &z);
    gtk_text_buffer_insert(projected, &a, contents.data() + start, new_end - start);
    index_anchors();
    force = true;
}
void Editor::toggle() {
    close_cell();
    if (changed)
        refresh();
    auto old = active_buffer();
    auto old_view = GTK_TEXT_VIEW(active_view());
    GtkTextIter ins, sel, top;
    GdkRectangle visible;
    gtk_text_buffer_get_iter_at_mark(old, &ins, gtk_text_buffer_get_insert(old));
    gtk_text_buffer_get_iter_at_mark(old, &sel, gtk_text_buffer_get_selection_bound(old));
    gtk_text_view_get_visible_rect(old_view, &visible);
    int old_y;
    gtk_text_view_get_line_at_y(old_view, &top, visible.y, &old_y);
    int cursor = source_offset(ins), bound = source_offset(sel), first = source_offset(top);
    source = !source;
    if (source && !gtk_source_buffer_get_language(GTK_SOURCE_BUFFER(history)))
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(history), language("markdown"));
    if (!source && projection_stale) {
        refreshing = true;
        synchronize_projection();
        projection_stale = false;
        refreshing = false;
    }
    ins = from_source_offset(cursor);
    sel = from_source_offset(bound);
    gtk_text_buffer_select_range(active_buffer(), &ins, &sel);
    if (!source)
        refresh();
    gtk_widget_set_visible(languages, !source && active_code >= 0);
    gtk_stack_set_visible_child_name(GTK_STACK(stack), source ? "source" : "write");
    gtk_widget_grab_focus(active_view());
    auto dest = from_source_offset(first);
    auto target = GTK_TEXT_VIEW(active_view());
    int line_y, height;
    gtk_text_view_get_line_yrange(target, &dest, &line_y, &height);
    // Switching pages is instantaneous. An animated scroll here can outlive
    // its frame clock when the user switches again before the animation ends.
    int within_line = std::min(visible.y - old_y, std::max(0, height - 1));
    auto adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(target));
    gtk_adjustment_set_value(adjustment, line_y + gtk_text_view_get_top_margin(target) + within_line);
}
void Editor::jump(int pos) {
    if (changed)
        refresh();
    auto it = iter(pos);
    gtk_text_buffer_place_cursor(active_buffer(), &it);
    gtk_widget_grab_focus(active_view());
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(active_view()), &it, .1, false, 0, 0);
}
void Editor::replace(Range r, const std::string &content) {
    auto b = active_buffer();
    auto a = iter(r.a), z = iter(r.b);
    gtk_text_buffer_begin_user_action(b);
    gtk_text_buffer_delete(b, &a, &z);
    gtk_text_buffer_insert(b, &a, content.c_str(), content.size());
    gtk_text_buffer_place_cursor(b, &a);
    gtk_text_buffer_end_user_action(b);
}
void Editor::change_language() {
    if (source || refreshing || changed || active_code < 0)
        return;
    guint n = gtk_drop_down_get_selected(GTK_DROP_DOWN(languages));
    if (n >= language_ids.size())
        return;
    auto tb = GTK_TEXT_BUFFER(buffer);
    GtkTextIter at;
    gtk_text_buffer_get_iter_at_mark(tb, &at, gtk_text_buffer_get_insert(tb));
    const auto &code = doc.code[active_code];
    if (byte(at) < code.body.a)
        at = iter(code.body.a);
    auto mark = gtk_text_buffer_create_mark(tb, nullptr, &at, false);
    replace(code.language, language_ids[n]);
    gtk_text_buffer_get_iter_at_mark(tb, &at, mark);
    gtk_text_buffer_place_cursor(tb, &at);
    gtk_text_buffer_delete_mark(tb, mark);
    gtk_widget_grab_focus(view);
}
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
        if (o.kind == Kind::Picture)
            key += "/" + folder + "/" + workspace;
        if (editing && !below) {
            if (auto cached = pictures.find(key); cached != pictures.end())
                used.emplace(key, cached->second);
            continue;
        }
        auto existing = used.find(key);
        auto cached = pictures.find(key);
        auto drawable = o;
        if (o.kind == Kind::Picture && !workspace.empty() && !o.value.empty() && o.value[0] == '/') {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(o.value, ec))
                drawable.value =
                    (std::filesystem::path(workspace) / std::filesystem::path(o.value).relative_path())
                        .string();
        }
        auto vis = existing != used.end()     ? existing->second
                   : cached != pictures.end() ? cached->second
                                              : paint_object(drawable, folder, render_width, dark,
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
        previews.push_back(
            {o.range, o.kind, below ? o.range.b : o.preview_offset, available, vis, key, o.description});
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
    geometry_changed = false;
    gtk_text_buffer_set_modified(tb, modified);
    force = false;
    refreshing = false;
    gtk_widget_queue_draw(view);
    if (updated)
        updated(edited);
}
void Editor::draw_rules(GtkSnapshot *snapshot) {
    if (source || changed || refreshing || offsets.empty())
        return;
    auto tv = GTK_TEXT_VIEW(view);
    GdkRectangle clip;
    gtk_text_view_get_visible_rect(tv, &clip);
    int left = gtk_text_view_get_left_margin(tv);
    int width = std::max(0, gtk_widget_get_width(view) - left - gtk_text_view_get_right_margin(tv));
    GdkRGBA color{.49, .49, .49, .28};
    graphene_rect_t rect;
    // Render one panel per block. An empty paragraph has no glyphs on which
    // GTK can paint a paragraph-background tag.
    GdkRGBA panel;
    gdk_rgba_parse(&panel, dark ? "#2a3332" : "#f0f3f0");
    for (const auto &code : doc.code) {
        Range painted = code.fenced && !code.range.contains(byte_cursor) ? code.body : code.range;
        auto a = iter(painted.a), b = iter(painted.b);
        int top, h, bottom;
        gtk_text_view_get_line_yrange(tv, &a, &top, &h);
        gtk_text_view_get_line_yrange(tv, &b, &bottom, &h);
        if (bottom + h < clip.y || top > clip.y + clip.height)
            continue;
        int inset = code.fenced ? 10 * zoom / 100 : 0;
        graphene_rect_init(&rect, left - 8, top - 3 + inset, width + 16,
                           std::max(1, bottom + h - top + 6 - inset));
        GskRoundedRect rounded;
        gsk_rounded_rect_init_from_rect(&rounded, &rect, 7);
        gtk_snapshot_push_rounded_clip(snapshot, &rounded);
        gtk_snapshot_append_color(snapshot, &panel, &rect);
        gtk_snapshot_pop(snapshot);
    }
    for (auto &span : doc.spans) {
        bool quote = span.style == "quote";
        if (!quote && span.style != "h1" && span.style != "h2")
            continue;
        auto first = iter(span.range.a), last = iter(span.range.b);
        int top, bottom, height;
        gtk_text_view_get_line_yrange(tv, &first, &top, &height);
        gtk_text_view_get_line_yrange(tv, &last, &bottom, &height);
        if (bottom + height < clip.y || top > clip.y + clip.height)
            continue;
        if (quote)
            graphene_rect_init(&rect, left, top, 3, bottom + height - top);
        else
            graphene_rect_init(&rect, left, bottom + height - 2, width, 1);
        gtk_snapshot_append_color(snapshot, &color, &rect);
    }
}
struct AnchorInfo {
    std::string key;
    Range range;
    GtkWidget *area;
};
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
            g_object_unref(a);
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
        g_object_unref(anchor);
    }
    anchors.clear();
    anchor_bytes.clear();
}
void Editor::mount(const Preview &preview) {
    auto tb = GTK_TEXT_BUFFER(buffer);
    auto it = iter(preview.offset);
    auto anchor = gtk_text_buffer_create_child_anchor(tb, &it);
    anchors.push_back(GTK_TEXT_CHILD_ANCHOR(g_object_ref(anchor)));
    auto area = preview.image.texture ? gtk_picture_new() : gtk_drawing_area_new();
    if (preview.image.texture)
        gtk_picture_set_can_shrink(GTK_PICTURE(area), false);
    auto info = new AnchorInfo{preview.key, preview.range, area};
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
        g_signal_connect_swapped(focus, "leave", G_CALLBACK(+[](Editor *e) { e->close_cell(); }), this);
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
        if (o.kind == kind && o.range.a == range.a && o.edit_offset >= 0) {
            jump(o.edit_offset);
            return;
        }
    jump(range.a);
}
void Editor::undo(bool redo) {
    if (!(redo ? gtk_text_buffer_get_can_redo(history) : gtk_text_buffer_get_can_undo(history)))
        return;
    close_cell();
    if (!source && changed)
        refresh();
    if (redo)
        gtk_text_buffer_redo(history);
    else
        gtk_text_buffer_undo(history);
    if (source)
        return;
    projection_stale = true;
    changed = true;
    refresh();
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
void Editor::copy(bool cut) {
    GtkTextIter a, b;
    auto tb = GTK_TEXT_BUFFER(buffer);
    if (!gtk_text_buffer_get_selection_bounds(tb, &a, &b))
        return;
    auto raw = gtk_text_buffer_get_text(tb, &a, &b, true);
    gdk_clipboard_set_text(gtk_widget_get_clipboard(view), raw);
    g_free(raw);
    if (cut) {
        gtk_text_buffer_begin_user_action(tb);
        gtk_text_buffer_delete(tb, &a, &b);
        gtk_text_buffer_end_user_action(tb);
    }
}
void Editor::format(const std::string &before, const std::string &after, bool prefix) {
    if (changed)
        refresh();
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
    Range range{byte(a), byte(z)};
    auto content = contents.substr(range.a, range.b - range.a);
    std::string opening = before, closing = after;
    if (!content.empty() && !after.empty() && range.a >= int(before.size()) &&
        contents.compare(range.a - before.size(), before.size(), before) == 0 &&
        contents.compare(range.b, after.size(), after) == 0) {
        range.a -= before.size();
        range.b += after.size();
        opening.clear();
        closing.clear();
    }
    replace(range, opening + content + closing);
    refresh();
    a = iter(range.a + opening.size());
    z = iter(range.a + opening.size() + content.size());
    gtk_text_buffer_select_range(tb, &z, &a);
    gtk_widget_grab_focus(active_view());
}
bool Editor::indent_code() {
    if (changed)
        refresh();
    auto tb = active_buffer();
    if (gtk_text_buffer_get_has_selection(tb))
        return false;
    GtkTextIter at;
    gtk_text_buffer_get_iter_at_mark(tb, &at, gtk_text_buffer_get_insert(tb));
    int pos = byte(at);
    for (const auto &code : doc.code) {
        if (!code.body.contains(pos))
            continue;
        auto line = at;
        gtk_text_iter_set_line_offset(&line, 0);
        int column = 0;
        while (gtk_text_iter_compare(&line, &at) < 0) {
            column += gtk_text_iter_get_char(&line) == '\t' ? 4 - column % 4 : 1;
            gtk_text_iter_forward_char(&line);
        }
        replace({pos, pos}, std::string(4 - column % 4, ' '));
        return true;
    }
    return false;
}
bool Editor::enter() {
    if (source)
        return false;
    if (changed)
        refresh();
    auto b = GTK_TEXT_BUFFER(buffer);
    if (gtk_text_buffer_get_has_selection(b))
        return false;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(b, &it, gtk_text_buffer_get_insert(b));
    auto begin = it;
    gtk_text_iter_set_line_offset(&begin, 0);
    int p = byte(it), a = byte(begin);
    std::string line = contents.substr(a, p - a);
    static const std::regex fence(R"(^([ 	]*)(`{3,}|~{3,})([^ 	`~]*)[ 	]*$)");
    static const std::regex list(R"(^([ 	]*)([-+*]|[0-9]{1,9}[.)]|>)([ 	]+)(\[[ xX]\][ 	]+)?(.*)$)");
    std::smatch m;
    for (const auto &code : doc.code) {
        if (a <= code.range.a || !code.body.contains(p))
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
    if ((yaml || line == "$$" || std::regex_match(line, m, fence)) && gtk_text_iter_ends_line(&it)) {
        // An already paired opener should accept a normal line break.
        for (const auto &code : doc.code)
            if (code.range.a >= a && code.range.a <= p && code.body.b < code.range.b && code.range.b > p)
                return false;
        for (const auto &o : doc.objects)
            if (o.kind == Kind::DisplayMath && o.range.a == a && o.range.b > p)
                return false;
        bool opener =
            yaml ||
            (line == "$$"
                 ? std::none_of(doc.objects.begin(), doc.objects.end(),
                                [&](auto &o) { return o.kind == Kind::DisplayMath && o.range.b == p; })
                 : std::any_of(doc.code.begin(), doc.code.end(), [&](auto &c) {
                       return c.fenced && c.range.a >= a && c.range.a <= p && c.body.a >= p;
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
        if (c.range.contains(p))
            return false;
    for (auto &o : doc.objects) {
        if (o.kind != Kind::DisplayMath || !o.range.contains(p))
            continue;
        if (o.quoted && p < o.range.b && o.display_lines.b > o.display_lines.a) {
            auto prefix = contents.substr(o.display_lines.a, o.range.a - o.display_lines.a);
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
    if (!std::regex_match(line, m, list)) {
        if (!prefix.empty()) {
            replace({p, p}, "\n" + prefix);
            return true;
        }
        if (line.empty())
            return false;
        replace({p, p}, "\n\n");
        return true;
    }
    if (m[5].str().empty() && gtk_text_iter_ends_line(&it)) {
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
