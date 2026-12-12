#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <string>

class Dialogs;
class DocumentController;
class WorkspaceSidebar;

// Commands act on the clicked row, which may differ from the open document.
class WorkspaceFiles {
  public:
    WorkspaceFiles(GtkWindow *parent, WorkspaceSidebar &sidebar, DocumentController &documents, Dialogs &dialogs);
    WorkspaceFiles(const WorkspaceFiles &) = delete;
    WorkspaceFiles &operator=(const WorkspaceFiles &) = delete;

  private:
    enum class Removal { Trash, Permanent };
    GtkWindow *parent;
    WorkspaceSidebar &sidebar;
    DocumentController &documents;
    Dialogs &dialogs;

    void new_file(const std::filesystem::path &dir);
    void create_file(const std::filesystem::path &target);
    void rename_file(const std::filesystem::path &original);
    void rename_to(const std::filesystem::path &original, const std::filesystem::path &dest);
    void confirm_removal(const std::filesystem::path &target, Removal mode);
    void remove_file(const std::filesystem::path &target, Removal mode);
    void failed(const std::string &message);
};
