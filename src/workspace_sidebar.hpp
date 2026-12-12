#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class DocumentSession;
struct Heading;

class WorkspaceSidebar {
  public:
    WorkspaceSidebar(GtkWindow *parent, const DocumentSession &document);
    WorkspaceSidebar(const WorkspaceSidebar &) = delete;
    WorkspaceSidebar &operator=(const WorkspaceSidebar &) = delete;

    GtkWidget *widget() const { return panel; }
    const std::filesystem::path &root() const { return folder; }
    void open_folder(const std::filesystem::path &folder);
    // Expand the file's ancestors before the next refresh.
    void reveal(const std::filesystem::path &file);
    void refresh(bool scroll_to_current = false);
    void update_outline(const std::vector<Heading> &headings);

    using PathAction = std::function<void(const std::filesystem::path &)>;
    std::function<void()> choose_folder;
    PathAction open_file, new_file, rename_file, trash_file, open_recent_folder;
    std::function<void(size_t)> jump_to_heading;

  private:
    GtkWindow *parent;
    const DocumentSession &document;
    GtkWidget *panel, *files, *outline, *folder_button, *folder_label;
    GtkPopover *recent_popover;
    std::filesystem::path folder;
    std::set<std::filesystem::path> expanded;
    std::vector<std::pair<int, std::string>> outline_labels;

    GtkWidget *folder_controls();
    GtkWidget *files_panel();
    void update_recent_folders();
    void clear(GtkWidget *list);
    void branch(const std::filesystem::path &dir, int depth, bool scroll_to_current);
};
