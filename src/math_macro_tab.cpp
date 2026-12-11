#include "math_macro_tab.hpp"
#include <algorithm>

MathMacroTab::MathMacroTab(Editor &editor)
    : path(std::filesystem::path(g_get_user_config_dir()) / "scrollcase-editor" / "math-macros.json"),
      editor(editor) {
    page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    view = gtk_source_view_new();
    gtk_widget_add_css_class(view, "source-view");
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), true);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), 12);
    gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(view), true);
    gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(view), true);
    gtk_source_view_set_insert_spaces_instead_of_tabs(GTK_SOURCE_VIEW(view), true);
    gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(view), 2);
    buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    auto languages = gtk_source_language_manager_get_default();
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer),
                                   gtk_source_language_manager_get_language(languages, "json"));
    g_object_bind_property(editor.source_buffer(), "style-scheme", buffer, "style-scheme", G_BINDING_SYNC_CREATE);
    auto scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_widget_set_vexpand(scroll, true);
    gtk_box_append(GTK_BOX(page), scroll);
    message = gtk_label_new(nullptr);
    gtk_label_set_xalign(GTK_LABEL(message), 0);
    gtk_label_set_wrap(GTK_LABEL(message), true);
    gtk_widget_add_css_class(message, "editor-status-bar");
    gtk_box_append(GTK_BOX(page), message);
    load();
}

void MathMacroTab::feedback(const char *error) {
    if (error)
        gtk_widget_add_css_class(message, "error");
    else
        gtk_widget_remove_css_class(message, "error");
    gtk_label_set_text(GTK_LABEL(message), error ? error :
        R"(Use $1 for a capture, $0 for the cursor and \\ for a backslash. Ctrl+S applies your changes.)");
}

void MathMacroTab::invalid(const MacroConfigError &error, const std::string &json) {
    feedback(error.what());
    if (error.byte == std::string::npos)
        return;
    size_t pos = std::min(error.byte, json.size());
    while (pos && pos < json.size() && (static_cast<unsigned char>(json[pos]) & 0xc0) == 0x80)
        --pos;
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_offset(buffer, &start, g_utf8_pointer_to_offset(json.data(), json.data() + pos));
    end = start;
    gtk_text_iter_set_line_offset(&start, 0);
    if (!gtk_text_iter_ends_line(&end))
        gtk_text_iter_forward_to_line_end(&end);
    gtk_text_buffer_select_range(buffer, &start, &end);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(view), gtk_text_buffer_get_insert(buffer));
}

void MathMacroTab::load() {
    g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
    g_autofree char *bytes = nullptr;
    g_autofree char *revision = nullptr;
    g_autoptr(GError) error = nullptr;
    gsize size = 0;
    bool found = g_file_load_contents(file, nullptr, &bytes, &size, &revision, &error);
    bool missing = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    bool readable = missing || (found && g_utf8_validate(bytes, size, nullptr));
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), readable);
    // A real revision can never match this value if another writer creates the file first.
    etag = revision ? revision : "missing";
    saved = missing ? MathMacros::defaults : readable ? std::string(bytes, size) : "";
    gtk_text_buffer_begin_irreversible_action(buffer);
    gtk_text_buffer_set_text(buffer, saved.data(), saved.size());
    gtk_text_buffer_end_irreversible_action(buffer);
    GtkTextIter start;
    gtk_text_buffer_get_start_iter(buffer, &start);
    gtk_text_buffer_place_cursor(buffer, &start);
    gtk_text_buffer_set_modified(buffer, false);
    if (!readable) {
        feedback(error ? error->message : "The macro file contains invalid UTF-8.");
        return;
    }
    try {
        editor.set_math_macros(MathMacros::parse(saved));
        feedback();
    } catch (const MacroConfigError &e) {
        invalid(e, saved);
    }
}

std::string MathMacroTab::text() const {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    g_autofree char *value = gtk_text_buffer_get_text(buffer, &start, &end, true);
    return value;
}

bool MathMacroTab::dirty() const {
    return gtk_text_buffer_get_modified(buffer) && text() != saved;
}

bool MathMacroTab::save() {
    if (!gtk_text_view_get_editable(GTK_TEXT_VIEW(view)))
        return false;
    auto json = text();
    try {
        auto macros = MathMacros::parse(json);
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            feedback(ec.message().c_str());
            return false;
        }
        g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
        g_autofree char *revision = nullptr;
        g_autoptr(GError) error = nullptr;
        if (!g_file_replace_contents(file, json.data(), json.size(), etag.c_str(), false,
                                     G_FILE_CREATE_PRIVATE, &revision, nullptr, &error)) {
            feedback(error->message);
            return false;
        }
        etag = revision ? revision : "";
        saved = std::move(json);
        gtk_text_buffer_set_modified(buffer, false);
        editor.set_math_macros(std::move(macros));
        feedback();
        return true;
    } catch (const MacroConfigError &e) {
        invalid(e, json);
        return false;
    }
}
