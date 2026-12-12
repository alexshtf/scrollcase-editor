#include "../src/window.hpp"
#include <gtksourceview/gtksource.h>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <vector>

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

static GtkWidget *recent_folder_list(GtkWindow *window) {
    auto menu = descendant(GTK_WIDGET(window), [](GtkWidget *w) {
        return GTK_IS_MENU_BUTTON(w) && g_strcmp0(gtk_widget_get_tooltip_text(w), "Recent folders") == 0;
    });
    assert(menu);
    for (int i = 0; i < 200 && gtk_widget_get_width(menu) == 0; ++i) {
        settle();
        g_usleep(5000);
    }
    assert(gtk_widget_get_width(menu) > 0);
    gtk_menu_button_popup(GTK_MENU_BUTTON(menu));
    settle();
    auto popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(menu));
    assert(gtk_widget_get_visible(GTK_WIDGET(popover)));
    return gtk_popover_get_child(popover);
}

static void check_recent_folders(GtkApplication *app, const fs::path &root) {
    g_application_activate(G_APPLICATION(app));
    auto window = gtk_application_get_active_window(app);
    auto list = recent_folder_list(window);
    assert(GTK_IS_LABEL(gtk_widget_get_first_child(list)));
    gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(list, GTK_TYPE_POPOVER)));

    auto second = root / "Notes #2";
    fs::create_directory(second);
    for (const auto &folder : {root, second, root}) {
        auto file = g_file_new_for_path(folder.c_str());
        g_application_open(G_APPLICATION(app), &file, 1, "");
        g_object_unref(file);
    }
    gtk_window_destroy(window);
    settle();
    g_application_activate(G_APPLICATION(app));
    window = gtk_application_get_active_window(app);
    list = recent_folder_list(window);
    auto first = gtk_widget_get_first_child(list);
    auto next = gtk_widget_get_next_sibling(first);
    assert(GTK_IS_BUTTON(first) && g_strcmp0(gtk_widget_get_tooltip_text(first), root.c_str()) == 0);
    assert(GTK_IS_BUTTON(next) && g_strcmp0(gtk_widget_get_tooltip_text(next), second.c_str()) == 0);
    assert(!gtk_widget_get_next_sibling(next));
    g_signal_emit_by_name(next, "clicked");
    settle();
    assert(descendant(GTK_WIDGET(window), [&](GtkWidget *w) {
        return gtk_widget_has_css_class(w, "workspace-folder-button") &&
               g_strcmp0(gtk_widget_get_tooltip_text(w), second.c_str()) == 0;
    }));
    list = recent_folder_list(window);
    assert(g_strcmp0(gtk_widget_get_tooltip_text(gtk_widget_get_first_child(list)), second.c_str()) == 0);
    gtk_window_destroy(window);
    settle();
}

static GtkWindow *transient_for(GtkWindow *window) {
    auto windows = gtk_window_get_toplevels();
    for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
        auto item = GTK_WINDOW(g_list_model_get_item(windows, i));
        if (gtk_window_get_transient_for(item) == window)
            return item;
        g_object_unref(item);
    }
    return nullptr;
}

static void open_files(GtkApplication *app, std::initializer_list<fs::path> paths) {
    std::vector<GFile *> files;
    for (auto &path : paths)
        files.push_back(g_file_new_for_path(path.c_str()));
    g_application_open(G_APPLICATION(app), files.data(), files.size(), "");
    for (auto file : files)
        g_object_unref(file);
    settle();
}

static void check_save_as(GtkApplication *app, const fs::path &first, const fs::path &second) {
    open_files(app, {first});
    auto window = gtk_application_get_active_window(app);
    assert(gtk_widget_activate_action(GTK_WIDGET(window), "win.save-as", nullptr));
    settle();
    auto chooser = transient_for(window);
    assert(chooser && gtk_widget_get_visible(GTK_WIDGET(chooser)));

    // A second launch can open a file in this window despite the modal chooser.
    open_files(app, {second});
    for (int i = 0; i < 200 && gtk_widget_get_visible(GTK_WIDGET(chooser)); ++i) {
        settle();
        g_usleep(5000);
    }
    assert(!gtk_widget_get_visible(GTK_WIDGET(chooser)));
    assert(gtk_window_get_title(window) == second.filename().string() + " — Scrollcase");
    g_object_unref(chooser);
    gtk_window_destroy(window);
    settle();
}

