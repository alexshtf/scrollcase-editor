#include "dialogs.hpp"

namespace fs = std::filesystem;

void Dialogs::error(const std::string &message) const {
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", message.c_str());
    gtk_alert_dialog_show(dialog, parent);
}

void Dialogs::confirm(GtkAlertDialog *dialog, std::function<void(int)> chosen) {
    if (confirming)
        return;
    confirming = true;
    auto finish = [this, chosen = std::move(chosen)](GObject *object, GAsyncResult *result) {
        int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(object), result, nullptr);
        confirming = false;
        chosen(choice);
    };
    requests.run(gtk_alert_dialog_choose, std::move(finish), dialog, parent);
}

void Dialogs::ask_to_save(const fs::path &file, Callback proceed, std::function<void(Callback)> save) {
    auto name = file.empty() ? "Untitled" : file.filename().string();
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("Save changes to %s?", name.c_str());
    const char *buttons[] = {"Cancel", "Discard", "Save", nullptr};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 2);
    confirm(dialog, [proceed = std::move(proceed), save = std::move(save)](int choice) {
        if (choice == 1)
            proceed();
        else if (choice == 2)
            save(proceed);
    });
}

static void set_folder(GtkFileDialog *dialog, const fs::path &folder) {
    if (!folder.empty()) {
        g_autoptr(GFile) base = g_file_new_for_path(folder.c_str());
        gtk_file_dialog_set_initial_folder(dialog, base);
    }
}

static void set_filters(GtkFileDialog *dialog, Picker kind) {
    g_autoptr(GListStore) filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
    if (kind == Picker::Image) {
        gtk_file_filter_set_name(filter, "Images");
        gtk_file_filter_add_mime_type(filter, "image/*");
    } else if (kind == Picker::SavePng) {
        gtk_file_filter_set_name(filter, "PNG images");
        gtk_file_filter_add_suffix(filter, "png");
    } else {
        gtk_file_filter_set_name(filter, "Markdown and text files");
        for (auto suffix : {"md", "markdown", "mdown", "mkd", "txt"})
            gtk_file_filter_add_suffix(filter, suffix);
    }
    g_list_store_append(filters, filter);
    if (kind == Picker::Document) {
        g_autoptr(GtkFileFilter) all = gtk_file_filter_new();
        gtk_file_filter_set_name(all, "All files");
        gtk_file_filter_add_pattern(all, "*");
        g_list_store_append(filters, all);
    }
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
    gtk_file_dialog_set_default_filter(dialog, filter);
}

using FinishPicker = GFile *(*)(GtkFileDialog *, GAsyncResult *, GError **);

static auto local_file(const Dialogs &dialogs, FinishPicker finish, Dialogs::PathAction chosen) {
    return [&dialogs, finish, chosen = std::move(chosen)](GObject *object, GAsyncResult *result) {
        g_autoptr(GError) error = nullptr;
        g_autoptr(GFile) file = finish(GTK_FILE_DIALOG(object), result, &error);
        if (!file) {
            if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
                dialogs.error(error->message);
            return;
        }
        g_autofree char *path = g_file_get_path(file);
        if (path)
            chosen(path);
        else
            dialogs.error("Choose a local file or folder.");
    };
}

void Dialogs::pick(Picker kind, const char *title, const fs::path &initial, PathAction chosen) {
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, title);
    set_folder(dialog, initial);
    if (kind != Picker::Folder)
        set_filters(dialog, kind);
    auto run = [&](auto start, FinishPicker finish) {
        requests.run(start, local_file(*this, finish, std::move(chosen)), dialog, parent);
    };
    if (kind == Picker::Folder)
        run(gtk_file_dialog_select_folder, gtk_file_dialog_select_folder_finish);
    else if (kind == Picker::SavePng) {
        gtk_file_dialog_set_initial_name(dialog, "image.png");
        run(gtk_file_dialog_save, gtk_file_dialog_save_finish);
    } else
        run(gtk_file_dialog_open, gtk_file_dialog_open_finish);
}

void Dialogs::save_as(const fs::path &folder, const fs::path &name, AsyncScope &saves, PathAction chosen) {
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_initial_name(dialog, name.empty() ? "Untitled.md" : name.c_str());
    set_folder(dialog, folder);
    saves.run(gtk_file_dialog_save, local_file(*this, gtk_file_dialog_save_finish, std::move(chosen)),
              dialog, parent);
}
