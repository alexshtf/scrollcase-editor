#include "workspace_sidebar.hpp"
#include "document_session.hpp"
#include "filename_dialog.hpp"
#include "markdown.hpp"
#include "recent_folders.hpp"
#include "ui_signal.hpp"
#include <algorithm>

namespace fs = std::filesystem;

namespace {
GtkWidget *scroll(GtkWidget *child) {
    auto sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), child);
    gtk_widget_set_vexpand(sw, true);
    return sw;
}

GtkWidget *row_button(const std::string &title, int depth, const char *symbol = nullptr, bool dated = false) {
    auto button = gtk_button_new();
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "sidebar-item-button");
    auto box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_margin_start(box, depth * 13);
    if (symbol)
        gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(symbol));
    auto label = gtk_label_new(dated ? title.c_str() + 11 : title.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    if (dated) {
        auto labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_box_append(GTK_BOX(labels), label);
        auto date = gtk_label_new(title.substr(0, 10).c_str());
        gtk_label_set_xalign(GTK_LABEL(date), 0);
        gtk_widget_add_css_class(date, "file-date-label");
        gtk_box_append(GTK_BOX(labels), date);
        gtk_box_append(GTK_BOX(box), labels);
    } else
        gtk_box_append(GTK_BOX(box), label);
    gtk_button_set_child(GTK_BUTTON(button), box);
    gtk_widget_set_tooltip_text(button, title.c_str());
    return button;
}

GtkWidget *file_menu(const fs::path &target, bool file) {
    auto menu = GTK_MENU_BUTTON(gtk_menu_button_new());
    gtk_menu_button_set_icon_name(menu, "view-more-symbolic");
    gtk_menu_button_set_has_frame(menu, false);
    gtk_widget_add_css_class(GTK_WIDGET(menu), "file-actions-menu");
    gtk_widget_set_valign(GTK_WIDGET(menu), GTK_ALIGN_CENTER);
    auto label = "Actions for " + target.filename().string();
    gtk_widget_set_tooltip_text(GTK_WIDGET(menu), label.c_str());
    gtk_accessible_update_property(GTK_ACCESSIBLE(menu), GTK_ACCESSIBLE_PROPERTY_LABEL, label.c_str(),
                                   -1);
    struct Item {
        fs::path target;
        bool file;
    };
    gtk_menu_button_set_create_popup_func(
        menu,
        +[](GtkMenuButton *button, gpointer data) {
            auto &item = *static_cast<Item *>(data);
            g_autoptr(GMenu) model = g_menu_new();
            auto add = [&](const char *label, const char *action, const fs::path &path) {
                g_autoptr(GMenuItem) entry = g_menu_item_new(label, nullptr);
                g_menu_item_set_action_and_target_value(entry, action, g_variant_new_bytestring(path.c_str()));
                g_menu_append_item(model, entry);
            };
            add("New File Here…", "files.new", item.file ? item.target.parent_path() : item.target);
            if (item.file) {
                add("Rename…", "files.rename", item.target);
                add("Move to Trash…", "files.trash", item.target);
            }
            gtk_menu_button_set_menu_model(button, G_MENU_MODEL(model));
        },
        new Item{target, file}, +[](gpointer p) { delete static_cast<Item *>(p); });
    return GTK_WIDGET(menu);
}

GtkWidget *file_row(GtkWidget *button, const fs::path &path, bool file) {
    auto menu = file_menu(path, file);
    auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(line, "file-browser-row");
    gtk_widget_set_hexpand(button, true);
    gtk_box_append(GTK_BOX(line), button);
    gtk_box_append(GTK_BOX(line), menu);
    auto click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
    g_signal_connect(click, "pressed",
                     G_CALLBACK(+[](GtkGestureClick *gesture, int, double, double, gpointer p) {
                         gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
                         gtk_menu_button_popup(GTK_MENU_BUTTON(p));
                     }),
                     menu);
    gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(click));
    auto keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed",
                     G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType mods,
                                    gpointer p) -> gboolean {
                         if (key != GDK_KEY_Menu &&
                             !(key == GDK_KEY_F10 && (mods & GDK_SHIFT_MASK)))
                             return false;
                         gtk_menu_button_popup(GTK_MENU_BUTTON(p));
                         return true;
                     }),
                     menu);
    gtk_widget_add_controller(button, keys);
    if (file) {
        auto shortcuts = gtk_shortcut_controller_new();
        gtk_shortcut_controller_add_shortcut(
            GTK_SHORTCUT_CONTROLLER(shortcuts),
            gtk_shortcut_new_with_arguments(gtk_keyval_trigger_new(GDK_KEY_F2, GdkModifierType(0)),
                                            gtk_named_action_new("files.rename"), "^ay", path.c_str()));
        gtk_widget_add_controller(line, shortcuts);
    }
    return line;
}