static void check_reopen(GtkApplication *app, const fs::path &root) {
    auto path = root / "Reload.md";
    std::ofstream(path) << "before\n";
    open_files(app, {path});
    auto window = gtk_application_get_active_window(app);
    assert(gtk_widget_activate_action(GTK_WIDGET(window), "win.source", nullptr));
    auto buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gtk_window_get_focus(window)));
    auto current_row = [&] {
        return descendant(GTK_WIDGET(window), [&](GtkWidget *w) {
            return gtk_widget_has_css_class(w, "current-file-button") &&
                   g_strcmp0(gtk_widget_get_tooltip_text(w), path.filename().c_str()) == 0;
        });
    };
    auto click_file = [&] {
        auto row = current_row();
        assert(row);
        g_signal_emit_by_name(row, "clicked");
        settle();
    };
    std::ofstream(path) << "after\r\n";
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(2));
    click_file();
    assert(buffer_text(buffer) == "after\n");
    gtk_text_buffer_insert_at_cursor(buffer, "edit ", -1);
    click_file();
    assert(!transient_for(window) && buffer_text(buffer) == "edit after\n");
    g_autoptr(GtkWidget) row = GTK_WIDGET(g_object_ref(current_row()));
    assert(gtk_widget_activate_action(GTK_WIDGET(window), "win.save", nullptr));
    assert(read(path) == "edit after\r\n");
    assert(current_row() == row);

    gtk_text_buffer_insert_at_cursor(buffer, "draft ", -1);
    auto draft = buffer_text(buffer);
    std::ofstream(path) << "external";
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(3));
    for (auto choice : {"Cancel", "Discard"}) {
        click_file();
        auto prompt = transient_for(window);
        assert(prompt && buffer_text(buffer) == draft);
        press(prompt, choice);
        g_object_unref(prompt);
    }
    assert(buffer_text(buffer) == "external" && !gtk_text_buffer_get_modified(buffer));
    gtk_window_destroy(window);
    settle();
}

static void check_missing_file(GtkApplication *app, const fs::path &root) {
    auto path = root / "Before.md", moved = root / "After.md";
    std::ofstream(path) << "on disk";
    open_files(app, {path});
    auto window = gtk_application_get_active_window(app);
    assert(gtk_widget_activate_action(GTK_WIDGET(window), "win.source", nullptr));
    auto buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gtk_window_get_focus(window)));
    gtk_text_buffer_insert_at_cursor(buffer, "draft ", -1);
    fs::rename(path, moved);
    assert(gtk_widget_activate_action(GTK_WIDGET(window), "win.save", nullptr));
    settle();
    assert(!fs::exists(path) && read(moved) == "on disk");
    assert(buffer_text(buffer) == "draft on disk" && gtk_text_buffer_get_modified(buffer));
    auto warning = transient_for(window);
    assert(warning);
    gtk_window_close(warning);
    settle();
    g_object_unref(warning);
    gtk_window_destroy(window);
    settle();
}

static void check_multiple_files(GtkApplication *app, const fs::path &first, const fs::path &second) {
    open_files(app, {first, second});
    auto find = [&](const fs::path &path) {
        for (auto it = gtk_application_get_windows(app); it; it = it->next) {
            auto window = GTK_WINDOW(it->data);
            if (gtk_window_get_title(window) == path.filename().string() + " — Scrollcase")
                return window;
        }
        return static_cast<GtkWindow *>(nullptr);
    };
    auto a = find(first), b = find(second);
    assert(a && b && a != b);
    auto font_size = [](GtkWindow *window) {
        auto view = descendant(GTK_WIDGET(window), [](GtkWidget *w) {
            return gtk_widget_has_css_class(w, "write-view");
        });
        assert(view);
        return pango_font_description_get_size(
            pango_context_get_font_description(gtk_widget_get_pango_context(view)));
    };
    auto initial = font_size(b);
    assert(gtk_widget_activate_action(GTK_WIDGET(a), "win.zoom-in", nullptr));
    for (int i = 0; i < 100 && font_size(a) == initial; ++i) {
        settle();
        g_usleep(5000);
    }
    assert(font_size(a) > initial && font_size(b) == initial);
    open_files(app, {first});
    open_files(app, {second, first});
    assert(g_list_length(gtk_application_get_windows(app)) == 2);
    assert(find(first) == a && find(second) == b);
    while (auto windows = gtk_application_get_windows(app))
        gtk_window_destroy(GTK_WINDOW(windows->data));
    settle();
}

