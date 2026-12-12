#pragma once
#include "dialogs.hpp"
#include "document_session.hpp"

class Editor;
class WorkspaceSidebar;

// Coordinates the editable buffer with the last successful load or save.
class DocumentController {
  public:
    DocumentController(DocumentSession &session, Editor &editor, WorkspaceSidebar &sidebar, Dialogs &dialogs);
    Callback show_document, updated;
    const std::filesystem::path &path() const { return session.path(); }
    Callback remember_selection();
    bool dirty() const;
    void guard(Callback proceed);
    void new_document();
    void open(const std::filesystem::path &target, const std::string &fragment = {});
    void open_folder(const std::filesystem::path &folder);
    void save(Callback done = {});
    void save_as(Callback done = {});
    void jump_to_heading(const std::string &fragment);

    // Workspace commands have already resolved unsaved changes before these calls.
    void load(const std::filesystem::path &file, const std::string &fragment = {});
    void renamed(const std::filesystem::path &from, const std::filesystem::path &to);
    void removed(const std::filesystem::path &file);

  private:
    DocumentSession &session;
    Editor &editor;
    WorkspaceSidebar &sidebar;
    Dialogs &dialogs;
    AsyncScope pending_saves;
    void sync_location();
    void show_loaded_document();
    void save_to(const std::filesystem::path &target, Callback done);
};
