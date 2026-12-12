#include "workspace_files.hpp"
#include "dialogs.hpp"
#include "document_controller.hpp"
#include "filename_dialog.hpp"
#include "workspace_sidebar.hpp"
#include <glib/gstdio.h>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

WorkspaceFiles::WorkspaceFiles(GtkWindow *parent, WorkspaceSidebar &sidebar, DocumentController &documents,
                               Dialogs &dialogs)
    : parent(parent), sidebar(sidebar), documents(documents), dialogs(dialogs) {
    sidebar.new_file = [this](const fs::path &dir) { new_file(dir); };
    sidebar.rename_file = [this](const fs::path &file) { rename_file(file); };
    sidebar.trash_file = [this](const fs::path &file) { confirm_removal(file, Removal::Trash); };
}

void WorkspaceFiles::failed(const std::string &message) {
    sidebar.refresh();
    dialogs.error(message);
}

void WorkspaceFiles::new_file(const fs::path &dir) {
    if (dir.empty()) {
        dialogs.pick(Picker::Folder, "Choose a Folder for the New File", sidebar.root(),
                     [this](const fs::path &folder) { new_file(folder); });
        return;
    }
    prompt_filename(parent, dir, {}, [this](const fs::path &target) {
        documents.guard([this, target] { create_file(target); });
    });
}

void WorkspaceFiles::create_file(const fs::path &target) {
    g_autoptr(GFile) file = g_file_new_for_path(target.c_str());
    g_autoptr(GError) error = nullptr;
    g_autoptr(GFileOutputStream) stream = g_file_create(file, G_FILE_CREATE_NONE, nullptr, &error);
    if (!stream || !g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, &error)) {
        failed(error->message);
        return;
    }
    documents.load(target);
}

void WorkspaceFiles::rename_file(const fs::path &original) {
    prompt_filename(parent, original.parent_path(), original,
                    [this, original](const fs::path &dest) { rename_to(original, dest); },
                    documents.remember_selection());
}

void WorkspaceFiles::rename_to(const fs::path &original, const fs::path &dest) {
    std::error_code ec;
    auto type = fs::symlink_status(original, ec).type();
    if (ec || (type != fs::file_type::regular && type != fs::file_type::symlink)) {
        failed(ec ? ec.message() : "This item is no longer a file.");
        return;
    }
    // Another process may have created the destination while the dialog was open.
    if (renameat2(AT_FDCWD, original.c_str(), AT_FDCWD, dest.c_str(), RENAME_NOREPLACE) != 0) {
        auto message = std::error_code(errno, std::generic_category()).message();
        failed("Could not rename “" + original.filename().string() + "”. " + message);
        return;
    }
    documents.renamed(original, dest);
}

void WorkspaceFiles::confirm_removal(const fs::path &target, Removal mode) {
    bool permanent = mode == Removal::Permanent;
    bool unsaved = target == documents.path() && documents.dirty();
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new(
        permanent ? "Delete “%s” permanently?" : "Move “%s” to Trash?", target.filename().c_str());
    if (permanent)
        gtk_alert_dialog_set_detail(
            dialog, unsaved ? "Trash is unavailable here. Deleting this file also discards its unsaved changes."
                            : "Trash is unavailable here. This deletion cannot be undone.");
    else if (unsaved)
        gtk_alert_dialog_set_detail(dialog,
                                    "This file has unsaved changes. Choose which version to move to Trash.");
    else
        gtk_alert_dialog_set_detail(dialog, "You can restore the file from Trash.");
    const char *buttons[] = {"Cancel",
                             permanent ? "Delete Permanently"
                             : unsaved ? "Discard Changes and Trash"
                                       : "Move to Trash",
                             unsaved && !permanent ? "Save and Trash" : nullptr, nullptr};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    dialogs.confirm(dialog, [this, target, mode](int choice) {
        auto remove = [this, target, mode] { remove_file(target, mode); };
        if (choice == 1)
            remove();
        else if (choice == 2 && target == documents.path())
            documents.save(remove);
    });
}

void WorkspaceFiles::remove_file(const fs::path &target, Removal mode) {
    g_autoptr(GFile) file = g_file_new_for_path(target.c_str());
    if (g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr) == G_FILE_TYPE_DIRECTORY) {
        failed("This item is now a folder.");
        return;
    }
    if (mode == Removal::Permanent) {
        // unlink cannot remove a directory that replaced the file after the check.
        if (g_unlink(target.c_str()) != 0) {
            failed(g_strerror(errno));
            return;
        }
    } else {
        g_autoptr(GError) error = nullptr;
        if (!g_file_trash(file, nullptr, &error)) {
            if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
                confirm_removal(target, Removal::Permanent);
            else
                failed(error->message);
            return;
        }
    }
    documents.removed(target);
}
