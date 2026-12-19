#include "editor.hpp"
#include <algorithm>
#include <cmath>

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
    if (e && width > 0) {
        if (gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(w)) == GTK_WRAP_NONE)
            gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(w), GTK_WRAP_WORD_CHAR);
        e->resized(width);
    }
    GTK_WIDGET_CLASS(manuscript_view_parent_class)->size_allocate(w, width, height, baseline);
}
void Editor::resized(int width) {
    if (width != last_width)
        queue_copy_buttons();
    last_width = width;
    int target = 790 * zoom / 100;
    int margin = std::max(std::min(width / 10, 32), (width - target) / 2);
    auto tv = GTK_TEXT_VIEW(view);
    int right_margin = std::max(margin, copy_gutter);
    gtk_text_view_set_left_margin(tv, margin);
    gtk_text_view_set_right_margin(tv, right_margin);
    int available = std::max(1, std::min(target, width - margin - right_margin) - 10);
    if (available != column) {
        column = available;
        request_refresh(Presentation::Layout);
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
GtkSourceLanguage *Editor::language(std::string id) {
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
                         editor->request_refresh(Presentation::Layout);
                     }),
                     this);
    pane = gtk_overlay_new();
    // GTK installs the zoom provider on the display shared by all document windows.
    static unsigned next_editor = 0;
    gtk_widget_set_name(pane, ("scrollcase-editor-" + std::to_string(++next_editor)).c_str());
    auto scroller = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_EXTERNAL,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroller), view);
    stack = gtk_stack_new();
    write_overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(write_overlay), scroller);
    gtk_stack_add_named(GTK_STACK(stack), write_overlay, "write");
    gtk_overlay_set_child(GTK_OVERLAY(pane), stack);
    gtk_widget_set_vexpand(pane, true);
    auto scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroller));
    g_signal_connect_swapped(scroll, "value-changed", G_CALLBACK(+[](Editor *e) {
                                 e->close_cell();
                                 e->queue_copy_buttons();
                             }), this);
    g_signal_connect_swapped(scroll, "changed", G_CALLBACK(+[](Editor *e) { e->queue_copy_buttons(); }), this);
    g_signal_connect_swapped(view, "map", G_CALLBACK(+[](Editor *e) { e->queue_copy_buttons(); }), this);
    gtk_widget_set_hexpand(view, true);
    gtk_widget_set_vexpand(view, true);
    gtk_widget_add_css_class(view, "write-view");
    auto v = GTK_TEXT_VIEW(view);
    // The first positive allocation enables wrapping at the actual viewport width.
    gtk_text_view_set_top_margin(v, 32);
    gtk_text_view_set_bottom_margin(v, 100);

    gtk_text_buffer_set_enable_undo(GTK_TEXT_BUFFER(buffer), false);
    // GTK child anchors participate in buffer mutations. Keep a text-only
    // undo buffer so switching previews never becomes a user undo step.
    history = GTK_TEXT_BUFFER(gtk_source_buffer_new(nullptr));
    source_view = gtk_source_view_new();
    gtk_widget_add_css_class(source_view, "source-view");
    g_signal_connect(source_view, "map", G_CALLBACK(+[](GtkWidget *widget, gpointer) {
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(widget), GTK_WRAP_WORD_CHAR);
    }), nullptr);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(source_view), true);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(source_view), 20);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(source_view), 32);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(source_view), 32);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(source_view), 80);
    gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(source_view), 4);
    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(source_view), true);
    gtk_source_view_set_smart_backspace(GTK_SOURCE_VIEW(source_view), true);
    gtk_source_view_set_smart_home_end(GTK_SOURCE_VIEW(source_view), GTK_SOURCE_SMART_HOME_END_BEFORE);
    gtk_source_view_set_insert_spaces_instead_of_tabs(GTK_SOURCE_VIEW(source_view), true);
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(source_view), true);
    auto source_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(source_scroll), GTK_POLICY_EXTERNAL,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(source_scroll), source_view);
    gtk_stack_add_named(GTK_STACK(stack), source_scroll, "source");
    // All edits, including Write's mirrored text and undo/redo, pass through history.
    g_signal_connect_swapped(history, "changed", G_CALLBACK(+[](Editor *e) {
        if (e->origin == Origin::Projection)
            return;
        ++e->revisions.document;
        e->request_refresh();
    }), this);
    // GTK can invoke undo itself. A subsequent keystroke must see the restored
    // caret and anchors even if the main loop hasn't run the pending refresh.
    for (auto signal : {"undo", "redo"})
        g_signal_connect_after(history, signal, G_CALLBACK(+[](GtkTextBuffer *, gpointer data) {
            auto editor = static_cast<Editor *>(data);
            if (!editor->source)
                editor->ensure_current();
        }), this);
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
    for (size_t level = 1; level < heading_scales.size(); ++level)
        gtk_text_buffer_create_tag(b, ("h" + std::to_string(level)).c_str(), "scale", heading_scales[level],
                                   "weight", PANGO_WEIGHT_BOLD, "pixels-above-lines", 10, nullptr);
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
    g_signal_connect_swapped(b, "changed", G_CALLBACK(+[](Editor *e) {
        if (e->origin == Origin::Projection)
            return;
        // insert-text/delete-range have already mirrored the change into history.
        e->revisions.projected = e->revisions.document;
        if (!e->revisions.needs_parse()) {
            // Deleting a live preview alone changes the anchor index, not the text.
            e->index_anchors();
            e->request_refresh(Presentation::Restyle);
        }
    }), this);
    g_signal_connect_swapped(b, "notify::cursor-position", G_CALLBACK(+[](Editor *e) {
        if (e->origin != Origin::Projection)
            e->request_refresh();
    }), this);
    for (auto target : {b, history}) {
        g_signal_connect(target, "notify::cursor-position",
                         G_CALLBACK(+[](GtkTextBuffer *tb, GParamSpec *, gpointer data) {
                             auto e = static_cast<Editor *>(data);
                             if (tb == e->active_buffer())
                                 e->empty_fence_prefix.reset();
                         }),
                         this);
        g_signal_connect(target, "insert-text",
                         G_CALLBACK(+[](GtkTextBuffer *tb, GtkTextIter *at, char *, int, gpointer data) {
                             auto e = static_cast<Editor *>(data);
                             if (!e->empty_fence_prefix || e->origin == Origin::Projection ||
                                 tb != e->active_buffer())
                                 return;
                             auto line = *e->empty_fence_prefix + "\n";
                             e->empty_fence_prefix.reset();
                             GtkTextIter cursor;
                             gtk_text_buffer_get_iter_at_mark(tb, &cursor, gtk_text_buffer_get_insert(tb));
                             if (!gtk_text_iter_equal(&cursor, at))
                                 return;
                             // Prepare the line inside the same GTK user action, then let the
                             // original insertion continue just before its newline.
                             gtk_text_buffer_insert(tb, at, line.data(), line.size());
                             gtk_text_iter_backward_char(at);
                             gtk_text_buffer_place_cursor(tb, at);
                         }),
                         this);
    }
    g_signal_connect(b, "insert-text",
                     G_CALLBACK(+[](GtkTextBuffer *, GtkTextIter *at, char *text, int n, gpointer data) {
                         auto e = static_cast<Editor *>(data);
                         if (e->origin == Origin::Projection)
                             return;
                         auto i = e->history_iter(e->source_offset(*at));
                         gtk_text_buffer_insert(e->history, &i, text, n);
                         gtk_text_buffer_place_cursor(e->history, &i);
                     }),
                     this);
    g_signal_connect(b, "delete-range",
                     G_CALLBACK(+[](GtkTextBuffer *, GtkTextIter *from, GtkTextIter *to, gpointer data) {
                         auto e = static_cast<Editor *>(data);
                         if (e->origin == Origin::Projection)
                             return;
                         if (e->origin == Origin::Input)
                             e->include_previews(*from, *to);
                         auto first = e->history_iter(e->source_offset(*from));
                         auto last = e->history_iter(e->source_offset(*to));
                         if (gtk_text_iter_compare(&first, &last) < 0) {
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
                         a = e->history_iter(e->source_offset(a));
                         z = e->history_iter(e->source_offset(z));
                         gtk_text_buffer_select_range(e->history, &a, &z);
                         gtk_text_buffer_begin_user_action(e->history);
                     }),
                     this);
    g_signal_connect_swapped(b, "end-user-action", G_CALLBACK(gtk_text_buffer_end_user_action), history);
    for (auto sig : {"copy-clipboard", "cut-clipboard"}) {
        for (auto widget : {view, source_view})
            g_signal_connect(widget, sig, G_CALLBACK(+[](GtkTextView *v, gpointer data) {
                             auto name = g_signal_name(g_signal_get_invocation_hint(v)->signal_id);
                             g_signal_stop_emission_by_name(v, name);
                             static_cast<Editor *>(data)->copy(g_str_equal(name, "cut-clipboard"));
                         }),
                         this);
    }
    for (auto widget : {view, source_view}) {
        g_signal_connect(widget, "paste-clipboard", G_CALLBACK(+[](GtkTextView *v, gpointer data) {
            g_signal_stop_emission_by_name(v, "paste-clipboard");
            static_cast<Editor *>(data)->paste();
        }), this);
        g_signal_connect(widget, "select-all", G_CALLBACK(+[](GtkTextView *v, gboolean select, gpointer data) {
            if (select && static_cast<Editor *>(data)->select_block_contents())
                g_signal_stop_emission_by_name(v, "select-all");
        }), this);
    }
    auto follow = gtk_gesture_click_new();
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(follow), GTK_PHASE_CAPTURE);
    g_signal_connect(
        follow, "pressed", G_CALLBACK(+[](GtkGestureClick *g, int, double x, double y, gpointer p) {
            auto e = static_cast<Editor *>(p);
            auto ctrl = GTK_EVENT_CONTROLLER(g);
            if (!(gtk_event_controller_get_current_event_state(ctrl) & GDK_CONTROL_MASK) || !e->open_link)
                return;
            e->ensure_current();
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
                if (l.range.contains_byte(at)) {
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
            if (key == GDK_KEY_BackSpace && !(mods & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SHIFT_MASK)) &&
                static_cast<Editor *>(p)->erase_code_indent())
                return true;
            if ((key == GDK_KEY_Tab || key == GDK_KEY_ISO_Left_Tab) &&
                !(mods & (GDK_CONTROL_MASK | GDK_ALT_MASK)))
                return static_cast<Editor *>(p)->indent_code(key == GDK_KEY_ISO_Left_Tab || (mods & GDK_SHIFT_MASK));
            return (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) &&
                   !(mods & (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK)) &&
                   static_cast<Editor *>(p)->enter();
        }),
        this);
    gtk_widget_add_controller(view, keys);
    auto shortcuts = gtk_shortcut_controller_new();
    gtk_event_controller_set_propagation_phase(shortcuts, GTK_PHASE_CAPTURE);
    math_shortcut = gtk_shortcut_new(nullptr, gtk_callback_action_new(
        +[](GtkWidget *, GVariant *, gpointer data) -> gboolean {
            auto e = static_cast<Editor *>(data);
            return gtk_widget_has_focus(e->active_view()) && e->expand_math_macro();
        }, this, nullptr));
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(shortcuts), math_shortcut);
    gtk_widget_add_controller(pane, shortcuts);
    set_math_macros(MathMacros::parse(MathMacros::defaults));
    zoom_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(gtk_widget_get_display(view), GTK_STYLE_PROVIDER(zoom_css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    set_fonts(prose_family, code_family);
    sync_theme();
    request_refresh();
}
void Editor::add_context_menu(GMenuModel *section) {
    for (auto widget : {view, source_view}) {
        auto tv = GTK_TEXT_VIEW(widget);
        g_autoptr(GMenu) menu = g_menu_new();
        if (auto existing = gtk_text_view_get_extra_menu(tv))
            g_menu_append_section(menu, nullptr, existing);
        g_menu_append_section(menu, nullptr, section);
        gtk_text_view_set_extra_menu(tv, G_MENU_MODEL(menu));
    }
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
    request_refresh(Presentation::Restyle);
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
    refresh_asset_previews();
}
void Editor::refresh_asset_previews() {
    pictures.clear();
    request_refresh(Presentation::Restyle);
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
    auto selector = "#" + std::string(gtk_widget_get_name(pane)) + " textview.";
    std::string css = selector + "write-view {font-family:" + css_family(prose_family) +
                      ",serif;font-size:" + std::to_string(prose_font_size * zoom / 100.) +
                      "px;}" + selector + "source-view {font-family:" + css_family(code_family) +
                      ",monospace;font-size:" + std::to_string(14 * zoom / 100.) + "px;}";
    gtk_css_provider_load_from_string(zoom_css, css.c_str());
    // GTK hit testing below a paragraph uses its unfiltered byte count. Keep
    // inter-paragraph spacing above the layout when Markdown is concealed.
    gtk_text_view_set_pixels_above_lines(GTK_TEXT_VIEW(view), 4 * zoom / 100);
    g_object_set(named("fence-margin"), "pixels-above-lines", 14 * zoom / 100, nullptr);
    g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(view, "    ");
    g_autoptr(PangoFontDescription) font = pango_font_description_new();
    pango_font_description_set_family(font, code_family.c_str());
    pango_font_description_set_absolute_size(font, prose_font_size * zoom / 100. * .86 * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    int spaces;
    pango_layout_get_size(layout, &spaces, nullptr);
    g_autoptr(PangoTabArray) tabs = pango_tab_array_new_with_positions(1, false, PANGO_TAB_LEFT, spaces);
    gtk_text_view_set_tabs(GTK_TEXT_VIEW(view), tabs);
    request_refresh(Presentation::Restyle);
}
Editor::~Editor() {
    g_clear_handle_id(&pending_cell_close, g_source_remove);
    g_clear_handle_id(&refresh_idle, g_source_remove);
    if (pending_buttons)
        g_source_remove(pending_buttons);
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
GtkTextIter Editor::history_iter(SourceOffset offset) const {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(history, &it, offset.value);
    return it;
}
GtkTextIter Editor::from_source_offset(SourceOffset offset, TextIndex::Side side) const {
    if (source)
        return history_iter(offset);
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(buffer), &it, positions.project(offset, side).value);
    return it;
}
GtkTextIter Editor::iter(int byte, TextIndex::Side side) const {
    return from_source_offset(positions.source({byte}), side);
}
SourceOffset Editor::source_offset(GtkTextIter at) const {
    if (gtk_text_iter_get_buffer(&at) == history)
        return {gtk_text_iter_get_offset(&at)};
    // Edits move anchors before the idle refresh updates the index. Mirror
    // the keystroke using their current GTK positions.
    ProjectionOffset offset{gtk_text_iter_get_offset(&at)};
    int count = 0;
    for (auto anchor : anchors) {
        if (gtk_text_child_anchor_get_deleted(anchor))
            continue;
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_child_anchor(GTK_TEXT_BUFFER(buffer), &it, anchor);
        if (gtk_text_iter_get_offset(&it) < offset.value)
            ++count;
    }
    return offset.without_anchors(count);
}
int Editor::byte(GtkTextIter at) const {
    return positions.byte(source_offset(at)).value;
}
std::string Editor::text() const {
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(history, &a, &b);
    g_autofree char *raw = gtk_text_buffer_get_text(history, &a, &b, true);
    return raw;
}
void Editor::load(const std::string &str, const std::string &base) {
    empty_fence_prefix.reset();
    document_session = std::make_shared<AsyncScope>();
    close_cell();
    folder = base;
    pictures.clear();
    tokens.clear();
    auto b = GTK_TEXT_BUFFER(buffer);
    ScopedOrigin loading(origin, Origin::Projection);
    trim_decorations(0);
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
    gtk_text_buffer_set_modified(b, false);
    ++revisions.document;
    revisions.projected = revisions.document;
    request_refresh(Presentation::Restyle);
}
void Editor::ensure_current() {
    if (revisions.needs_parse() || (!source && revisions.needs_projection()))
        refresh();
}
void Editor::request_refresh(Presentation work) {
    // Stronger requests include all work needed by weaker ones.
    pending_presentation = std::max(pending_presentation, work);
    if (!refresh_idle)
        refresh_idle = g_idle_add_full(
            G_PRIORITY_HIGH_IDLE,
            +[](gpointer p) -> gboolean {
                auto e = static_cast<Editor *>(p);
                e->refresh_idle = 0;
                e->refresh();
                return G_SOURCE_REMOVE;
            },
            this, nullptr);
}
void Editor::apply(GtkTextTag *tag, Range r) {
    if (!tag || r.empty())
        return;
    auto a = iter(r.start, TextIndex::Side::AfterAnchors), b = iter(r.end);
    gtk_text_buffer_apply_tag(GTK_TEXT_BUFFER(buffer), tag, &a, &b);
}
// Patch only the source range that changed. Anchors outside it survive a source edit
// and keep their native widgets, cached images, and measured paragraph layouts.
void Editor::synchronize_projection() {
    ScopedOrigin syncing(origin, Origin::Projection);
    // A pending Write edit can already have moved or deleted anchors. The
    // diff's endpoints refer to the live Write buffer, before this patch.
    index_anchors();
    auto projected = GTK_TEXT_BUFFER(buffer);
    GtkTextIter a, z;
    gtk_text_buffer_get_bounds(projected, &a, &z);
    g_autofree char *raw = gtk_text_buffer_get_text(projected, &a, &z, true);
    std::string_view previous(raw);
    auto common = std::mismatch(previous.begin(), previous.end(), contents.begin(), contents.end());
    size_t start = common.first - previous.begin();
    if (start == previous.size() && start == contents.size()) {
        revisions.projected = revisions.document;
        return;
    }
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
        // The source index now describes the new text. Count characters in
        // the previous text against the still-current Write anchors.
        int chars = g_utf8_pointer_to_offset(previous.data(), previous.data() + byte_pos);
        return from_source_offset({chars});
    };
    a = at(start);
    z = at(old_end);
    gtk_text_buffer_delete(projected, &a, &z);
    gtk_text_buffer_insert(projected, &a, contents.data() + start, new_end - start);
    index_anchors();
    revisions.projected = revisions.document;
    pending_presentation = Presentation::Restyle;
}
void Editor::toggle() {
    close_cell();
    ensure_current();
    auto old = active_buffer();
    auto old_view = GTK_TEXT_VIEW(active_view());
    GtkTextIter ins, sel, top;
    GdkRectangle visible;
    gtk_text_buffer_get_iter_at_mark(old, &ins, gtk_text_buffer_get_insert(old));
    gtk_text_buffer_get_iter_at_mark(old, &sel, gtk_text_buffer_get_selection_bound(old));
    gtk_text_view_get_visible_rect(old_view, &visible);
    GdkRectangle old_caret;
    gtk_text_view_get_iter_location(old_view, &ins, &old_caret);
    bool caret_visible = old_caret.y < visible.y + visible.height &&
                         old_caret.y + old_caret.height > visible.y;
    int old_y;
    gtk_text_view_get_line_at_y(old_view, &top, visible.y, &old_y);
    auto cursor = source_offset(ins), bound = source_offset(sel), first = source_offset(top);
    if (!source && gtk_text_iter_compare(&ins, &sel) != 0) {
        auto range = selection_range();
        bool backwards = gtk_text_iter_compare(&ins, &sel) < 0;
        cursor = positions.source({backwards ? range.start : range.end});
        bound = positions.source({backwards ? range.end : range.start});
    }
    source = !source;
    // Only the visible Source view should publish history's selection to PRIMARY.
    // Otherwise mirroring the selection for undo clears it in Write before GTK types.
    gtk_text_view_set_buffer(GTK_TEXT_VIEW(source_view), source ? history : nullptr);
    if (source && !gtk_source_buffer_get_language(GTK_SOURCE_BUFFER(history)))
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(history), language("markdown"));
    if (!source) {
        if (revisions.needs_projection())
            synchronize_projection();
        // Source selections can refer to text hidden by the last Write caret.
        // Reveal it before mapping the selection around the rebuilt anchors.
        ins = from_source_offset(cursor);
        gtk_text_buffer_place_cursor(active_buffer(), &ins);
        refresh();
    }
    ins = from_source_offset(cursor);
    sel = from_source_offset(bound);
    gtk_text_buffer_select_range(active_buffer(), &ins, &sel);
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
    // A selection near the viewport edge can move out of sight as the newly
    // mapped view wraps. Let GTK validate its layout before locating the mark.
    if (caret_visible && cursor.value != bound.value)
        gtk_text_view_scroll_mark_onscreen(target, gtk_text_buffer_get_insert(active_buffer()));
}
std::function<void()> Editor::remember_selection() {
    auto b = active_buffer();
    if (!gtk_text_buffer_get_has_selection(b))
        return {};
    ensure_current();
    GtkTextIter insert, bound;
    gtk_text_buffer_get_iter_at_mark(b, &insert, gtk_text_buffer_get_insert(b));
    gtk_text_buffer_get_iter_at_mark(b, &bound, gtk_text_buffer_get_selection_bound(b));
    // A filename entry can take the primary selection and fold a Write preview.
    // Source byte positions survive those changes to the projected buffer.
    return [this, session = std::weak_ptr(document_session), caret = byte(insert), anchor = byte(bound)] {
        if (session.expired())
            return;
        ensure_current();
        auto a = iter(caret), b = iter(anchor);
        gtk_text_buffer_select_range(active_buffer(), &a, &b);
    };
}
void Editor::jump(int pos) {
    ensure_current();
    auto it = iter(pos);
    gtk_text_buffer_place_cursor(active_buffer(), &it);
    gtk_widget_grab_focus(active_view());
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(active_view()), &it, .1, false, 0, 0);
}
void Editor::replace(Range r, const std::string &content, int cursor) {
    auto b = active_buffer();
    auto a = iter(r.start), z = iter(r.end);
    gtk_text_buffer_begin_user_action(b);
    {
        ScopedOrigin replacing(origin, Origin::Replacement);
        gtk_text_buffer_delete(b, &a, &z);
    }
    gtk_text_buffer_insert(b, &a, content.c_str(), content.size());
    if (cursor >= 0)
        gtk_text_iter_backward_chars(&a, g_utf8_strlen(content.data() + cursor, content.size() - cursor));
    gtk_text_buffer_place_cursor(b, &a);
    gtk_text_buffer_end_user_action(b);
}
void Editor::change_language() {
    if (source || origin == Origin::Projection || revisions.needs_parse() || active_code < 0)
        return;
    guint n = gtk_drop_down_get_selected(GTK_DROP_DOWN(languages));
    if (n >= language_ids.size())
        return;
    auto tb = GTK_TEXT_BUFFER(buffer);
    GtkTextIter at;
    gtk_text_buffer_get_iter_at_mark(tb, &at, gtk_text_buffer_get_insert(tb));
    const auto &code = doc.code[active_code];
    if (byte(at) < code.body.start)
        at = iter(code.body.start);
    auto mark = gtk_text_buffer_create_mark(tb, nullptr, &at, false);
    replace(code.language, language_ids[n]);
    gtk_text_buffer_get_iter_at_mark(tb, &at, mark);
    gtk_text_buffer_place_cursor(tb, &at);
    gtk_text_buffer_delete_mark(tb, mark);
    gtk_widget_grab_focus(view);
}