static void check_macro_tab(GtkApplication *app, const fs::path &root) {
    auto path = root / "Math.md";
    std::ofstream(path) << "Writing $";
    auto file = g_file_new_for_path(path.c_str());
    g_application_open(G_APPLICATION(app), &file, 1, "");
    g_object_unref(file);
    auto window = gtk_application_get_active_window(app);
    auto command = [&](const char *name) {
        assert(gtk_widget_activate_action(GTK_WIDGET(window), name, nullptr));
        settle();
    };
    command("win.source");
    auto document = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gtk_window_get_focus(window)));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(document, &end);
    gtk_text_buffer_place_cursor(document, &end);
    gtk_text_buffer_insert_at_cursor(document, "\\abs", -1);
    command("win.customize-math-macros");
    auto tabs = GTK_NOTEBOOK(descendant(GTK_WIDGET(window), [](GtkWidget *w) { return GTK_IS_NOTEBOOK(w); }));
    assert(gtk_notebook_get_current_page(tabs) == 1);
    auto view = gtk_window_get_focus(window);
    assert(GTK_SOURCE_IS_VIEW(view));
    auto config = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    assert(config != document && buffer_text(config).find("v([a-z])") != std::string::npos);
    assert(!g_action_group_get_action_enabled(G_ACTION_GROUP(window), "bold"));
    const std::string json = R"({"macros":[{"trigger":"abs","template":"|$0|"}]})";
    gtk_text_buffer_set_text(config, json.c_str(), -1);
    command("win.customize-math-macros");
    command("win.save");
    auto settings = fs::path(g_get_user_config_dir()) / "scrollcase-editor" / "math-macros.json";
    assert(read(settings) == json && read(path) == "Writing $");
    gtk_text_buffer_set_text(config, "{", -1);
    command("win.save");
    assert(read(settings) == json && buffer_text(config) == "{");
    assert(descendant(gtk_notebook_get_nth_page(tabs, 1), [](GtkWidget *w) {
        return GTK_IS_LABEL(w) && gtk_widget_has_css_class(w, "error");
    }));
    gtk_notebook_set_current_page(tabs, 0);
    command("win.expand-math-macro");
    gtk_text_buffer_insert_at_cursor(document, "x", -1);
    assert(buffer_text(document) == "Writing $|x|");
    command("win.save");
    assert(read(path) == "Writing $|x|" && read(settings) == json);
    command("win.customize-math-macros");
    assert(buffer_text(config) == "{");
    gtk_window_close(window);
    settle();
    auto prompt = transient_for(window);
    assert(prompt);
    press(prompt, "Discard");
    g_object_unref(prompt);
    assert(!gtk_application_get_windows(app));
    file = g_file_new_for_path(path.c_str());
    g_application_open(G_APPLICATION(app), &file, 1, "");
    g_object_unref(file);
    window = gtk_application_get_active_window(app);
    command("win.source");
    document = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gtk_window_get_focus(window)));
    gtk_text_buffer_get_end_iter(document, &end);
    gtk_text_buffer_place_cursor(document, &end);
    gtk_text_buffer_insert_at_cursor(document, "\\abs", -1);
    command("win.expand-math-macro");
    assert(buffer_text(document) == "Writing $|x|||");
    command("win.customize-math-macros");
    config = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gtk_window_get_focus(window)));
    assert(buffer_text(config) == json);
    std::ofstream(settings) << R"({"macros":[]})";
    fs::last_write_time(settings, fs::last_write_time(settings) + std::chrono::seconds(2));
    gtk_text_buffer_set_text(config, R"({"macros": []})", -1);
    command("win.save");
    assert(read(settings) == R"({"macros":[]})" && gtk_text_buffer_get_modified(config));
    gtk_window_destroy(window);
    settle();
}