void scroll_to_file(GtkWidget *button) {
    gtk_widget_add_tick_callback(
        button,
        +[](GtkWidget *w, GdkFrameClock *, gpointer) -> gboolean {
            auto list = gtk_widget_get_ancestor(w, GTK_TYPE_LIST_BOX);
            auto scroll = gtk_widget_get_ancestor(w, GTK_TYPE_SCROLLED_WINDOW);
            graphene_rect_t pos;
            if (!gtk_widget_get_height(w))
                return G_SOURCE_CONTINUE;
            if (list && scroll && gtk_widget_compute_bounds(w, list, &pos)) {
                auto adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
                if (gtk_adjustment_get_upper(adj) < pos.origin.y + pos.size.height)
                    return G_SOURCE_CONTINUE;
                gtk_adjustment_clamp_page(adj, pos.origin.y, pos.origin.y + pos.size.height);
            }
            return G_SOURCE_REMOVE;
        },
        nullptr, nullptr);
}
} // namespace

WorkspaceSidebar::WorkspaceSidebar(GtkWindow *parent, const DocumentSession &document)
    : parent(parent), document(document) {
    panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(panel, "sidebar-panel");
    gtk_widget_set_size_request(panel, 160, -1);
    gtk_box_append(GTK_BOX(panel), folder_controls());
    auto stack = gtk_stack_new();
    auto sidebar_tabs = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sidebar_tabs), GTK_STACK(stack));
    gtk_widget_set_halign(sidebar_tabs, GTK_ALIGN_FILL);
    gtk_widget_add_css_class(sidebar_tabs, "sidebar-tabs");
    gtk_widget_set_margin_top(sidebar_tabs, 11);
    gtk_widget_set_margin_bottom(sidebar_tabs, 11);
    gtk_box_append(GTK_BOX(panel), sidebar_tabs);
    files = gtk_list_box_new();
    outline = gtk_list_box_new();
    for (auto list : {files, outline}) {
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
        gtk_widget_add_css_class(list, "navigation-sidebar");
    }
    gtk_stack_add_titled(GTK_STACK(stack), files_panel(), "files", "Files");
    gtk_stack_add_titled(GTK_STACK(stack), scroll(outline), "outline", "Outline");
    gtk_widget_set_vexpand(stack, true);
    gtk_box_append(GTK_BOX(panel), stack);
}

GtkWidget *WorkspaceSidebar::folder_controls() {
    auto controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(controls, "workspace-folder-controls");
    folder_button = gtk_button_new();
    gtk_widget_set_hexpand(folder_button, true);
    gtk_widget_add_css_class(folder_button, "workspace-folder-button");
    auto folder_line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    gtk_box_append(GTK_BOX(folder_line), gtk_image_new_from_icon_name("folder-open-symbolic"));
    folder_label = gtk_label_new("Open Folder…");
    gtk_label_set_ellipsize(GTK_LABEL(folder_label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_hexpand(folder_label, true);
    gtk_label_set_xalign(GTK_LABEL(folder_label), 0);
    gtk_box_append(GTK_BOX(folder_line), folder_label);
    gtk_button_set_child(GTK_BUTTON(folder_button), folder_line);
    gtk_widget_set_tooltip_text(folder_button, "Choose workspace folder");
    gtk_box_append(GTK_BOX(controls), folder_button);
    on_signal(folder_button, "clicked", [this] { choose_folder(); });
    auto recent = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(recent), "pan-down-symbolic");
    gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(recent), false);
    gtk_widget_set_tooltip_text(recent, "Recent folders");
    gtk_accessible_update_property(GTK_ACCESSIBLE(recent), GTK_ACCESSIBLE_PROPERTY_LABEL, "Recent folders", -1);
    recent_popover = GTK_POPOVER(gtk_popover_new());
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(recent), GTK_WIDGET(recent_popover));
    on_signal(GTK_WIDGET(recent_popover), "show", [this] { update_recent_folders(); });
    gtk_box_append(GTK_BOX(controls), recent);
    return controls;
}

GtkWidget *WorkspaceSidebar::files_panel() {
    auto file_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(file_panel), scroll(files));
    auto add = gtk_button_new();
    auto add_label = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(add_label), gtk_image_new_from_icon_name("document-new-symbolic"));
    gtk_box_append(GTK_BOX(add_label), gtk_label_new("New File…"));
    gtk_button_set_child(GTK_BUTTON(add), add_label);
    gtk_widget_add_css_class(add, "flat");
    gtk_widget_add_css_class(add, "new-file-button");
    gtk_widget_set_tooltip_text(add, "Create a file in the workspace folder");
    on_signal(add, "clicked", [this] { new_file(folder); });
    gtk_box_append(GTK_BOX(file_panel), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(file_panel), add);

    g_autoptr(GSimpleActionGroup) actions = g_simple_action_group_new();
    auto bind = [&](const char *name, PathAction &handler) {
        g_autoptr(GSimpleAction) action = g_simple_action_new(name, G_VARIANT_TYPE_BYTESTRING);
        g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *arg, gpointer data) {
            auto &fn = *static_cast<PathAction *>(data);
            fn(fs::path(g_variant_get_bytestring(arg)));
        }), &handler);
        g_action_map_add_action(G_ACTION_MAP(actions), G_ACTION(action));
    };
    bind("new", new_file);
    bind("rename", rename_file);
    bind("trash", trash_file);
    gtk_widget_insert_action_group(files, "files", G_ACTION_GROUP(actions));
    return file_panel;
}

