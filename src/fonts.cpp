#include "fonts.hpp"

FontPreferences::FontPreferences(Editor &editor)
    : editor(editor), file(std::filesystem::path(g_get_user_config_dir()) / "scrollcase-editor" / "preferences.ini"),
      settings(g_key_file_new()) {
    GError *error = nullptr;
    if (!g_key_file_load_from_file(settings, file.c_str(), G_KEY_FILE_KEEP_COMMENTS, &error)) {
        bool missing = g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
        g_clear_error(&error);
        auto legacy = file.parent_path().parent_path() / "folio" / "preferences.ini";
        if (!missing || !g_key_file_load_from_file(settings, legacy.c_str(), G_KEY_FILE_KEEP_COMMENTS, nullptr))
            return;
    }
    auto read = [&](const char *key, const std::string &fallback) {
        char *value = g_key_file_get_string(settings, "Fonts", key, nullptr);
        std::string result = value && *value ? value : fallback;
        g_free(value);
        return result;
    };
    editor.set_fonts(read("Prose", editor.prose_font()), read("Monospace", editor.code_font()));
}

FontPreferences::~FontPreferences() {
    if (window) {
        g_object_remove_weak_pointer(G_OBJECT(window), reinterpret_cast<gpointer *>(&window));
        gtk_window_destroy(window);
    }
    g_key_file_unref(settings);
}

void FontPreferences::save() {
    g_key_file_set_string(settings, "Fonts", "Prose", editor.prose_font().c_str());
    g_key_file_set_string(settings, "Fonts", "Monospace", editor.code_font().c_str());
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    GError *error = nullptr;
    if (!ec && g_key_file_save_to_file(settings, file.c_str(), &error))
        return;
    auto alert = gtk_alert_dialog_new("Could not save font preferences");
    gtk_alert_dialog_set_detail(alert, error ? error->message : ec.message().c_str());
    gtk_alert_dialog_show(alert, window);
    g_object_unref(alert);
    g_clear_error(&error);
}

void FontPreferences::set_code_font_filter(bool show_all) {
    if (show_all) {
        gtk_font_dialog_set_filter(code_dialog, nullptr);
        return;
    }
    auto filter = gtk_custom_filter_new(
        +[](gpointer item, gpointer) -> gboolean {
            auto family = PANGO_IS_FONT_FACE(item) ? pango_font_face_get_family(PANGO_FONT_FACE(item))
                          : PANGO_IS_FONT_FAMILY(item) ? PANGO_FONT_FAMILY(item)
                                                       : nullptr;
            return family && pango_font_family_is_monospace(family);
        },
        nullptr, nullptr);
    gtk_font_dialog_set_filter(code_dialog, GTK_FILTER(filter));
    g_object_unref(filter);
}

GtkWidget *FontPreferences::picker(bool monospace) {
    auto dialog = gtk_font_dialog_new();
    const char *title = monospace ? "Code and source font" : "Writing font";
    gtk_font_dialog_set_title(dialog, title);
    if (monospace)
        code_dialog = dialog;
    auto widget = gtk_font_dialog_button_new(dialog);
    auto button = GTK_FONT_DIALOG_BUTTON(widget);
    gtk_font_dialog_button_set_level(button, GTK_FONT_LEVEL_FAMILY);
    auto desc = pango_font_description_new();
    pango_font_description_set_family(desc, (monospace ? editor.code_font() : editor.prose_font()).c_str());
    gtk_font_dialog_button_set_font_desc(button, desc);
    pango_font_description_free(desc);
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
    g_object_set_data(G_OBJECT(widget), "monospace", GINT_TO_POINTER(monospace));
    g_signal_connect(button, "notify::font-desc",
                     G_CALLBACK(+[](GtkFontDialogButton *button, GParamSpec *, gpointer data) {
                         auto &self = *static_cast<FontPreferences *>(data);
                         auto desc = gtk_font_dialog_button_get_font_desc(button);
                         auto family = desc ? pango_font_description_get_family(desc) : nullptr;
                         if (!family || !*family)
                             return;
                         if (g_object_get_data(G_OBJECT(button), "monospace"))
                             self.editor.set_fonts(self.editor.prose_font(), family);
                         else
                             self.editor.set_fonts(family, self.editor.code_font());
                         self.save();
                     }),
                     this);
    return widget;
}

void FontPreferences::show(GtkWindow *parent) {
    if (!window) {
        window = GTK_WINDOW(gtk_window_new());
        g_object_add_weak_pointer(G_OBJECT(window), reinterpret_cast<gpointer *>(&window));
        gtk_window_set_transient_for(window, parent);
        gtk_window_set_destroy_with_parent(window, true);
        gtk_window_set_modal(window, true);
        gtk_window_set_resizable(window, false);
        gtk_window_set_title(window, "Editor Fonts");
        gtk_window_set_titlebar(window, gtk_header_bar_new());
        auto grid = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(grid), 32);
        gtk_grid_set_row_spacing(GTK_GRID(grid), 16);
        gtk_widget_set_margin_start(grid, 24);
        gtk_widget_set_margin_end(grid, 24);
        gtk_widget_set_margin_top(grid, 20);
        gtk_widget_set_margin_bottom(grid, 24);
        for (int row = 0; row < 2; ++row) {
            auto label = gtk_label_new(row ? "Code and source font" : "Writing font");
            gtk_label_set_xalign(GTK_LABEL(label), 0);
            auto button = picker(row == 1);
            gtk_widget_set_size_request(button, 210, -1);
            gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), button, 1, row, 1, 1);
        }
        auto show_all = GTK_CHECK_BUTTON(gtk_check_button_new_with_label("Show all fonts"));
        bool active = g_key_file_get_boolean(settings, "Fonts", "ShowAllCodeFonts", nullptr);
        gtk_check_button_set_active(show_all, active);
        set_code_font_filter(active);
        g_signal_connect(show_all, "toggled", G_CALLBACK(+[](GtkCheckButton *check, gpointer data) {
                             auto &self = *static_cast<FontPreferences *>(data);
                             bool active = gtk_check_button_get_active(check);
                             self.set_code_font_filter(active);
                             g_key_file_set_boolean(self.settings, "Fonts", "ShowAllCodeFonts", active);
                             self.save();
                         }), this);
        gtk_grid_attach(GTK_GRID(grid), GTK_WIDGET(show_all), 2, 1, 1, 1);
        gtk_window_set_child(window, grid);
    }
    gtk_window_present(window);
}
