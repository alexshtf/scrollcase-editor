#include "../src/window.hpp"
#include <gtksourceview/gtksource.h>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>

namespace fs = std::filesystem;

static void settle() {
    while (g_main_context_iteration(nullptr, false)) {
    }
}

static GtkWidget *descendant(GtkWidget *widget, const std::function<bool(GtkWidget *)> &matches) {
    if (matches(widget))
        return widget;
    for (auto child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        if (auto found = descendant(child, matches))
            return found;
    return nullptr;
}

static GtkWindow *rename_dialog(GtkWindow *main, const fs::path &file) {
    auto row = descendant(GTK_WIDGET(main), [&](GtkWidget *w) {
        return GTK_IS_BUTTON(w) && g_strcmp0(gtk_widget_get_tooltip_text(w), file.filename().c_str()) == 0;
    });
    assert(row);
    assert(gtk_widget_activate_action_variant(row, "files.rename", g_variant_new_bytestring(file.c_str())));
    settle();
    auto windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
        auto dialog = GTK_WINDOW(g_list_model_get_item(windows, i));
        if (g_strcmp0(gtk_window_get_title(dialog), "Rename File") == 0)
            return dialog; // The test owns this reference until after submission.
        g_object_unref(dialog);
    }
    assert(false && "Rename dialog did not open");
    return nullptr;
}

static void press(GtkWindow *dialog, const char *label) {
    auto button = descendant(GTK_WIDGET(dialog), [label](GtkWidget *w) {
        return GTK_IS_BUTTON(w) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(w)), label) == 0;
    });
    assert(button);
    g_signal_emit_by_name(button, "clicked");
    settle();
}

static GtkEditable *entry(GtkWindow *dialog) {
    return GTK_EDITABLE(descendant(GTK_WIDGET(dialog), [](GtkWidget *w) { return GTK_IS_ENTRY(w); }));
}

static void rename_to(GtkWindow *main, const fs::path &file, const char *name) {
    auto dialog = rename_dialog(main, file);
    gtk_editable_set_text(entry(dialog), name);
    press(dialog, "Rename");
    g_object_unref(dialog);
}

static std::string read(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    assert(in);
    return {std::istreambuf_iterator<char>(in), {}};
}

static std::string buffer_text(GtkTextBuffer *buffer) {
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(buffer, &a, &b);
    auto chars = gtk_text_buffer_get_text(buffer, &a, &b, true);
    std::string value(chars);
    g_free(chars);
    return value;
}

