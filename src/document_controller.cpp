#include "document_controller.hpp"
#include "editor.hpp"
#include "image_asset.hpp"
#include "local_link.hpp"
#include "workspace_sidebar.hpp"
#include <stdexcept>

namespace fs = std::filesystem;

DocumentController::DocumentController(DocumentSession &session, Editor &view, WorkspaceSidebar &sidebar,
                                       Dialogs &dialogs)
    : session(session), editor(view), sidebar(sidebar), dialogs(dialogs) {
    sidebar.open_file = [this](const fs::path &file) { open(file); };
    sidebar.open_recent_folder = [this](const fs::path &folder) { open_folder(folder); };
    sidebar.jump_to_heading = [this](size_t index) {
        const auto &headings = editor.document().headings;
        if (index < headings.size()) {
            show_document();
            editor.jump(headings[index].offset);
        }
    };
}

bool DocumentController::dirty() const {
    return gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(editor.source_buffer())) &&
           editor.current_text() != session.saved_text();
}

Callback DocumentController::remember_selection() {
    return editor.remember_selection();
}

void DocumentController::guard(Callback proceed) {
    if (dialogs.busy())
        return;
    if (dirty())
        dialogs.ask_to_save(session.path(), std::move(proceed), [this](Callback done) { save(std::move(done)); });
    else
        proceed();
}

void DocumentController::new_document() {
    guard([this] {
        session = {};
        show_loaded_document();
    });
}

void DocumentController::sync_location() {
    auto folder = session.path().empty() ? sidebar.root() : session.path().parent_path();
    editor.set_location(folder.string(), site_root(folder, sidebar.root()).string());
}

void DocumentController::open_folder(const fs::path &folder) {
    sidebar.open_folder(folder);
    sync_location();
    updated();
}

void DocumentController::jump_to_heading(const std::string &fragment) {
    if (fragment.empty())
        return;
    int offset = heading_offset(editor.document().headings, fragment);
    if (offset >= 0)
        editor.jump(offset);
}

void DocumentController::open(const fs::path &target, const std::string &fragment) {
    std::error_code ec;
    auto absolute = fs::absolute(target, ec).lexically_normal();
    if (ec) {
        dialogs.error(ec.message());
        return;
    }
    if (fs::is_directory(absolute, ec))
        open_folder(absolute);
    else if (absolute == session.path() && session.same_revision()) {
        show_document();
        jump_to_heading(fragment);
    } else
        guard([this, absolute, fragment] { load(absolute, fragment); });
}

void DocumentController::load(const fs::path &file, const std::string &fragment) {
    try {
        session.load(file);
    } catch (const std::runtime_error &error) {
        dialogs.error(error.what());
        return;
    }
    sidebar.reveal(file);
    show_loaded_document();
    jump_to_heading(fragment);
}

void DocumentController::show_loaded_document() {
    // Another launch can replace the document while a Save As is still open.
    pending_saves.cancel();
    show_document();
    const auto &path = session.path();
    editor.load(session.saved_text(), (path.empty() ? sidebar.root() : path.parent_path()).string());
    sync_location();
    sidebar.refresh(!path.empty());
    updated();
    gtk_widget_grab_focus(editor.active_view());
}

void DocumentController::save(Callback done) {
    if (session.path().empty())
        save_as(std::move(done));
    else
        save_to(session.path(), std::move(done));
}

void DocumentController::save_as(Callback done) {
    dialogs.save_as(sidebar.root(), session.path().filename(), pending_saves,
                    [this, done = std::move(done)](const fs::path &target) { save_to(target, done); });
}

void DocumentController::save_to(const fs::path &target, Callback done) {
    const bool changed_path = session.path() != target;
    try {
        session.save(target, editor.text());
    } catch (const std::runtime_error &error) {
        dialogs.error(error.what());
        return;
    }
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(editor.source_buffer()), false);
    if (changed_path)
        sidebar.reveal(target);
    sync_location();
    if (changed_path)
        sidebar.refresh(true);
    updated();
    if (done)
        done();
}

void DocumentController::renamed(const fs::path &from, const fs::path &to) {
    session.renamed(from, to);
    sync_location();
    sidebar.refresh();
    updated();
}

void DocumentController::removed(const fs::path &file) {
    if (file == session.path()) {
        session = {};
        show_loaded_document();
    } else
        sidebar.refresh();
}
