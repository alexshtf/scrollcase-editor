#include "file_format.hpp"
#include "filename_dialog.hpp"
#include "local_link.hpp"
#include "image_asset.hpp"
#include "recent_folders.hpp"
#include "ui_signal.hpp"
#include "window.hpp"
#include "editor.hpp"
#include "fonts.hpp"
#include "math_macro_tab.hpp"
#include <glib/gstdio.h>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <algorithm>
#include <memory>

namespace fs = std::filesystem;
static GtkWidget *icon(const char *name, const char *tip) {
    auto w = gtk_button_new_from_icon_name(name);
    gtk_widget_set_tooltip_text(w, tip);
    gtk_widget_add_css_class(w, "flat");
    gtk_accessible_update_property(GTK_ACCESSIBLE(w), GTK_ACCESSIBLE_PROPERTY_LABEL, tip, -1);
    return w;
}
static GtkWidget *scroll(GtkWidget *child) {
    auto sw = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), child);
    gtk_widget_set_vexpand(sw, true);
    return sw;
}
class Window : public std::enable_shared_from_this<Window> {
  public:
    GtkApplication *app;
    GtkWindow *window;
    Editor editor;
    FontPreferences fonts{editor};
    MathMacroTab macro_tab{editor};
    GtkNotebook *tabs;
    GtkWidget *document_label, *macro_label, *mode_switcher;
    GtkWidget *heading, *sidebar, *files, *outline, *workspace_folder_button, *counter, *mode;
    GtkWidget *searchbar, *searchentry;
    GtkPopover *recent_popover;
    GtkSourceSearchSettings *search_settings;
    GtkSourceSearchContext *search_context, *source_search;
    GtkWidget *subtitle, *zoom_label, *smaller, *larger, *write_mode, *root_name;
    fs::path path, root;
    std::set<fs::path> expanded;
    std::vector<std::pair<int, std::string>> outline_labels;
    std::string saved, etag;
    FileFormat format;
    std::shared_ptr<GCancellable> save_requests;
    bool dialog = false, closing = false;
    std::map<std::string, Callback> commands;
    std::vector<std::string> document_actions;
    explicit Window(GtkApplication *app) : app(app) {
        window = GTK_WINDOW(gtk_application_window_new(app));
        gtk_window_set_default_size(window, 1180, 810);
        gtk_widget_add_css_class(GTK_WIDGET(window), "scrollcase-window");
        auto bar = GTK_HEADER_BAR(gtk_header_bar_new());
        gtk_window_set_titlebar(window, GTK_WIDGET(bar));
        heading = gtk_label_new("Untitled");
        gtk_widget_add_css_class(heading, "title");
        gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
        auto titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        subtitle = gtk_label_new("");
        gtk_widget_add_css_class(subtitle, "document-folder-label");
        gtk_label_set_ellipsize(GTK_LABEL(subtitle), PANGO_ELLIPSIZE_START);
        gtk_box_append(GTK_BOX(titles), heading);
        gtk_box_append(GTK_BOX(titles), subtitle);
        gtk_header_bar_set_title_widget(bar, titles);
        auto brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        auto emblem = gtk_image_new_from_icon_name(g_application_get_application_id(G_APPLICATION(app)));
        gtk_image_set_pixel_size(GTK_IMAGE(emblem), 32);
        gtk_widget_set_valign(emblem, GTK_ALIGN_CENTER);
        auto name = gtk_label_new("Scrollcase");
        gtk_widget_add_css_class(name, "app-name-label");
        gtk_box_append(GTK_BOX(brand), emblem);
        gtk_box_append(GTK_BOX(brand), name);
        gtk_header_bar_pack_start(bar, brand);
        auto side = icon("sidebar-show-symbolic", "Toggle sidebar (F9)");
        gtk_header_bar_pack_start(bar, side);
        on_signal(side, "clicked", [this] { toggle_sidebar(); });
        auto open = icon("document-open-symbolic", "Open Markdown file (Ctrl+O)");
        gtk_header_bar_pack_start(bar, open);
        on_signal(open, "clicked", [this] { choose(false); });
        auto menu = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu), "open-menu-symbolic");
        gtk_header_bar_pack_end(bar, menu);
        mode = gtk_toggle_button_new();
        gtk_button_set_label(GTK_BUTTON(mode), "Source");
        gtk_widget_set_tooltip_text(mode, "Source mode (Ctrl+/)");
        mode_switcher = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        gtk_widget_add_css_class(mode_switcher, "mode-switcher");
        write_mode = gtk_toggle_button_new_with_label("Write");
        gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(mode), GTK_TOGGLE_BUTTON(write_mode));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(write_mode), true);
        gtk_box_append(GTK_BOX(mode_switcher), write_mode);
        gtk_box_append(GTK_BOX(mode_switcher), mode);
        gtk_widget_set_valign(mode_switcher, GTK_ALIGN_CENTER);
        gtk_header_bar_pack_end(bar, mode_switcher);
        on_signal(mode, "toggled", [this] {
            if (editor.source != bool(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(mode))))
                editor.toggle();
        });
        auto save = icon("document-save-symbolic", "Save (Ctrl+S)");
        gtk_header_bar_pack_end(bar, save);
        on_signal(save, "clicked", [this] { save_active(); });
        auto paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_window_set_child(window, paned);
        sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(sidebar, "sidebar-panel");
        gtk_widget_set_size_request(sidebar, 160, -1);
        gtk_paned_set_start_child(GTK_PANED(paned), sidebar);
        gtk_paned_set_resize_start_child(GTK_PANED(paned), false);
        gtk_paned_set_shrink_start_child(GTK_PANED(paned), false);
        gtk_paned_set_position(GTK_PANED(paned), 262);
        auto folder_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(folder_controls, "workspace-folder-controls");
        gtk_box_append(GTK_BOX(sidebar), folder_controls);
        workspace_folder_button = gtk_button_new();
        gtk_widget_set_hexpand(workspace_folder_button, true);
        gtk_widget_add_css_class(workspace_folder_button, "workspace-folder-button");
        auto folder_line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
        gtk_box_append(GTK_BOX(folder_line), gtk_image_new_from_icon_name("folder-open-symbolic"));
        root_name = gtk_label_new("Open Folder…");
        gtk_label_set_ellipsize(GTK_LABEL(root_name), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(root_name, true);
        gtk_label_set_xalign(GTK_LABEL(root_name), 0);
        gtk_box_append(GTK_BOX(folder_line), root_name);
        gtk_button_set_child(GTK_BUTTON(workspace_folder_button), folder_line);
        gtk_widget_set_tooltip_text(workspace_folder_button, "Choose workspace folder");
        gtk_box_append(GTK_BOX(folder_controls), workspace_folder_button);
        on_signal(workspace_folder_button, "clicked", [this] { choose(true); });
        auto recent = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(recent), "pan-down-symbolic");
        gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(recent), false);
        gtk_widget_set_tooltip_text(recent, "Recent folders");
        gtk_accessible_update_property(GTK_ACCESSIBLE(recent), GTK_ACCESSIBLE_PROPERTY_LABEL, "Recent folders", -1);
        recent_popover = GTK_POPOVER(gtk_popover_new());
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(recent), GTK_WIDGET(recent_popover));
        on_signal(GTK_WIDGET(recent_popover), "show", [this] { update_recent_folders(); });
        gtk_box_append(GTK_BOX(folder_controls), recent);
        auto stack = gtk_stack_new();
        auto sidebar_tabs = gtk_stack_switcher_new();
        gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sidebar_tabs), GTK_STACK(stack));
        gtk_widget_set_halign(sidebar_tabs, GTK_ALIGN_FILL);
        gtk_widget_add_css_class(sidebar_tabs, "sidebar-tabs");
        gtk_widget_set_margin_top(sidebar_tabs, 11);
        gtk_widget_set_margin_bottom(sidebar_tabs, 11);
        gtk_box_append(GTK_BOX(sidebar), sidebar_tabs);
        files = gtk_list_box_new();
        outline = gtk_list_box_new();
        for (auto list : {files, outline}) {
            gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
            gtk_widget_add_css_class(list, "navigation-sidebar");
        }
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
        on_signal(add, "clicked", [this] { new_file(root); });
        gtk_box_append(GTK_BOX(file_panel), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        gtk_box_append(GTK_BOX(file_panel), add);
        auto file_actions = g_simple_action_group_new();
        for (auto name : {"new", "rename", "trash"}) {
            auto action = g_simple_action_new(name, G_VARIANT_TYPE_BYTESTRING);
            g_signal_connect(action, "activate",
                             G_CALLBACK(+[](GSimpleAction *action, GVariant *arg, gpointer p) {
                                 auto self = static_cast<Window *>(p);
                                 fs::path target(g_variant_get_bytestring(arg));
                                 if (g_str_equal(g_action_get_name(G_ACTION(action)), "new"))
                                     self->new_file(target);
                                 else if (g_str_equal(g_action_get_name(G_ACTION(action)), "rename"))
                                     self->rename_file(target);
                                 else
                                     self->confirm_removal(target);
                             }),
                             this);
            g_action_map_add_action(G_ACTION_MAP(file_actions), G_ACTION(action));
            g_object_unref(action);
        }
        gtk_widget_insert_action_group(files, "files", G_ACTION_GROUP(file_actions));
        g_object_unref(file_actions);
        gtk_stack_add_titled(GTK_STACK(stack), file_panel, "files", "Files");
        gtk_stack_add_titled(GTK_STACK(stack), scroll(outline), "outline", "Outline");
        gtk_widget_set_vexpand(stack, true);
        gtk_box_append(GTK_BOX(sidebar), stack);
        auto main = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        tabs = GTK_NOTEBOOK(gtk_notebook_new());
        gtk_notebook_set_show_border(tabs, false);
        gtk_notebook_set_show_tabs(tabs, false);
        gtk_paned_set_end_child(GTK_PANED(paned), GTK_WIDGET(tabs));
        document_label = gtk_label_new("Untitled");
        gtk_label_set_ellipsize(GTK_LABEL(document_label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(document_label), 32);
        gtk_notebook_append_page(tabs, main, document_label);
        auto macro_header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        macro_label = gtk_label_new("math-macros.json");
        gtk_box_append(GTK_BOX(macro_header), macro_label);
        auto close_macros = icon("window-close-symbolic", "Close math macros tab");
        gtk_box_append(GTK_BOX(macro_header), close_macros);
        gtk_notebook_append_page(tabs, macro_tab.page, macro_header);
        gtk_widget_set_visible(macro_tab.page, false);
        on_signal(close_macros, "clicked", [this] {
            guard([this] {
                gtk_notebook_set_current_page(tabs, 0);
                gtk_widget_set_visible(macro_tab.page, false);
                gtk_notebook_set_show_tabs(tabs, false);
            }, true);
        });
        auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        searchbar = gtk_search_bar_new();
        gtk_search_bar_set_child(GTK_SEARCH_BAR(searchbar), line);
        // Finish revealing before the user starts typing. A later focus grab
        // by the bar can select and overwrite the first part of the query.
        if (auto reveal = gtk_widget_get_ancestor(line, GTK_TYPE_REVEALER))
            gtk_revealer_set_transition_duration(GTK_REVEALER(reveal), 0);
        gtk_search_bar_set_show_close_button(GTK_SEARCH_BAR(searchbar), true);
        searchentry = gtk_search_entry_new();
        gtk_box_append(GTK_BOX(line), searchentry);
        gtk_search_bar_connect_entry(GTK_SEARCH_BAR(searchbar), GTK_EDITABLE(searchentry));
        auto prev = icon("go-up-symbolic", "Previous match"), next = icon("go-down-symbolic", "Next match");
        gtk_box_append(GTK_BOX(line), prev);
        gtk_box_append(GTK_BOX(line), next);
        gtk_box_append(GTK_BOX(main), searchbar);
        gtk_box_append(GTK_BOX(main), editor.pane);
        search_settings = gtk_source_search_settings_new();
        gtk_source_search_settings_set_wrap_around(search_settings, true);
        search_context = gtk_source_search_context_new(editor.buffer, search_settings);
        source_search = gtk_source_search_context_new(editor.source_buffer(), search_settings);
        on_signal(searchentry, "changed", [this] {
            gtk_widget_remove_css_class(searchentry, "error");
            gtk_widget_set_tooltip_text(searchentry, nullptr);
            gtk_source_search_settings_set_search_text(search_settings,
                                                       gtk_editable_get_text(GTK_EDITABLE(searchentry)));
        });
        g_signal_connect_swapped(searchbar, "notify::search-mode-enabled", G_CALLBACK(+[](Window *w) {
            bool visible = gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->searchbar));
            gtk_source_search_context_set_highlight(w->search_context, visible);
            gtk_source_search_context_set_highlight(w->source_search, visible);
            if (!visible)
                gtk_widget_grab_focus(w->editor.active_view());
        }), this);
        on_signal(searchentry, "next-match", [this] { find(true); });
        on_signal(searchentry, "previous-match", [this] { find(false); });
        on_signal(searchentry, "activate", [this] { find(true); });
        on_signal(prev, "clicked", [this] { find(false); });
        on_signal(next, "clicked", [this] { find(true); });
        auto status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_add_css_class(status, "editor-status-bar");
        gtk_box_append(GTK_BOX(status), editor.languages);
        counter = gtk_label_new("0 words");
        gtk_widget_set_hexpand(counter, true);
        gtk_widget_set_halign(counter, GTK_ALIGN_END);
        gtk_box_append(GTK_BOX(status), counter);
        gtk_box_append(GTK_BOX(status), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
        auto zoom_group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        smaller = icon("zoom-out-symbolic", "Zoom out (Ctrl+−)");
        larger = icon("zoom-in-symbolic", "Zoom in (Ctrl++)");
        zoom_label = gtk_button_new_with_label("100%");
        gtk_widget_add_css_class(zoom_label, "flat");
        gtk_widget_set_tooltip_text(zoom_label, "Reset zoom (Ctrl+0)");
        for (auto w : {smaller, zoom_label, larger})
            gtk_box_append(GTK_BOX(zoom_group), w);
        gtk_box_append(GTK_BOX(status), zoom_group);
        gtk_box_append(GTK_BOX(main), status);
        auto model = g_menu_new();
        auto section = g_menu_new();
        action(section, "New", "new", "<Control>n", [this] { guard([this] { set_document({}, {}); }); });
        action(section, "Open File…", "open", "<Control>o", [this] { choose(false); });
        action(section, "Open Folder…", "folder", "<Control><Shift>o", [this] { choose(true); });
        action(section, "Save", "save", "<Control>s", [this] { save_active(); });
        action(section, "Save As…", "save-as", "<Control><Shift>s", [this] { write(true); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
        g_object_unref(section);
        auto image_menu = g_menu_new();
        action(image_menu, "Insert image asset", "insert-image-asset", nullptr,
               [this] { choose_image_asset(editor.bookmark_selection()); });
        action(image_menu, "Paste asset image", "paste-asset-image", nullptr, [this] { paste_asset_image(); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(image_menu));
        editor.add_context_menu(G_MENU_MODEL(image_menu));
        g_object_unref(image_menu);
        section = g_menu_new();
        auto edit = g_menu_new();
        action(edit, "Undo", "undo", "<Control>z", [this] { undo(false); });
        action(edit, "Redo", "redo", "<Control><Shift>z", [this] { undo(true); });
        const char *redo_keys[] = {"<Control><Shift>z", "<Control>y", nullptr};
        gtk_application_set_accels_for_action(app, "win.redo", redo_keys);
        action(edit, "Select Lines", "select-lines", "<Control>l", [this] { editor.select_lines(); });
        action(edit, "Duplicate", "duplicate", "<Control><Shift>d", [this] { editor.duplicate(); });
        action(edit, "Delete Lines", "delete-lines", "<Control><Shift>k", [this] { editor.delete_lines(); });
        action(edit, "Move Lines Up", "move-up", "<Alt>Up", [this] { editor.move_lines(false); });
        action(edit, "Move Lines Down", "move-down", "<Alt>Down", [this] { editor.move_lines(true); });
        for (auto name : {"cut", "copy", "paste"}) {
            std::string label = name;
            label[0] = g_ascii_toupper(label[0]);
            action(edit, label.c_str(), name, nullptr, [this, name] {
                auto focus = gtk_window_get_focus(window);
                if (GTK_IS_EDITABLE(focus))
                    gtk_widget_activate_action(focus, ("clipboard." + std::string(name)).c_str(), nullptr);
                else
                    g_signal_emit_by_name(active_view(), (std::string(name) + "-clipboard").c_str());
            });
        }
        action(edit, "Select All", "select-all", nullptr, [this] {
            auto focus = gtk_window_get_focus(window);
            if (GTK_IS_EDITABLE(focus))
                gtk_editable_select_region(GTK_EDITABLE(focus), 0, -1);
            else
                g_signal_emit_by_name(active_view(), "select-all", true);
        });
        g_menu_append_submenu(model, "Edit", G_MENU_MODEL(edit));
        g_object_unref(edit);
        action(section, "Next Match", "find-next", "F3", [this] { repeat_find(true); });
        action(section, "Previous Match", "find-previous", "<Shift>F3", [this] { repeat_find(false); });
        action(section, "Find…", "find", "<Control>f", [this] {
            auto query = editor.selected_text();
            if (!query.empty() && query.find('\n') == query.npos)
                gtk_editable_set_text(GTK_EDITABLE(searchentry), query.c_str());
            gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(searchbar), true);
            gtk_widget_grab_focus(searchentry);
            gtk_editable_select_region(GTK_EDITABLE(searchentry), 0, -1);
        });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
        g_object_unref(section);
        auto format = g_menu_new();
        action(format, "Bold", "bold", "<Control>b", [this] { editor.format("**", "**"); });
        action(format, "Italic", "italic", "<Control>i", [this] { editor.format("*", "*"); });
        action(format, "Inline Code", "inline-code", "<Control>e", [this] { editor.format("`", "`"); });
        action(format, "Strikethrough", "strike", nullptr, [this] { editor.format("~~", "~~"); });
        action(format, "Inline Math", "inline-math", nullptr, [this] { editor.format("$", "$"); });
        action(format, "Link", "link", "<Control>k", [this] { editor.format("[", "](url)"); });
        action(format, "Heading", "heading", "<Control>1", [this] { editor.format("# ", "", true); });
        action(format, "Quote", "quote", nullptr, [this] { editor.format("> ", "", true); });
        action(format, "Bulleted List", "bullets", nullptr, [this] { editor.format("- ", "", true); });
        action(format, "Task List", "task", nullptr, [this] { editor.format("- [ ] ", "", true); });
        action(format, "Code Block", "code", nullptr, [this] { editor.format("\n```\n", "\n```\n"); });
        action(format, "Math Block", "equation", nullptr, [this] { editor.format("\n$$\n", "\n$$\n"); });
        action(format, "Table", "table", nullptr,
               [this] { editor.format("\n| Heading | Heading |\n| --- | --- |\n| ", " | |\n"); });
        g_menu_append_submenu(model, "Format", G_MENU_MODEL(format));
        g_object_unref(format);
        document_actions = {"select-lines", "duplicate", "delete-lines", "move-up", "move-down",
                            "bold", "italic", "inline-code", "strike", "inline-math", "link", "insert-image-asset",
                            "paste-asset-image", "heading", "quote", "bullets", "task", "code", "equation", "table",
                            "expand-math-macro"};
        section = g_menu_new();
        auto macro_section = section;
        action(section, "Expand Math Macro", "expand-math-macro", nullptr, [this] { editor.expand_math_macro(); });
        action(section, "Customize Math Macros…", "customize-math-macros", nullptr, [this] { customize_macros(); });
        action(section, "Source Mode", "source", "<Control>slash", [this] {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(editor.source ? write_mode : mode), true);
        });
        action(section, "Fonts…", "fonts", nullptr, [this] { fonts.show(window); });
        action(section, "Toggle Sidebar", "sidebar", "F9", [this] { toggle_sidebar(); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
        g_object_unref(section);
        auto zoom_menu = g_menu_new();
        action(zoom_menu, "Zoom In", "zoom-in", "<Control>plus",
               [this] { zoom(editor.zoom_percent() + 10); });
        action(zoom_menu, "Zoom Out", "zoom-out", "<Control>minus",
               [this] { zoom(editor.zoom_percent() - 10); });
        action(zoom_menu, "Actual Size", "zoom-reset", "<Control>0", [this] { zoom(100); });
        const char *plus[] = {"<Control>plus", "<Control>equal", "<Control>KP_Add", nullptr};
        const char *minus[] = {"<Control>minus", "<Control>KP_Subtract", nullptr};
        gtk_application_set_accels_for_action(app, "win.zoom-in", plus);
        gtk_application_set_accels_for_action(app, "win.zoom-out", minus);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(larger), "win.zoom-in");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(smaller), "win.zoom-out");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(zoom_label), "win.zoom-reset");
        g_menu_append_submenu(model, "Zoom", G_MENU_MODEL(zoom_menu));
        g_object_unref(zoom_menu);
        gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu), G_MENU_MODEL(model));
        g_object_unref(model);
        // Tab belongs to the focused editor. A window accelerator would also intercept navigation.
        on_signal(GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(menu))), "show", [this, macro_section] {
            auto label = "Expand Math Macro (" + editor.math_macro_shortcut_label() + ")";
            g_autofree char *current = nullptr;
            g_menu_model_get_item_attribute(G_MENU_MODEL(macro_section), 0, G_MENU_ATTRIBUTE_LABEL, "s", &current);
            if (g_strcmp0(label.c_str(), current) != 0) {
                g_menu_remove(macro_section, 0);
                g_menu_insert(macro_section, 0, label.c_str(), "win.expand-math-macro");
            }
        });
        g_signal_connect_swapped(window, "notify::focus-widget", G_CALLBACK(+[](Window *w) {
            w->update_actions();
        }), this);
        g_signal_connect_swapped(tabs, "notify::page", G_CALLBACK(+[](Window *w) {
            w->update_actions();
            w->update_titles(w->dirty());
            gtk_widget_grab_focus(w->active_view());
        }), this);
        g_signal_connect_swapped(macro_tab.buffer, "modified-changed", G_CALLBACK(+[](Window *w) {
            w->update_titles(w->dirty());
        }), this);
        editor.open_link = [this](const std::string &url) {
            if (url.empty())
                return;
            if (g_str_has_prefix(url.c_str(), "https://") || g_str_has_prefix(url.c_str(), "http://") ||
                g_str_has_prefix(url.c_str(), "mailto:")) {
                auto launch = gtk_uri_launcher_new(url.c_str());
                gtk_uri_launcher_launch(launch, window, nullptr, nullptr, nullptr);
                g_object_unref(launch);
            } else if (!g_uri_peek_scheme(url.c_str())) {
                if (auto link = local_link(url)) {
                    if (link->path.empty())
                        jump_to_heading(link->fragment);
                    else if (markdown_file(link->path))
                        this->open(fs::path(editor.folder) / link->path, link->fragment);
                }
            }
        };
        editor.updated = [this](bool edited) {
            if (edited)
                update();
        };
        g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
                             auto w = static_cast<Window *>(p);
                             if (w->closing || (!w->dirty() && !w->macros_dirty()))
                                 return false;
                             w->guard([w] {
                                 w->guard([w] {
                                     w->closing = true;
                                     gtk_window_close(w->window);
                                 }, true);
                             });
                             return true;
                         }),
                         this);
        set_document({}, {});
    }
    ~Window() {
        g_object_unref(search_context);
        g_object_unref(source_search);
        g_object_unref(search_settings);
    }
    void action(GMenu *m, const char *label, const char *name, const char *key, Callback fn) {
        commands[name] = std::move(fn);
        auto a = g_simple_action_new(name, nullptr);
        g_signal_connect(a, "activate", G_CALLBACK(+[](GSimpleAction *act, GVariant *, gpointer p) {
                             auto w = static_cast<Window *>(p);
                             w->commands.at(g_action_get_name(G_ACTION(act)))();
                         }),
                         this);
        g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(a));
        g_object_unref(a);
        std::string detailed = "win." + std::string(name);
        g_menu_append(m, label, detailed.c_str());
        if (key) {
            const char *accels[] = {key, nullptr};
            gtk_application_set_accels_for_action(app, detailed.c_str(), accels);
        }
    }
    void zoom(int percent) {
        editor.set_zoom(percent);
        auto value = editor.zoom_percent();
        gtk_button_set_label(GTK_BUTTON(zoom_label), (std::to_string(value) + "%").c_str());
        gtk_widget_set_sensitive(smaller, value > 60);
        gtk_widget_set_sensitive(larger, value < 220);
    }
    void toggle_sidebar() {
        gtk_widget_set_visible(sidebar, !gtk_widget_get_visible(sidebar));
    }
    bool editing_macros() const {
        return gtk_notebook_get_current_page(tabs) == 1;
    }
    bool macros_dirty() const {
        return gtk_widget_get_visible(macro_tab.page) && macro_tab.dirty();
    }
    GtkWidget *active_view() const {
        return editing_macros() ? macro_tab.view : editor.active_view();
    }
    void update_actions() {
        bool document = !editing_macros();
        auto enable = [&](const char *name, bool enabled) {
            auto action = g_action_map_lookup_action(G_ACTION_MAP(window), name);
            g_simple_action_set_enabled(G_SIMPLE_ACTION(action), enabled);
        };
        bool edit_document = document && !GTK_IS_EDITABLE(gtk_window_get_focus(window));
        for (const auto &name : document_actions)
            enable(name.c_str(), edit_document);
        for (auto name : {"source", "save-as", "find", "find-next", "find-previous"})
            enable(name, document);
        gtk_widget_set_sensitive(mode_switcher, document);
    }
    void customize_macros() {
        if (!gtk_widget_get_visible(macro_tab.page)) {
            macro_tab.load();
            gtk_widget_set_visible(macro_tab.page, true);
            gtk_notebook_set_show_tabs(tabs, true);
        }
        gtk_notebook_set_current_page(tabs, 1);
        gtk_widget_grab_focus(macro_tab.view);
    }
    void save_active() {
        if (editing_macros())
            macro_tab.save();
        else
            write(false);
    }
    bool dirty() const {
        return gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(editor.source_buffer())) &&
               editor.text() != saved;
    }
    void error(const std::string &msg) {
        auto d = gtk_alert_dialog_new("%s", msg.c_str());
        gtk_alert_dialog_show(d, window);
        g_object_unref(d);
    }
    void guard(Callback next, bool macros = false) {
        if (dialog)
            return;
        if (!(macros ? macros_dirty() : dirty())) {
            next();
            return;
        }
        dialog = true;
        auto name = macros ? macro_tab.path.filename() : path.filename();
        auto d = gtk_alert_dialog_new("Save changes to %s?", name.empty() ? "Untitled" : name.c_str());
        const char *buttons[] = {"Cancel", "Discard", "Save", nullptr};
        gtk_alert_dialog_set_buttons(d, buttons);
        gtk_alert_dialog_set_cancel_button(d, 0);
        gtk_alert_dialog_set_default_button(d, 2);
        struct Pending {
            std::weak_ptr<Window> owner;
            Callback next;
            bool macros;
        };
        gtk_alert_dialog_choose(
            d, window, nullptr,
            +[](GObject *obj, GAsyncResult *res, gpointer data) {
                std::unique_ptr<Pending> p(static_cast<Pending *>(data));
                int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(obj), res, nullptr);
                auto w = p->owner.lock();
                if (!w)
                    return;
                w->dialog = false;
                if (choice == 1)
                    p->next();
                if (choice == 2) {
                    if (p->macros) {
                        w->customize_macros();
                        if (w->macro_tab.save())
                            p->next();
                    } else
                        w->write(false, std::move(p->next));
                }
            },
            new Pending{weak_from_this(), std::move(next), macros});
        g_object_unref(d);
    }
    enum class Picker { Document, Folder, Image, SavePng };
    void pick_path(Picker kind, const char *title, const fs::path &initial,
                   std::function<void(const fs::path &)> chosen) {
        auto d = gtk_file_dialog_new();
        gtk_file_dialog_set_title(d, title);
        if (kind == Picker::SavePng)
            gtk_file_dialog_set_initial_name(d, "image.png");
        if (kind != Picker::Folder) {
            auto filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
            auto filter = gtk_file_filter_new();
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
                auto all = gtk_file_filter_new();
                gtk_file_filter_set_name(all, "All files");
                gtk_file_filter_add_pattern(all, "*");
                g_list_store_append(filters, all);
                g_object_unref(all);
            }
            gtk_file_dialog_set_filters(d, G_LIST_MODEL(filters));
            gtk_file_dialog_set_default_filter(d, filter);
            g_object_unref(filter);
            g_object_unref(filters);
        }
        if (!initial.empty()) {
            auto base = g_file_new_for_path(initial.c_str());
            gtk_file_dialog_set_initial_folder(d, base);
            g_object_unref(base);
        }
        struct Request {
            std::weak_ptr<Window> owner;
            Picker kind;
            std::function<void(const fs::path &)> chosen;
        };
        auto cb = +[](GObject *obj, GAsyncResult *res, gpointer data) {
            std::unique_ptr<Request> rq(static_cast<Request *>(data));
            auto w = rq->owner.lock();
            if (!w)
                return;
            GError *error = nullptr;
            auto dialog = GTK_FILE_DIALOG(obj);
            GFile *file;
            if (rq->kind == Picker::Folder)
                file = gtk_file_dialog_select_folder_finish(dialog, res, &error);
            else if (rq->kind == Picker::SavePng)
                file = gtk_file_dialog_save_finish(dialog, res, &error);
            else
                file = gtk_file_dialog_open_finish(dialog, res, &error);
            if (!file) {
                if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
                    w->error(error->message);
                g_clear_error(&error);
                return;
            }
            auto path = g_file_get_path(file);
            g_object_unref(file);
            if (path)
                rq->chosen(path);
            else
                w->error("Choose a local file or folder.");
            g_free(path);
        };
        auto request = new Request{weak_from_this(), kind, std::move(chosen)};
        if (kind == Picker::Folder)
            gtk_file_dialog_select_folder(d, window, nullptr, cb, request);
        else if (kind == Picker::SavePng)
            gtk_file_dialog_save(d, window, nullptr, cb, request);
        else
            gtk_file_dialog_open(d, window, nullptr, cb, request);
        g_object_unref(d);
    }
    void choose(bool folder) {
        pick_path(folder ? Picker::Folder : Picker::Document, folder ? "Open Folder" : "Open Markdown File",
                  root, [this](const fs::path &selected) { open(selected); });
    }
    void update_recent_folders() {
        // A different window may have opened a folder since this menu was last shown.
        RecentFolders recent_folders;
        auto list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_popover_set_child(recent_popover, list);
        if (recent_folders.entries().empty())
            gtk_box_append(GTK_BOX(list), gtk_label_new("No recently opened folders"));
        for (const auto &folder : recent_folders.entries()) {
            auto display = g_filename_display_name(folder.c_str());
            auto label = gtk_label_new(display);
            gtk_label_set_xalign(GTK_LABEL(label), 0);
            gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
            gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_START);
            auto button = gtk_button_new();
            gtk_button_set_child(GTK_BUTTON(button), label);
            gtk_widget_add_css_class(button, "flat");
            gtk_widget_set_tooltip_text(button, display);
            g_free(display);
            gtk_box_append(GTK_BOX(list), button);
            on_signal(button, "clicked", [this, folder] {
                gtk_popover_popdown(recent_popover);
                std::error_code ec;
                if (fs::is_directory(folder, ec))
                    open_folder(folder);
                else
                    error("This folder is no longer available.");
            });
        }
    }
    void paste_asset_image() {
        struct Request {
            std::weak_ptr<Window> owner;
            Editor::SelectionBookmark selection;
            std::string site;
        };
        auto clipboard = gtk_widget_get_clipboard(editor.active_view());
        gdk_clipboard_read_texture_async(clipboard, nullptr,
            +[](GObject *object, GAsyncResult *res, gpointer data) {
                std::unique_ptr<Request> request(static_cast<Request *>(data));
                auto w = request->owner.lock();
                if (!w || !request->selection() || request->site != w->editor.workspace)
                    return;
                auto image = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(object), res, nullptr);
                if (image)
                    w->choose_image_asset(request->selection, {image, g_object_unref});
                else
                    w->error("Could not read an image from the clipboard.");
            }, new Request{weak_from_this(), editor.bookmark_selection(), editor.workspace});
    }
    void choose_image_asset(Editor::SelectionBookmark selection, std::shared_ptr<GdkTexture> image = {}) {
        if (editor.workspace.empty()) {
            pick_path(Picker::Folder, "Choose the Site Folder for Image Assets", {},
                      [this, selection, image](const fs::path &site) {
                          if (selection()) {
                              open(site);
                              pick_image_asset(selection, image);
                          }
                      });
        } else
            pick_image_asset(selection, image);
    }
    void pick_image_asset(Editor::SelectionBookmark selection, std::shared_ptr<GdkTexture> image) {
        fs::path site = editor.workspace;
        auto assets = site / "assets";
        std::error_code ec;
        if (image) {
            fs::create_directories(assets, ec);
            if (ec) {
                error("Could not open the assets folder. " + ec.message());
                return;
            }
        }
        auto initial = fs::is_directory(assets, ec) ? assets : site;
        pick_path(image ? Picker::SavePng : Picker::Image, image ? "Save image as PNG" : "Insert image asset", initial,
                  [this, site, selection, image](const fs::path &file) {
                      auto target = selection();
                      if (!target || site != editor.workspace)
                          return;
                      try {
                          auto markdown = image ? save_png_asset(image.get(), file, site)
                                                : import_image_asset(file, site);
                          if (image)
                              editor.refresh_asset_previews();
                          editor.replace(*target, markdown);
                          gtk_widget_grab_focus(editor.active_view());
                      } catch (const std::exception &e) {
                          error(e.what());
                      }
                  });
    }
    void jump_to_heading(const std::string &fragment) {
        if (fragment.empty())
            return;
        editor.refresh();
        int offset = heading_offset(editor.doc.headings, fragment);
        if (offset >= 0)
            editor.jump(offset);
    }
    void open_folder(const fs::path &folder) {
        root = folder.has_filename() || folder == folder.root_path() ? folder : folder.parent_path();
        RecentFolders().remember(root);
        expanded.clear();
        tree();
        update();
    }
    bool same_revision() const {
        g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
        g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE,
                                                      G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
        return info && !etag.empty() && g_strcmp0(g_file_info_get_etag(info), etag.c_str()) == 0;
    }
    void open(const fs::path &target, const std::string &fragment = {}) {
        std::error_code ec;
        auto absolute = fs::absolute(target, ec).lexically_normal();
        if (fs::is_directory(absolute, ec)) {
            open_folder(absolute);
            return;
        }
        if (absolute == path && same_revision()) {
            gtk_notebook_set_current_page(tabs, 0);
            jump_to_heading(fragment);
            return;
        }
        guard([this, absolute, fragment] {
            load_document(absolute);
            if (path == absolute)
                jump_to_heading(fragment);
        });
    }
    void new_file(const fs::path &dir) {
        if (dir.empty()) {
            pick_path(Picker::Folder, "Choose a Folder for the New File", root,
                      [this](const fs::path &folder) { new_file(folder); });
            return;
        }
        prompt_filename(window, dir, {},
                        [this](const fs::path &target) { guard([this, target] { create_file(target); }); });
    }
    void rename_file(const fs::path &original) {
        auto dismissed = [owner = weak_from_this(), document = path,
                          restore = editor.remember_selection()] {
            if (auto w = owner.lock(); w && w->path == document && restore)
                restore();
        };
        prompt_filename(
            window, original.parent_path(), original,
            [this, original](const fs::path &dest) {
                std::error_code ec;
                auto type = fs::symlink_status(original, ec).type();
                if (ec || (type != fs::file_type::regular && type != fs::file_type::symlink)) {
                    tree();
                    error(ec ? ec.message() : "This item is no longer a file.");
                    return;
                }
                // The target may be created by another process while the dialog is open.
                if (renameat2(AT_FDCWD, original.c_str(), AT_FDCWD, dest.c_str(), RENAME_NOREPLACE) != 0) {
                    auto message = std::error_code(errno, std::generic_category()).message();
                    tree();
                    error("Could not rename “" + original.filename().string() + "”. " + message);
                    return;
                }
                if (path == original)
                    path = dest;
                tree();
                update();
            },
            std::move(dismissed));
    }
    void create_file(const fs::path &target) {
        auto file = g_file_new_for_path(target.c_str());
        GError *e = nullptr;
        auto stream = g_file_create(file, G_FILE_CREATE_NONE, nullptr, &e);
        g_object_unref(file);
        if (stream) {
            g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, &e);
            g_object_unref(stream);
        }
        if (e) {
            tree();
            error(e->message);
            g_error_free(e);
            return;
        }
        load_document(target);
    }
    void confirm_removal(const fs::path &target, bool permanent = false) {
        if (dialog)
            return;
        bool unsaved = target == path && dirty();
        auto d = gtk_alert_dialog_new(permanent ? "Delete “%s” permanently?" : "Move “%s” to Trash?",
                                      target.filename().c_str());
        if (permanent)
            gtk_alert_dialog_set_detail(
                d, unsaved
                       ? "Trash is unavailable here. Deleting this file also discards its unsaved changes."
                       : "Trash is unavailable here. This deletion cannot be undone.");
        else if (unsaved)
            gtk_alert_dialog_set_detail(
                d, "This file has unsaved changes. Choose which version to move to Trash.");
        else
            gtk_alert_dialog_set_detail(d, "You can restore the file from Trash.");
        const char *buttons[] = {"Cancel",
                                 permanent ? "Delete Permanently"
                                 : unsaved ? "Discard Changes and Trash"
                                           : "Move to Trash",
                                 unsaved && !permanent ? "Save and Trash" : nullptr, nullptr};
        gtk_alert_dialog_set_buttons(d, buttons);
        gtk_alert_dialog_set_cancel_button(d, 0);
        gtk_alert_dialog_set_default_button(d, 0);
        dialog = true;
        struct Request {
            std::weak_ptr<Window> owner;
            fs::path target;
            bool permanent;
        };
        gtk_alert_dialog_choose(
            d, window, nullptr,
            +[](GObject *o, GAsyncResult *res, gpointer data) {
                std::unique_ptr<Request> request(static_cast<Request *>(data));
                auto self = request->owner.lock();
                if (!self)
                    return;
                auto target = request->target;
                self->dialog = false;
                int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(o), res, nullptr);
                auto move = [self, target, permanent = request->permanent] {
                    self->remove_file(target, permanent);
                };
                if (choice == 1)
                    move();
                else if (choice == 2 && target == self->path)
                    self->save_to(target, move);
            },
            new Request{weak_from_this(), target, permanent});
        g_object_unref(d);
    }
    void remove_file(const fs::path &target, bool permanent) {
        auto file = g_file_new_for_path(target.c_str());
        auto type = g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr);
        if (type == G_FILE_TYPE_DIRECTORY) {
            g_object_unref(file);
            tree();
            error("This item is now a folder.");
            return;
        }
        GError *e = nullptr;
        if (permanent) {
            // unlink only accepts files and links, even if the row has since
            // been replaced by an empty directory.
            if (g_unlink(target.c_str()) != 0) {
                int code = errno;
                g_set_error(&e, G_IO_ERROR, g_io_error_from_errno(code), "%s", g_strerror(code));
            }
        } else
            g_file_trash(file, nullptr, &e);
        g_object_unref(file);
        if (e) {
            if (!permanent && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
                confirm_removal(target, true);
            else {
                error(e->message);
                tree();
            }
            g_error_free(e);
        } else if (target == path)
            set_document({}, {});
        else
            tree();
    }
    void reveal(const fs::path &file) {
        auto relative = file.lexically_relative(root);
        if (root.empty() || relative.empty() || *relative.begin() == "..") {
            root = file.parent_path();
            expanded.clear();
        }
        for (auto dir = file.parent_path(); dir != root && dir.has_relative_path(); dir = dir.parent_path())
            expanded.insert(dir);
    }
    void load_document(const fs::path &absolute) {
        std::error_code ec;
        if (!fs::is_regular_file(absolute, ec)) {
            error(ec ? ec.message() : "Choose a regular text file.");
            return;
        }
        auto f = g_file_new_for_path(absolute.c_str());
        char *bytes = nullptr;
        char *tag = nullptr;
        gsize n = 0;
        GError *e = nullptr;
        bool ok = g_file_load_contents(f, nullptr, &bytes, &n, &tag, &e);
        g_object_unref(f);
        if (!ok) {
            error(e->message);
            g_error_free(e);
            return;
        }
        if (!g_utf8_validate(bytes, n, nullptr)) {
            error("This file contains binary data or invalid UTF-8.");
            g_free(bytes);
            g_free(tag);
            return;
        }
        std::string value(bytes, n);
        g_free(bytes);
        reveal(absolute);
        set_document(absolute, value);
        etag = tag ? tag : "";
        g_free(tag);
    }
    void set_document(const fs::path &name, std::string value) {
        // Another launch can replace the document while Save As is open.
        if (save_requests)
            g_cancellable_cancel(save_requests.get());
        save_requests.reset(g_cancellable_new(), g_object_unref);
        gtk_notebook_set_current_page(tabs, 0);
        path = name;
        etag.clear();
        value = format.decode(std::move(value));
        saved = value;
        editor.load(value, (path.empty() ? root : path.parent_path()).string());
        tree(!path.empty());
        update();
        gtk_widget_grab_focus(editor.active_view());
    }
    void write(bool as, Callback done = {}) {
        if (!as && !path.empty()) {
            save_to(path, std::move(done));
            return;
        }
        auto d = gtk_file_dialog_new();
        gtk_file_dialog_set_initial_name(d, path.empty() ? "Untitled.md" : path.filename().c_str());
        if (!root.empty()) {
            auto f = g_file_new_for_path(root.c_str());
            gtk_file_dialog_set_initial_folder(d, f);
            g_object_unref(f);
        }
        struct Save {
            std::weak_ptr<Window> owner;
            std::shared_ptr<GCancellable> cancellable;
            Callback done;
        };
        gtk_file_dialog_save(
            d, window, save_requests.get(),
            +[](GObject *o, GAsyncResult *r, gpointer p) {
                std::unique_ptr<Save> s(static_cast<Save *>(p));
                g_autoptr(GFile) f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(o), r, nullptr);
                auto w = s->owner.lock();
                if (!w || !f || g_cancellable_is_cancelled(s->cancellable.get()))
                    return;
                g_autofree char *dest = g_file_get_path(f);
                if (dest)
                    w->save_to(dest, std::move(s->done));
            },
            new Save{weak_from_this(), save_requests, std::move(done)});
        g_object_unref(d);
    }
    void save_to(const fs::path &dest, Callback done) {
        auto raw = editor.text();
        auto bytes = format.encode(raw, saved);
        // GIO can create a missing file even when given the original ETag.
        std::error_code ec;
        if (dest == path && !fs::is_regular_file(dest, ec)) {
            error("The original file is no longer available at “" + dest.string() +
                  "”. Use Save As to save your changes to a new file.");
            return;
        }
        auto f = g_file_new_for_path(dest.c_str());
        char *tag = nullptr;
        GError *e = nullptr;
        bool ok = g_file_replace_contents(f, bytes.data(), bytes.size(),
                                          dest == path && !etag.empty() ? etag.c_str() : nullptr, false,
                                          G_FILE_CREATE_NONE, &tag, nullptr, &e);
        g_object_unref(f);
        if (!ok) {
            error(e->message);
            g_error_free(e);
            return;
        }
        etag = tag ? tag : "";
        g_free(tag);
        bool changed_path = path != dest;
        path = dest;
        format.saved(bytes);
        saved = raw;
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(editor.source_buffer()), false);
        if (changed_path)
            reveal(path);
        tree(changed_path);
        update();
        if (done)
            done();
    }
    void undo(bool redo) {
        auto focus = gtk_window_get_focus(window);
        if (GTK_IS_EDITABLE(focus))
            gtk_widget_activate_action(focus, redo ? "text.redo" : "text.undo", nullptr);
        else if (editing_macros()) {
            if (redo)
                gtk_text_buffer_redo(macro_tab.buffer);
            else
                gtk_text_buffer_undo(macro_tab.buffer);
        } else
            editor.undo(redo);
    }
    void repeat_find(bool forward) {
        gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(searchbar), true);
        if (*gtk_editable_get_text(GTK_EDITABLE(searchentry)))
            find(forward);
        else
            gtk_widget_grab_focus(searchentry);
    }
    void find(bool forward) {
        bool found = editor.find(source_search, forward);
        if (found || !*gtk_editable_get_text(GTK_EDITABLE(searchentry))) {
            gtk_widget_remove_css_class(searchentry, "error");
            gtk_widget_set_tooltip_text(searchentry, nullptr);
        } else {
            gtk_widget_add_css_class(searchentry, "error");
            gtk_widget_set_tooltip_text(searchentry, "No matches");
            gtk_accessible_announce(GTK_ACCESSIBLE(searchentry), "No matches",
                                    GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
        }
    }
    void clear(GtkWidget *list) {
        // Clear focus while the row still has parents. Otherwise its viewport
        // can keep focus-within and scroll to controls elsewhere in the window.
        auto focus = gtk_window_get_focus(window);
        if (focus && gtk_widget_is_ancestor(focus, list))
            gtk_window_set_focus(window, nullptr);
        gtk_list_box_remove_all(GTK_LIST_BOX(list));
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
                auto model = g_menu_new();
                auto add = [&](const char *label, const char *action, const fs::path &path) {
                    auto entry = g_menu_item_new(label, nullptr);
                    g_menu_item_set_action_and_target_value(entry, action,
                                                            g_variant_new_bytestring(path.c_str()));
                    g_menu_append_item(model, entry);
                    g_object_unref(entry);
                };
                add("New File Here…", "files.new", item.file ? item.target.parent_path() : item.target);
                if (item.file) {
                    add("Rename…", "files.rename", item.target);
                    add("Move to Trash…", "files.trash", item.target);
                }
                gtk_menu_button_set_menu_model(button, G_MENU_MODEL(model));
                g_object_unref(model);
            },
            new Item{target, file}, +[](gpointer p) { delete static_cast<Item *>(p); });
        return GTK_WIDGET(menu);
    }
    GtkWidget *row(GtkWidget *list, const std::string &title, const char *symbol, int depth, bool selected,
                   Callback fn, GtkWidget *menu = nullptr) {
        auto button = gtk_button_new();
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_add_css_class(button, "sidebar-item-button");
        if (selected)
            gtk_widget_add_css_class(button, "current-file-button");
        auto box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
        gtk_widget_set_margin_start(box, depth * 13);
        if (symbol)
            gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(symbol));
        bool dated =
            symbol && std::string_view(symbol) == "text-x-generic-symbolic" && dated_filename(title);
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
        if (menu) {
            auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_add_css_class(line, "file-browser-row");
            gtk_widget_set_hexpand(button, true);
            gtk_box_append(GTK_BOX(line), button);
            gtk_box_append(GTK_BOX(line), menu);
            gtk_list_box_append(GTK_LIST_BOX(list), line);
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
        } else
            gtk_list_box_append(GTK_LIST_BOX(list), button);
        on_signal(button, "clicked", std::move(fn));
        return button;
    }
    static void scroll_to_file(GtkWidget *button) {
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
    void branch(const fs::path &dir, int depth, bool scroll_to_current) {
        std::error_code ec;
        std::vector<std::pair<bool, fs::path>> entries;
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            auto p = it->path();
            if (p.filename().string().front() == '.')
                continue;
            std::error_code entry_error;
            auto type = it->symlink_status(entry_error).type();
            bool directory = type == fs::file_type::directory;
            if (directory || (markdown_file(p) && it->is_regular_file(entry_error)))
                entries.emplace_back(!directory, p);
        }
        std::sort(entries.begin(), entries.end());
        for (auto &[file, p] : entries) {
            bool show = expanded.count(p);
            auto button = row(
                files, p.filename().string(),
                file   ? "text-x-generic-symbolic"
                : show ? "folder-open-symbolic"
                       : "folder-symbolic",
                depth, p == path,
                [this, p, file] {
                    if (file)
                        open(p);
                    else {
                        if (!expanded.erase(p))
                            expanded.insert(p);
                        tree();
                    }
                },
                file_menu(p, file));
            if (scroll_to_current && p == path)
                scroll_to_file(button);
            if (file) {
                auto keys = gtk_shortcut_controller_new();
                gtk_shortcut_controller_add_shortcut(
                    GTK_SHORTCUT_CONTROLLER(keys),
                    gtk_shortcut_new_with_arguments(gtk_keyval_trigger_new(GDK_KEY_F2, GdkModifierType(0)),
                                                    gtk_named_action_new("files.rename"), "^ay",
                                                    p.c_str()));
                gtk_widget_add_controller(gtk_widget_get_parent(button), keys);
            } else if (show)
                branch(p, depth + 1, scroll_to_current);
        }
    }
    void tree(bool scroll_to_current = false) {
        auto folder = path.empty() ? root : path.parent_path();
        editor.set_location(folder.string(), site_root(folder, root).string());
        clear(files);
        if (root.empty())
            return;
        auto name = root.filename();
        gtk_label_set_text(GTK_LABEL(root_name), name.empty() ? root.c_str() : name.c_str());
        gtk_widget_set_tooltip_text(workspace_folder_button, root.c_str());
        branch(root, 0, scroll_to_current);
    }
    void update_titles(bool document_dirty) {
        std::string title = path.empty() ? "Untitled" : path.filename().string();
        if (document_dirty)
            title += " •";
        gtk_label_set_text(GTK_LABEL(document_label), title.c_str());
        std::string macro_title = "math-macros.json";
        if (macros_dirty())
            macro_title += " •";
        gtk_label_set_text(GTK_LABEL(macro_label), macro_title.c_str());
        std::string location = path.empty() ? std::string() : path.parent_path().filename().string();
        if (!root.empty() && path.parent_path() != root) {
            auto rel = path.parent_path().lexically_relative(root);
            if (!path.empty() && !rel.empty() && *rel.begin() != "..")
                location = root.filename().string() + "  /  " + rel.string();
        }
        if (editing_macros()) {
            title = macro_title;
            location = macro_tab.path.parent_path().string();
        }
        gtk_label_set_text(GTK_LABEL(heading), title.c_str());
        gtk_label_set_text(GTK_LABEL(subtitle), location.c_str());
        gtk_widget_set_visible(subtitle, !location.empty());
        gtk_window_set_title(window, (title + " — Scrollcase").c_str());
    }
    void update() {
        auto text = editor.text();
        update_titles(gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(editor.source_buffer())) && text != saved);
        int words = 0;
        bool space = true;
        for (auto p = text.c_str(); *p; p = g_utf8_next_char(p)) {
            bool next = g_unichar_isspace(g_utf8_get_char(p));
            if (space && !next)
                ++words;
            space = next;
        }
        gtk_label_set_text(GTK_LABEL(counter),
                           (std::to_string(words) + (words == 1 ? " word" : " words")).c_str());
        std::vector<std::pair<int, std::string>> labels;
        for (auto &h : editor.doc.headings)
            labels.emplace_back(h.level, h.title);
        if (labels != outline_labels) {
            outline_labels = std::move(labels);
            clear(outline);
            for (size_t i = 0; i < outline_labels.size(); ++i) {
                auto &h = outline_labels[i];
                row(outline, h.second, nullptr, h.first - 1, false, [this, i] {
                    if (i < editor.doc.headings.size()) {
                        gtk_notebook_set_current_page(tabs, 0);
                        editor.jump(editor.doc.headings[i].offset);
                    }
                });
            }
        }
    }
};
static Window *present_editor(GtkApplication *app, const fs::path &document = {}, bool multiple = false) {
    using Owner = std::shared_ptr<Window>;
    Window *candidate = nullptr;
    for (auto item = gtk_application_get_windows(app); item; item = item->next) {
        auto owner = static_cast<Owner *>(g_object_get_data(G_OBJECT(item->data), "editor-window"));
        if (!owner)
            continue;
        auto w = owner->get();
        if (!document.empty() && w->path == document) {
            candidate = w;
            break;
        }
        // A batch may reuse a blank window, but never replace a file opened earlier in the batch.
        if (!candidate && (!multiple || (w->path.empty() && !w->dirty())))
            candidate = w;
    }
    if (candidate) {
        gtk_window_present(candidate->window);
        return candidate;
    }
    auto w = std::make_shared<Window>(app);
    g_object_set_data_full(
        G_OBJECT(w->window), "editor-window", new Owner(w),
        +[](gpointer p) { delete static_cast<Owner *>(p); });
    gtk_window_present(w->window);
    return w.get();
}
static void open_files(GtkApplication *app, GFile **files, int count) {
    fs::path folder;
    std::vector<fs::path> documents;
    for (int i = 0; i < count; ++i) {
        g_autofree char *path = g_file_get_path(files[i]);
        if (!path)
            continue;
        std::error_code ec;
        if (fs::is_directory(path, ec))
            folder = path;
        else
            documents.emplace_back(path);
    }
    if (documents.empty()) {
        auto window = present_editor(app);
        if (!folder.empty())
            window->open_folder(folder);
    }
    for (const auto &document : documents) {
        auto window = present_editor(app, document, documents.size() > 1);
        if (!folder.empty())
            window->open_folder(folder);
        window->open(document);
    }
}
void connect_editor_window(GtkApplication *app) {
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication *a, gpointer) { present_editor(a); }),
                     nullptr);
    g_signal_connect(app, "open",
                     G_CALLBACK(+[](GtkApplication *a, GFile **files, int n, const char *, gpointer) {
                         open_files(a, files, n);
                     }),
                     nullptr);
}