static void check_files_scroll(GtkApplication *app, const fs::path &dir) {
    fs::create_directories(dir / "Notes");
    for (int i = 0; i < 90; ++i)
        std::ofstream(dir / ("Note " + std::to_string(i) + ".md")) << "Note\n";
    auto file = g_file_new_for_path((dir / "Note 0.md").c_str());
    g_application_open(G_APPLICATION(app), &file, 1, "");
    g_object_unref(file);
    auto window = gtk_application_get_active_window(app);
    auto selected = descendant(GTK_WIDGET(window), [](GtkWidget *w) {
        return gtk_widget_has_css_class(w, "current-file-button");
    });
    assert(selected);
    auto scroll = GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(selected, GTK_TYPE_SCROLLED_WINDOW));
    auto adjustment = gtk_scrolled_window_get_vadjustment(scroll);
    auto wait_for_frames = [] {
        auto until = g_get_monotonic_time() + 300 * G_TIME_SPAN_MILLISECOND;
        do {
            settle();
            g_usleep(5000);
        } while (g_get_monotonic_time() < until);
    };
    wait_for_frames();
    auto position = (gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment)) / 2;
    assert(position > 0);
    gtk_adjustment_set_value(adjustment, position);
    wait_for_frames();
    auto list = GTK_LIST_BOX(gtk_widget_get_ancestor(selected, GTK_TYPE_LIST_BOX));
    auto row = gtk_list_box_get_row_at_y(list, position + gtk_adjustment_get_page_size(adjustment) / 2);
    assert(row);
    auto index = gtk_list_box_row_get_index(row);
    auto file_button = descendant(GTK_WIDGET(row), [](GtkWidget *w) {
        return gtk_widget_has_css_class(w, "sidebar-item-button");
    });
    assert(file_button && file_button != selected);
    gtk_widget_grab_focus(file_button);
    g_signal_emit_by_name(file_button, "clicked");
    wait_for_frames();
    position = gtk_adjustment_get_value(adjustment);
    auto row_y = [&] {
        auto current = gtk_list_box_get_row_at_index(list, index);
        graphene_rect_t bounds;
        assert(current && gtk_widget_compute_bounds(GTK_WIDGET(current), GTK_WIDGET(scroll), &bounds));
        return bounds.origin.y;
    };
    auto initial_y = row_y();
    auto check_position = [&](const char *action) {
        wait_for_frames();
        if (gtk_adjustment_get_value(adjustment) != position)
            g_error("%s scrolled Files from %g to %g", action, position, gtk_adjustment_get_value(adjustment));
        assert(row_y() == initial_y);
    };
    for (auto label : {"Source", "Write", "Source", "Write"}) {
        auto toggle = descendant(GTK_WIDGET(window), [&](GtkWidget *w) {
            return GTK_IS_TOGGLE_BUTTON(w) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(w)), label) == 0;
        });
        assert(toggle);
        gtk_widget_grab_focus(toggle);
        g_signal_emit_by_name(toggle, "clicked");
        check_position(label);
        assert(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle)));
    }
    for (auto icon : {"pan-down-symbolic", "open-menu-symbolic"}) {
        auto menu = descendant(GTK_WIDGET(window), [&](GtkWidget *w) {
            return GTK_IS_MENU_BUTTON(w) &&
                   g_strcmp0(gtk_menu_button_get_icon_name(GTK_MENU_BUTTON(w)), icon) == 0;
        });
        assert(menu);
        gtk_menu_button_popup(GTK_MENU_BUTTON(menu));
        check_position(icon);
        gtk_menu_button_popdown(GTK_MENU_BUTTON(menu));
        check_position("Closing menu");
    }
    assert(gtk_widget_activate_action(GTK_WIDGET(window), "win.save", nullptr));
    check_position("Save");
    auto folder = descendant(GTK_WIDGET(window), [](GtkWidget *w) {
        return GTK_IS_BUTTON(w) && g_strcmp0(gtk_widget_get_tooltip_text(w), "Notes") == 0;
    });
    assert(folder);
    g_signal_emit_by_name(folder, "clicked");
    check_position("Expanding a folder");
    gtk_window_destroy(window);
    settle();
}

int main() {
    auto dir = g_dir_make_tmp("scrollcase-editor-rename-XXXXXX", nullptr);
    assert(dir);
    fs::path root(dir);
    g_free(dir);
    g_setenv("XDG_STATE_HOME", (root / ".state").c_str(), true);
    g_setenv("XDG_CONFIG_HOME", (root / ".config").c_str(), true);
    g_setenv("XDG_DATA_HOME", (root / ".data").c_str(), true);
    g_setenv("GDK_DEBUG", "no-portals", true); // Inspect the in-process file chooser.
    gtk_init();
    auto original = root / "Café.markdown", other = root / "Other.md";
    const std::string disk = "\xef\xbb\xbforiginal\r\n";
    std::ofstream(original) << disk;
    std::ofstream(other) << "other\n";
    auto app =
        gtk_application_new("io.github.alexshtf.Scrollcase.FilesRegression",
                            GApplicationFlags(G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN));
    connect_editor_window(app);
    assert(g_application_register(G_APPLICATION(app), nullptr, nullptr));
    check_recent_folders(app, root);
    check_save_as(app, original, other);
    check_reopen(app, root);
    check_missing_file(app, root);
    check_multiple_files(app, original, other);
    check_macro_tab(app, root);
    check_files_scroll(app, root / ".scroll");
    open_files(app, {root, original});
    assert(g_list_length(gtk_application_get_windows(app)) == 1);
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
    std::cout << "GTK macro tab, recent folder and file rename checks passed\n";
}
