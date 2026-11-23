#include "filename_dialog.hpp"
#include "ui_signal.hpp"
#include <algorithm>

namespace fs = std::filesystem;
bool dated_filename(const std::string &title) {
    if (title.size() <= 11 || title[4] != '-' || title[7] != '-' || title[10] != '-')
        return false;
    unsigned year = 0, month = 0, day = 0;
    for (size_t i = 0; i < 10; ++i) {
        if (i == 4 || i == 7)
            continue;
        if (!g_ascii_isdigit(title[i]))
            return false;
        auto &part = i < 4 ? year : i < 7 ? month : day;
        part = part * 10 + title[i] - '0';
    }
    return g_date_valid_dmy(day, static_cast<GDateMonth>(month), year);
}
bool markdown_file(const fs::path &p) {
    auto ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), g_ascii_tolower);
    return ext == ".md" || ext == ".markdown" || ext == ".mdown" || ext == ".mkd" || ext == ".txt";
}
void prompt_filename(GtkWindow *parent, const fs::path &dir, const fs::path &original,
                     std::function<void(const fs::path &)> chosen, std::function<void()> dismissed) {
    auto prompt = GTK_WINDOW(gtk_window_new());
    bool rename = !original.empty();
    auto initial = rename ? original.filename() : fs::path("Untitled.md");
    gtk_window_set_title(prompt, rename ? "Rename File" : "New File");
    gtk_window_set_transient_for(prompt, parent);
    gtk_window_set_destroy_with_parent(prompt, true);
    gtk_window_set_modal(prompt, true);
    gtk_window_set_resizable(prompt, false);
    auto bar = GTK_HEADER_BAR(gtk_header_bar_new());
    gtk_header_bar_set_show_title_buttons(bar, false);
    gtk_window_set_titlebar(prompt, GTK_WIDGET(bar));
    auto cancel = gtk_button_new_with_label("Cancel");
    auto submit = gtk_button_new_with_label(rename ? "Rename" : "Create");
    gtk_widget_add_css_class(submit, "suggested-action");
    gtk_header_bar_pack_start(bar, cancel);
    gtk_header_bar_pack_end(bar, submit);
    auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(box, "filename-form");
    gtk_window_set_child(prompt, box);
    auto location = gtk_label_new(dir.c_str());
    gtk_label_set_xalign(GTK_LABEL(location), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(location), 46);
    gtk_label_set_ellipsize(GTK_LABEL(location), PANGO_ELLIPSIZE_START);
    gtk_widget_set_tooltip_text(location, dir.c_str());
    gtk_box_append(GTK_BOX(box), location);
    auto entry = gtk_entry_new();
    gtk_accessible_update_property(GTK_ACCESSIBLE(entry), GTK_ACCESSIBLE_PROPERTY_LABEL, "File name", -1);
    gtk_editable_set_text(GTK_EDITABLE(entry), initial.c_str());
    gtk_entry_set_activates_default(GTK_ENTRY(entry), true);
    gtk_box_append(GTK_BOX(box), entry);
    auto message = gtk_label_new(nullptr);
    gtk_widget_add_css_class(message, "error");
    gtk_label_set_xalign(GTK_LABEL(message), 0);
    gtk_widget_set_visible(message, false);
    gtk_box_append(GTK_BOX(box), message);
    on_signal(entry, "changed", [message] { gtk_widget_set_visible(message, false); });
    on_signal(cancel, "clicked", [prompt] { gtk_window_destroy(prompt); });
    on_signal(submit, "clicked", [prompt, entry, message, dir, original, chosen = std::move(chosen)] {
        fs::path name(gtk_editable_get_text(GTK_EDITABLE(entry)));
        auto invalid = [&](const char *why) {
            gtk_label_set_text(GTK_LABEL(message), why);
            gtk_widget_set_visible(message, true);
            gtk_widget_grab_focus(entry);
        };
        if (name.empty() || name.has_parent_path() || name.native().front() == '.' ||
            name.native().find_first_not_of(" \t") == std::string::npos)
            return invalid("Enter a visible file name in this folder.");
        if (!name.has_extension())
            name += original.empty() ? fs::path(".md") : original.extension();
        if (!markdown_file(name))
            return invalid("Use .md, .markdown, .mdown, .mkd, or .txt.");
        auto target = dir / name;
        if (target == original) {
            gtk_window_destroy(prompt);
            return;
        }
        if (g_file_test(target.c_str(), G_FILE_TEST_EXISTS) ||
            g_file_test(target.c_str(), G_FILE_TEST_IS_SYMLINK))
            return invalid("A file or folder with that name already exists.");
        gtk_window_destroy(prompt);
        chosen(target);
    });
    auto esc = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(
        GTK_SHORTCUT_CONTROLLER(esc),
        gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, GdkModifierType(0)),
                         gtk_named_action_new("window.close")));
    gtk_widget_add_controller(GTK_WIDGET(prompt), esc);
    if (dismissed)
        on_signal(GTK_WIDGET(prompt), "unmap", std::move(dismissed));
    gtk_window_set_default_widget(prompt, submit);
    gtk_window_set_focus(prompt, entry);
    gtk_window_present(prompt);
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, g_utf8_strlen(initial.stem().c_str(), -1));
}