int main() {
    gtk_init();
    auto dir = g_dir_make_tmp("scrollcase-editor-rename-XXXXXX", nullptr);
    assert(dir);
    fs::path root(dir);
    g_free(dir);
    auto original = root / "Café.markdown", other = root / "Other.md";
    const std::string disk = "\xef\xbb\xbforiginal\r\n";
    std::ofstream(original) << disk;
    std::ofstream(other) << "other\n";
    auto app =
        gtk_application_new("io.github.alexshtf.Scrollcase.FilesRegression",
                            GApplicationFlags(G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN));
    connect_editor_window(app);
    assert(g_application_register(G_APPLICATION(app), nullptr, nullptr));
    GFile *files[] = {g_file_new_for_path(root.c_str()), g_file_new_for_path(original.c_str())};
    g_application_open(G_APPLICATION(app), files, 2, "");
    for (auto file : files)
        g_object_unref(file);
    settle();
    auto main = gtk_application_get_active_window(app);
    assert(main);
    auto command = [&](const char *name) {
        assert(gtk_widget_activate_action(GTK_WIDGET(main), name, nullptr));
        settle();
    };
    command("win.source");
    auto view = descendant(GTK_WIDGET(main), [](GtkWidget *w) { return GTK_SOURCE_IS_VIEW(w); });
    auto buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    command("win.select-all");
    assert(gtk_text_buffer_get_has_selection(buffer));
    command("win.find");
    auto field = descendant(GTK_WIDGET(main), [](GtkWidget *widget) { return GTK_IS_SEARCH_ENTRY(widget); });
    assert(field && !g_action_group_get_action_enabled(G_ACTION_GROUP(main), "delete-lines"));
    auto bar = gtk_widget_get_ancestor(field, GTK_TYPE_SEARCH_BAR);
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(bar), false);
    gtk_widget_grab_focus(view);
    command("win.select-all");
    command("win.copy");
    command("win.cut");
    assert(buffer_text(buffer).empty());
    command("win.paste");
    for (int i = 0; i < 100 && buffer_text(buffer).empty(); ++i) {
        settle();
        g_usleep(1000);
    }
    assert(buffer_text(buffer) == "original\n");
    GtkTextIter home;
    gtk_text_buffer_get_start_iter(buffer, &home);
    gtk_text_buffer_place_cursor(buffer, &home);
    gtk_text_buffer_begin_user_action(buffer);
    gtk_text_buffer_insert_at_cursor(buffer, "draft ", -1);
    gtk_text_buffer_end_user_action(buffer);
    settle();
    assert(buffer_text(buffer) == "draft original\n");
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(buffer, &a, 2);
    gtk_text_buffer_get_iter_at_offset(buffer, &b, 5);
    gtk_text_buffer_select_range(buffer, &b, &a);

    auto dialog = rename_dialog(main, original);
    int start, end;
    assert(gtk_editable_get_selection_bounds(entry(dialog), &start, &end) && start == 0 && end == 4);
    gtk_editable_set_text(entry(dialog), "Other.md");
    press(dialog, "Rename");
    assert(gtk_widget_get_visible(GTK_WIDGET(dialog)));
    assert(read(other) == "other\n" && read(original) == disk);
    press(dialog, "Cancel");
    g_object_unref(dialog);

    rename_to(main, original, "Café.markdown");
    rename_to(main, other, "Spare");
    assert(!fs::exists(other) && read(root / "Spare.md") == "other\n");
    assert(g_strcmp0(gtk_window_get_title(main), "Café.markdown • — Scrollcase") == 0);
    rename_to(main, original, "Résumé");
    auto renamed = root / "Résumé.markdown";
    assert(!fs::exists(original) && read(renamed) == disk);
    assert(g_strcmp0(gtk_window_get_title(main), "Résumé.markdown • — Scrollcase") == 0);
    assert(gtk_text_buffer_get_selection_bounds(buffer, &a, &b));
    assert(gtk_text_iter_get_offset(&a) == 2 && gtk_text_iter_get_offset(&b) == 5);
    command("win.undo");
    assert(buffer_text(buffer) == "original\n");
    command("win.redo");
    assert(buffer_text(buffer) == "draft original\n");
    command("win.save");
    assert(read(renamed) == "\xef\xbb\xbf"
                            "draft original\r\n");

    command("win.source");
    auto write_view = descendant(
        GTK_WIDGET(main), [](GtkWidget *w) { return GTK_IS_TEXT_VIEW(w) && !GTK_SOURCE_IS_VIEW(w); });
    auto write_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(write_view));
    gtk_text_buffer_get_iter_at_offset(write_buffer, &a, 1);
    gtk_text_buffer_get_iter_at_offset(write_buffer, &b, 6);
    gtk_text_buffer_select_range(write_buffer, &a, &b);
    rename_to(main, root / "Spare.md", "Other.md");
    assert(gtk_text_buffer_get_selection_bounds(write_buffer, &a, &b));
    assert(gtk_text_iter_get_offset(&a) == 1 && gtk_text_iter_get_offset(&b) == 6);
    gtk_text_buffer_get_iter_at_mark(write_buffer, &a, gtk_text_buffer_get_insert(write_buffer));
    assert(gtk_text_iter_get_offset(&a) == 1);
    command("win.source");
    gtk_text_buffer_insert_at_cursor(buffer, "!", -1);
    settle();
    auto unsaved = buffer_text(buffer);
    std::ofstream(renamed) << "external version";
    fs::last_write_time(renamed, fs::last_write_time(renamed) + std::chrono::seconds(2));
    rename_to(main, renamed, "Final.md");
    command("win.save");
    assert(read(root / "Final.md") == "external version" && buffer_text(buffer) == unsaved);
    assert(g_strcmp0(gtk_window_get_title(main), "Final.md • — Scrollcase") == 0);
    gtk_window_destroy(main);
    settle();
    g_object_unref(app);
    fs::remove_all(root);
    std::cout << "GTK file rename checks passed\n";
}