void WorkspaceSidebar::update_recent_folders() {
    // A different window may have opened a folder since this menu was last shown.
    RecentFolders recent_folders;
    auto list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_popover_set_child(recent_popover, list);
    if (recent_folders.entries().empty())
        gtk_box_append(GTK_BOX(list), gtk_label_new("No recently opened folders"));
    for (const auto &recent : recent_folders.entries()) {
        g_autofree char *display = g_filename_display_name(recent.c_str());
        auto label = gtk_label_new(display);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_START);
        auto button = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(button), label);
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_set_tooltip_text(button, display);
        gtk_box_append(GTK_BOX(list), button);
        on_signal(button, "clicked", [this, recent] {
            gtk_popover_popdown(recent_popover);
            std::error_code ec;
            if (fs::is_directory(recent, ec)) {
                open_recent_folder(recent);
                return;
            }
            g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("This folder is no longer available.");
            gtk_alert_dialog_show(alert, parent);
        });
    }
}

void WorkspaceSidebar::open_folder(const fs::path &path) {
    folder = path.lexically_normal();
    if (!folder.has_filename() && folder != folder.root_path())
        folder = folder.parent_path();
    RecentFolders().remember(folder);
    expanded.clear();
    refresh();
}

void WorkspaceSidebar::reveal(const fs::path &file) {
    auto relative = file.lexically_relative(folder);
    if (folder.empty() || relative.empty() || *relative.begin() == "..") {
        folder = file.parent_path();
        expanded.clear();
    }
    for (auto dir = file.parent_path(); dir != folder && dir.has_relative_path(); dir = dir.parent_path())
        expanded.insert(dir);
}

void WorkspaceSidebar::clear(GtkWidget *list) {
    // Clear focus while the row still has parents. Otherwise its viewport
    // can keep focus-within and scroll to controls elsewhere in the window.
    auto focus = gtk_window_get_focus(parent);
    if (focus && gtk_widget_is_ancestor(focus, list))
        gtk_window_set_focus(parent, nullptr);
    gtk_list_box_remove_all(GTK_LIST_BOX(list));
}

void WorkspaceSidebar::branch(const fs::path &dir, int depth, bool scroll_to_current) {
    enum class Entry { Folder, File };
    std::vector<std::pair<Entry, fs::path>> entries;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const auto &path = it->path();
        if (path.filename().native().front() == '.')
            continue;
        std::error_code entry_error;
        if (it->symlink_status(entry_error).type() == fs::file_type::directory)
            entries.emplace_back(Entry::Folder, path);
        else if (markdown_file(path) && it->is_regular_file(entry_error))
            entries.emplace_back(Entry::File, path);
    }
    std::sort(entries.begin(), entries.end());
    for (const auto &[kind, path] : entries) {
        bool file = kind == Entry::File;
        bool show = !file && expanded.count(path);
        auto icon = file ? "text-x-generic-symbolic" : show ? "folder-open-symbolic" : "folder-symbolic";
        auto title = path.filename().string();
        auto button = row_button(title, depth, icon, file && dated_filename(title));
        gtk_list_box_append(GTK_LIST_BOX(files), file_row(button, path, file));
        if (path == document.path()) {
            gtk_widget_add_css_class(button, "current-file-button");
            if (scroll_to_current)
                scroll_to_file(button);
        }
        on_signal(button, "clicked", [this, target = path, file] {
            if (file) {
                open_file(target);
                return;
            }
            if (!expanded.erase(target))
                expanded.insert(target);
            refresh();
        });
        if (show)
            branch(path, depth + 1, scroll_to_current);
    }
}

void WorkspaceSidebar::refresh(bool scroll_to_current) {
    clear(files);
    if (folder.empty())
        return;
    auto name = folder.filename();
    gtk_label_set_text(GTK_LABEL(folder_label), name.empty() ? folder.c_str() : name.c_str());
    gtk_widget_set_tooltip_text(folder_button, folder.c_str());
    branch(folder, 0, scroll_to_current);
}

void WorkspaceSidebar::update_outline(const std::vector<Heading> &headings) {
    // The heading offsets can move without the labels changing. Resolve them on click.
    if (std::equal(headings.begin(), headings.end(), outline_labels.begin(), outline_labels.end(),
                   [](const Heading &h, const auto &label) {
                       return h.level == label.first && h.title == label.second;
                   }))
        return;
    clear(outline);
    outline_labels.clear();
    for (const auto &heading : headings) {
        auto button = row_button(heading.title, heading.level - 1);
        on_signal(button, "clicked", [this, index = outline_labels.size()] { jump_to_heading(index); });
        gtk_list_box_append(GTK_LIST_BOX(outline), button);
        outline_labels.emplace_back(heading.level, heading.title);
    }
}
