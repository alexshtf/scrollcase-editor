#include "editor.hpp"
#include "fonts.hpp"
#include <glib/gstdio.h>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <set>
#include <algorithm>
#include <memory>

namespace fs = std::filesystem;
using Callback = std::function<void()>;
static void run_once(GtkWidget *object, const char *signal, Callback fn) {
    g_signal_connect_data(
        object, signal, G_CALLBACK(+[](GtkWidget *, gpointer p) { (*static_cast<Callback *>(p))(); }),
        new Callback(std::move(fn)), +[](gpointer p, GClosure *) { delete static_cast<Callback *>(p); },
        G_CONNECT_DEFAULT);
}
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
static bool markdown_file(const fs::path &p) {
    auto ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), g_ascii_tolower);
    return ext == ".md" || ext == ".markdown" || ext == ".mdown" || ext == ".mkd" || ext == ".txt";
}
class Window {
  public:
    GtkApplication *app;
    GtkWindow *window;
    Editor editor;
    FontPreferences fonts{editor};
    GtkWidget *heading, *sidebar, *files, *outline, *root_label, *counter, *mode, *searchbar, *searchentry;
    GtkSourceSearchSettings *search_settings;
    GtkSourceSearchContext *search_context, *source_search;
    GtkWidget *subtitle, *zoom_label, *smaller, *larger, *write_mode, *root_name;
    fs::path path, root;
    std::set<fs::path> expanded;
    std::vector<std::pair<int, std::string>> outline_labels;
    std::string saved, etag;
    bool bom = false, crlf = false, dialog = false, closing = false;
    std::map<std::string, Callback> commands;
    explicit Window(GtkApplication *app) : app(app) {
        window = GTK_WINDOW(gtk_application_window_new(app));
        gtk_window_set_default_size(window, 1180, 810);
        gtk_widget_add_css_class(GTK_WIDGET(window), "folio");
        auto bar = GTK_HEADER_BAR(gtk_header_bar_new());
        gtk_window_set_titlebar(window, GTK_WIDGET(bar));
        heading = gtk_label_new("Untitled");
        gtk_widget_add_css_class(heading, "title");
        gtk_label_set_ellipsize(GTK_LABEL(heading), PANGO_ELLIPSIZE_MIDDLE);
        auto titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        subtitle = gtk_label_new("");
        gtk_widget_add_css_class(subtitle, "breadcrumb");
        gtk_label_set_ellipsize(GTK_LABEL(subtitle), PANGO_ELLIPSIZE_START);
        gtk_box_append(GTK_BOX(titles), heading);
        gtk_box_append(GTK_BOX(titles), subtitle);
        gtk_header_bar_set_title_widget(bar, titles);
        auto brand = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        auto emblem = gtk_image_new_from_icon_name("document-edit-symbolic");
        gtk_widget_add_css_class(emblem, "emblem");
        gtk_widget_set_valign(emblem, GTK_ALIGN_CENTER);
        auto name = gtk_label_new("Folio");
        gtk_widget_add_css_class(name, "brand");
        gtk_box_append(GTK_BOX(brand), emblem);
        gtk_box_append(GTK_BOX(brand), name);
        gtk_header_bar_pack_start(bar, brand);
        auto side = icon("sidebar-show-symbolic", "Toggle sidebar (F9)");
        gtk_header_bar_pack_start(bar, side);
        run_once(side, "clicked", [this] { toggle_sidebar(); });
        auto open = icon("document-open-symbolic", "Open Markdown file (Ctrl+O)");
        gtk_header_bar_pack_start(bar, open);
        run_once(open, "clicked", [this] { choose(false); });
        auto menu = gtk_menu_button_new();
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu), "open-menu-symbolic");
        gtk_header_bar_pack_end(bar, menu);
        mode = gtk_toggle_button_new();
        gtk_button_set_label(GTK_BUTTON(mode), "Source");
        gtk_widget_set_tooltip_text(mode, "Source mode (Ctrl+/)");
        auto modes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        gtk_widget_add_css_class(modes, "segments");
        write_mode = gtk_toggle_button_new_with_label("Write");
        gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(mode), GTK_TOGGLE_BUTTON(write_mode));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(write_mode), true);
        gtk_box_append(GTK_BOX(modes), write_mode);
        gtk_box_append(GTK_BOX(modes), mode);
        gtk_widget_set_valign(modes, GTK_ALIGN_CENTER);
        gtk_header_bar_pack_end(bar, modes);
        run_once(mode, "toggled", [this] {
            if (editor.source != bool(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(mode))))
                editor.toggle();
        });
        auto save = icon("document-save-symbolic", "Save (Ctrl+S)");
        gtk_header_bar_pack_end(bar, save);
        run_once(save, "clicked", [this] { write(false); });
        auto paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_window_set_child(window, paned);
        sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(sidebar, "sidebar-panel");
        gtk_widget_set_size_request(sidebar, 160, -1);
        gtk_paned_set_start_child(GTK_PANED(paned), sidebar);
        gtk_paned_set_resize_start_child(GTK_PANED(paned), false);
        gtk_paned_set_shrink_start_child(GTK_PANED(paned), false);
        gtk_paned_set_position(GTK_PANED(paned), 262);
        root_label = gtk_button_new();
        gtk_widget_add_css_class(root_label, "folder-picker");
        auto folder_line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
        gtk_box_append(GTK_BOX(folder_line), gtk_image_new_from_icon_name("folder-open-symbolic"));
        root_name = gtk_label_new("Open Folder…");
        gtk_label_set_ellipsize(GTK_LABEL(root_name), PANGO_ELLIPSIZE_MIDDLE);
        gtk_widget_set_hexpand(root_name, true);
        gtk_label_set_xalign(GTK_LABEL(root_name), 0);
        gtk_box_append(GTK_BOX(folder_line), root_name);
        gtk_box_append(GTK_BOX(folder_line), gtk_image_new_from_icon_name("pan-down-symbolic"));
        gtk_button_set_child(GTK_BUTTON(root_label), folder_line);
        gtk_widget_set_tooltip_text(root_label, "Choose workspace folder");
        gtk_box_append(GTK_BOX(sidebar), root_label);
        run_once(root_label, "clicked", [this] { choose(true); });
        auto stack = gtk_stack_new();
        auto switcher = gtk_stack_switcher_new();
        gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(stack));
        gtk_widget_set_halign(switcher, GTK_ALIGN_FILL);
        gtk_widget_add_css_class(switcher, "rail-tabs");
        gtk_widget_set_margin_top(switcher, 11);
        gtk_widget_set_margin_bottom(switcher, 11);
        gtk_box_append(GTK_BOX(sidebar), switcher);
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
        gtk_widget_add_css_class(add, "new-file");
        gtk_widget_set_tooltip_text(add, "Create a file in the workspace folder");
        run_once(add, "clicked", [this] { new_file(root); });
        gtk_box_append(GTK_BOX(file_panel), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        gtk_box_append(GTK_BOX(file_panel), add);
        auto file_actions = g_simple_action_group_new();
        for (auto name : {"new", "trash"}) {
            auto action = g_simple_action_new(name, G_VARIANT_TYPE_BYTESTRING);
            g_signal_connect(action, "activate",
                             G_CALLBACK(+[](GSimpleAction *action, GVariant *arg, gpointer p) {
                                 auto self = static_cast<Window *>(p);
                                 fs::path target(g_variant_get_bytestring(arg));
                                 if (g_str_equal(g_action_get_name(G_ACTION(action)), "new"))
                                     self->new_file(target);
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
        gtk_paned_set_end_child(GTK_PANED(paned), main);
        auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        searchbar = gtk_search_bar_new();
        gtk_search_bar_set_child(GTK_SEARCH_BAR(searchbar), line);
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
        run_once(searchentry, "search-changed", [this] {
            gtk_source_search_settings_set_search_text(search_settings,
                                                       gtk_editable_get_text(GTK_EDITABLE(searchentry)));
        });
        run_once(searchentry, "activate", [this] { find(true); });
        run_once(prev, "clicked", [this] { find(false); });
        run_once(next, "clicked", [this] { find(true); });
        auto status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_add_css_class(status, "statusbar");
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
        action(section, "Save", "save", "<Control>s", [this] { write(false); });
        action(section, "Save As…", "save-as", "<Control><Shift>s", [this] { write(true); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
        g_object_unref(section);
        section = g_menu_new();
        action(section, "Undo", "undo", "<Control>z", [this] { editor.undo(false); });
        action(section, "Redo", "redo", "<Control><Shift>z", [this] { editor.undo(true); });
        action(section, "Find…", "find", "<Control>f", [this] {
            gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(searchbar), true);
            gtk_widget_grab_focus(searchentry);
        });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
        g_object_unref(section);
        auto format = g_menu_new();
        action(format, "Bold", "bold", "<Control>b", [this] { editor.format("**", "**"); });
        action(format, "Italic", "italic", "<Control>i", [this] { editor.format("*", "*"); });
        action(format, "Inline Code", "inline-code", "<Control>e", [this] { editor.format("`", "`"); });
        action(format, "Link", "link", "<Control>k", [this] { editor.format("[", "](url)"); });
        action(format, "Heading", "heading", "<Control>1", [this] { editor.format("# ", "", true); });
        action(format, "Quote", "quote", nullptr, [this] { editor.format("> ", "", true); });
        action(format, "Task List", "task", nullptr, [this] { editor.format("- [ ] ", "", true); });
        action(format, "Code Block", "code", nullptr, [this] { editor.format("\n```\n", "\n```\n"); });
        action(format, "Math Block", "equation", nullptr, [this] { editor.format("\n$$\n", "\n$$\n"); });
        action(format, "Table", "table", nullptr,
               [this] { editor.format("\n| Heading | Heading |\n| --- | --- |\n| ", " | |\n"); });
        g_menu_append_submenu(model, "Format", G_MENU_MODEL(format));
        g_object_unref(format);
        section = g_menu_new();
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
        editor.open_link = [this](const std::string &url) {
            if (url.empty())
                return;
            if (url.front() == '#') {
                for (auto &h : editor.doc.headings) {
                    std::string slug;
                    for (unsigned char c : h.title)
                        if (c == ' ')
                            slug += '-';
                        else if (g_ascii_isalnum(c) || c == '-' || c == '_' || c >= 128)
                            slug += g_ascii_tolower(c);
                    if (slug == url.substr(1)) {
                        editor.jump(h.offset);
                        break;
                    }
                }
            } else if (g_str_has_prefix(url.c_str(), "https://") ||
                       g_str_has_prefix(url.c_str(), "http://") ||
                       g_str_has_prefix(url.c_str(), "mailto:")) {
                auto launch = gtk_uri_launcher_new(url.c_str());
                gtk_uri_launcher_launch(launch, window, nullptr, nullptr, nullptr);
                g_object_unref(launch);
            } else if (!g_uri_peek_scheme(url.c_str())) {
                char *decoded = g_uri_unescape_string(url.c_str(), nullptr);
                if (decoded) {
                    auto target = fs::path(editor.folder) / decoded;
                    if (markdown_file(target))
                        this->open(target);
                    g_free(decoded);
                }
            }
        };
        editor.updated = [this](bool edited) {
            if (edited)
                update();
        };
        g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer p) -> gboolean {
                             auto w = static_cast<Window *>(p);
                             if (w->closing || !w->dirty())
                                 return false;
                             w->guard([w] {
                                 w->closing = true;
                                 gtk_window_close(w->window);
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
    bool dirty() const {
        return gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(editor.source_buffer())) &&
               editor.text() != saved;
    }
    void error(const std::string &msg) {
        auto d = gtk_alert_dialog_new("%s", msg.c_str());
        gtk_alert_dialog_show(d, window);
        g_object_unref(d);
    }
    void guard(Callback next) {
        if (dialog)
            return;
        if (!dirty()) {
            next();
            return;
        }
        dialog = true;
        auto d = gtk_alert_dialog_new("Save changes to %s?",
                                      path.empty() ? "Untitled" : path.filename().c_str());
        const char *buttons[] = {"Cancel", "Discard", "Save", nullptr};
        gtk_alert_dialog_set_buttons(d, buttons);
        gtk_alert_dialog_set_cancel_button(d, 0);
        gtk_alert_dialog_set_default_button(d, 2);
        struct Pending {
            Window *w;
            Callback next;
        };
        gtk_alert_dialog_choose(
            d, window, nullptr,
            +[](GObject *obj, GAsyncResult *res, gpointer data) {
                std::unique_ptr<Pending> p(static_cast<Pending *>(data));
                int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(obj), res, nullptr);
                p->w->dialog = false;
                if (choice == 1)
                    p->next();
                if (choice == 2)
                    p->w->write(false, std::move(p->next));
            },
            new Pending{this, std::move(next)});
        g_object_unref(d);
    }
    void choose(bool folder, bool for_new_file = false) {
        auto d = gtk_file_dialog_new();
        gtk_file_dialog_set_title(d, for_new_file ? "Choose a Folder for the New File"
                                     : folder     ? "Open Folder"
                                                  : "Open Markdown File");
        if (!root.empty()) {
            auto base = g_file_new_for_path(root.c_str());
            gtk_file_dialog_set_initial_folder(d, base);
            g_object_unref(base);
        }
        struct Request {
            Window *w;
            bool folder, for_new_file;
        };
        auto cb = +[](GObject *obj, GAsyncResult *res, gpointer data) {
            std::unique_ptr<Request> rq(static_cast<Request *>(data));
            auto file = rq->folder
                            ? gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(obj), res, nullptr)
                            : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(obj), res, nullptr);
            if (!file)
                return;
            auto path = g_file_get_path(file);
            g_object_unref(file);
            if (path) {
                if (rq->for_new_file)
                    rq->w->new_file(path);
                else
                    rq->w->open(path);
                g_free(path);
            }
        };
        if (folder)
            gtk_file_dialog_select_folder(d, window, nullptr, cb, new Request{this, true, for_new_file});
        else
            gtk_file_dialog_open(d, window, nullptr, cb, new Request{this, false, false});
        g_object_unref(d);
    }
    void open(const fs::path &target) {
        std::error_code ec;
        auto absolute = fs::absolute(target, ec).lexically_normal();
        if (fs::is_directory(absolute, ec)) {
            root = absolute;
            expanded.clear();
            tree();
            return;
        }
        if (absolute == path)
            return;
        guard([this, absolute] { load_document(absolute); });
    }
    void new_file(const fs::path &dir) {
        if (dir.empty()) {
            choose(true, true);
            return;
        }
        auto prompt = GTK_WINDOW(gtk_window_new());
        gtk_window_set_title(prompt, "New File");
        gtk_window_set_transient_for(prompt, window);
        gtk_window_set_destroy_with_parent(prompt, true);
        gtk_window_set_modal(prompt, true);
        gtk_window_set_resizable(prompt, false);
        auto bar = GTK_HEADER_BAR(gtk_header_bar_new());
        gtk_header_bar_set_show_title_buttons(bar, false);
        gtk_window_set_titlebar(prompt, GTK_WIDGET(bar));
        auto cancel = gtk_button_new_with_label("Cancel");
        auto create = gtk_button_new_with_label("Create");
        gtk_widget_add_css_class(create, "suggested-action");
        gtk_header_bar_pack_start(bar, cancel);
        gtk_header_bar_pack_end(bar, create);
        auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_add_css_class(box, "filename-form");
        gtk_window_set_child(prompt, box);
        auto location = gtk_label_new(dir.c_str());
        gtk_label_set_xalign(GTK_LABEL(location), 0);
        gtk_label_set_max_width_chars(GTK_LABEL(location), 46);
        gtk_label_set_ellipsize(GTK_LABEL(location), PANGO_ELLIPSIZE_START);
        gtk_widget_set_tooltip_text(location, dir.c_str());
        gtk_box_append(GTK_BOX(box), location);
        auto entry = gtk_entry_new();
        gtk_accessible_update_property(GTK_ACCESSIBLE(entry), GTK_ACCESSIBLE_PROPERTY_LABEL, "File name",
                                       -1);
        gtk_editable_set_text(GTK_EDITABLE(entry), "Untitled.md");
        gtk_entry_set_activates_default(GTK_ENTRY(entry), true);
        gtk_box_append(GTK_BOX(box), entry);
        auto message = gtk_label_new(nullptr);
        gtk_widget_add_css_class(message, "error");
        gtk_label_set_xalign(GTK_LABEL(message), 0);
        gtk_widget_set_visible(message, false);
        gtk_box_append(GTK_BOX(box), message);
        run_once(cancel, "clicked", [prompt] { gtk_window_destroy(prompt); });
        run_once(create, "clicked", [this, prompt, entry, message, dir] {
            fs::path name(gtk_editable_get_text(GTK_EDITABLE(entry)));
            auto invalid = [&](const char *why) {
                gtk_label_set_text(GTK_LABEL(message), why);
                gtk_widget_set_visible(message, true);
                gtk_widget_grab_focus(entry);
            };
            if (name.empty() || name.has_parent_path() || name.native().front() == '.' ||
                name.native().find_first_not_of(" \t") == std::string::npos)
                return invalid("Enter a visible file name in this folder.");
            if (!name.has_extension())
                name += ".md";
            if (!markdown_file(name))
                return invalid("Use .md, .markdown, .mdown, .mkd, or .txt.");
            auto target = dir / name;
            if (g_file_test(target.c_str(), G_FILE_TEST_EXISTS) ||
                g_file_test(target.c_str(), G_FILE_TEST_IS_SYMLINK))
                return invalid("A file or folder with that name already exists.");
            auto self = this;
            gtk_window_destroy(prompt);
            self->guard([self, target] { self->create_file(target); });
        });
        auto esc = gtk_shortcut_controller_new();
        gtk_shortcut_controller_add_shortcut(
            GTK_SHORTCUT_CONTROLLER(esc),
            gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, GdkModifierType(0)),
                             gtk_named_action_new("window.close")));
        gtk_widget_add_controller(GTK_WIDGET(prompt), esc);
        gtk_window_set_default_widget(prompt, create);
        gtk_window_set_focus(prompt, entry);
        gtk_window_present(prompt);
        gtk_editable_select_region(GTK_EDITABLE(entry), 0, 8);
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
            Window *self;
            fs::path target;
            bool permanent;
        };
        gtk_alert_dialog_choose(
            d, window, nullptr,
            +[](GObject *o, GAsyncResult *res, gpointer data) {
                std::unique_ptr<Request> request(static_cast<Request *>(data));
                auto self = request->self;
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
            new Request{this, target, permanent});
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
    void load_document(const fs::path &absolute) {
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
        if (root.empty() || absolute.lexically_relative(root).empty() ||
            *absolute.lexically_relative(root).begin() == "..")
            root = absolute.parent_path();
        for (auto dir = absolute.parent_path(); dir != root && !dir.empty() && dir != dir.root_path();
             dir = dir.parent_path())
            expanded.insert(dir);
        set_document(absolute, value);
        etag = tag ? tag : "";
        g_free(tag);
    }
    void set_document(const fs::path &name, std::string value) {
        path = name;
        etag.clear();
        bom = value.compare(0, 3, "\xef\xbb\xbf") == 0;
        if (bom)
            value.erase(0, 3);
        crlf = value.find("\r\n") != value.npos;
        if (crlf) {
            std::string normalized;
            normalized.reserve(value.size());
            for (size_t i = 0; i < value.size(); ++i)
                if (value[i] != '\r' || i + 1 >= value.size() || value[i + 1] != '\n')
                    normalized += value[i];
            value.swap(normalized);
        }
        saved = value;
        editor.load(value, (path.empty() ? root : path.parent_path()).string());
        tree();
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
            Window *w;
            Callback done;
        };
        gtk_file_dialog_save(
            d, window, nullptr,
            +[](GObject *o, GAsyncResult *r, gpointer p) {
                std::unique_ptr<Save> s(static_cast<Save *>(p));
                auto f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(o), r, nullptr);
                if (!f)
                    return;
                auto dest = g_file_get_path(f);
                g_object_unref(f);
                if (dest) {
                    s->w->save_to(dest, std::move(s->done));
                    g_free(dest);
                }
            },
            new Save{this, std::move(done)});
        g_object_unref(d);
    }
    void save_to(const fs::path &dest, Callback done) {
        auto raw = editor.text();
        std::string bytes = bom ? "\xef\xbb\xbf" : "";
        if (crlf) {
            for (char c : raw) {
                if (c == '\n')
                    bytes += '\r';
                bytes += c;
            }
        } else
            bytes += raw;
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
        path = dest;
        saved = raw;
        gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(editor.source_buffer()), false);
        if (root.empty())
            root = path.parent_path();
        editor.folder = path.parent_path().string();
        tree();
        update();
        if (done)
            done();
    }
    void find(bool forward) {
        GtkTextIter a, b;
        auto tb = editor.active_buffer();
        auto context = editor.source ? source_search : search_context;
        if (!gtk_text_buffer_get_selection_bounds(tb, &a, &b)) {
            gtk_text_buffer_get_iter_at_mark(tb, &a, gtk_text_buffer_get_insert(tb));
            b = a;
        }
        GtkTextIter start, end;
        bool found = forward ? gtk_source_search_context_forward(context, &b, &start, &end, nullptr)
                             : gtk_source_search_context_backward(context, &a, &start, &end, nullptr);
        if (found) {
            gtk_text_buffer_select_range(tb, &end, &start);
            gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor.active_view()), &start, .1, false, 0, 0);
        }
    }
    void clear(GtkWidget *list) {
        gtk_list_box_remove_all(GTK_LIST_BOX(list));
    }
    GtkWidget *file_menu(const fs::path &target, bool file) {
        auto menu = GTK_MENU_BUTTON(gtk_menu_button_new());
        gtk_menu_button_set_icon_name(menu, "view-more-symbolic");
        gtk_menu_button_set_has_frame(menu, false);
        gtk_widget_add_css_class(GTK_WIDGET(menu), "file-actions");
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
                if (item.file)
                    add("Move to Trash…", "files.trash", item.target);
                gtk_menu_button_set_menu_model(button, G_MENU_MODEL(model));
                g_object_unref(model);
            },
            new Item{target, file}, +[](gpointer p) { delete static_cast<Item *>(p); });
        return GTK_WIDGET(menu);
    }
    void row(GtkWidget *list, const std::string &title, const char *symbol, int depth, bool selected,
             Callback fn, GtkWidget *menu = nullptr) {
        auto button = gtk_button_new();
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_add_css_class(button, "file-row");
        if (selected)
            gtk_widget_add_css_class(button, "current-file");
        auto box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
        gtk_widget_set_margin_start(box, depth * 13);
        if (symbol)
            gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(symbol));
        bool dated = list == files && title.size() > 13 && title[4] == '-' && title[7] == '-' &&
                     title[10] == '-' && g_ascii_isdigit(title[0]);
        auto label = gtk_label_new(dated ? title.c_str() + 11 : title.c_str());
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        if (dated) {
            auto labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
            gtk_box_append(GTK_BOX(labels), label);
            auto date = gtk_label_new(title.substr(0, 10).c_str());
            gtk_label_set_xalign(GTK_LABEL(date), 0);
            gtk_widget_add_css_class(date, "file-date");
            gtk_box_append(GTK_BOX(labels), date);
            gtk_box_append(GTK_BOX(box), labels);
        } else
            gtk_box_append(GTK_BOX(box), label);
        gtk_button_set_child(GTK_BUTTON(button), box);
        gtk_widget_set_tooltip_text(button, title.c_str());
        if (menu) {
            auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_add_css_class(line, "file-line");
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
        } else
            gtk_list_box_append(GTK_LIST_BOX(list), button);
        if (selected) {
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
        // Navigation can destroy this very button while its callback runs.
        run_once(button, "clicked", [fn = std::move(fn)] {
            auto keep = fn;
            keep();
        });
    }
    void branch(const fs::path &dir, int depth) {
        std::error_code ec;
        std::vector<std::pair<bool, fs::path>> entries;
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            auto p = it->path();
            if (p.filename().string().front() == '.')
                continue;
            bool directory = it->is_directory(ec) && !it->is_symlink(ec);
            if (directory || markdown_file(p))
                entries.emplace_back(!directory, p);
        }
        std::sort(entries.begin(), entries.end());
        for (auto &[file, p] : entries) {
            bool show = expanded.count(p);
            row(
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
            if (!file && show)
                branch(p, depth + 1);
        }
    }
    void tree() {
        editor.workspace = root.string();
        clear(files);
        if (root.empty())
            return;
        gtk_label_set_text(GTK_LABEL(root_name), root.filename().c_str());
        gtk_widget_set_tooltip_text(root_label, root.c_str());
        branch(root, 0);
    }
    void update() {
        std::string title = path.empty() ? "Untitled" : path.filename().string();
        if (dirty())
            title += " •";
        gtk_label_set_text(GTK_LABEL(heading), title.c_str());
        std::string location = path.empty() ? std::string() : path.parent_path().filename().string();
        if (!root.empty() && path.parent_path() != root) {
            auto rel = path.parent_path().lexically_relative(root);
            if (!path.empty() && !rel.empty() && *rel.begin() != "..")
                location = root.filename().string() + "  /  " + rel.string();
        }
        gtk_label_set_text(GTK_LABEL(subtitle), location.c_str());
        gtk_widget_set_visible(subtitle, !location.empty());
        gtk_window_set_title(window, (title + " — Folio").c_str());
        auto text = editor.text();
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
                    if (i < editor.doc.headings.size())
                        editor.jump(editor.doc.headings[i].offset);
                });
            }
        }
    }
};
static Window *current(GtkApplication *app) {
    auto w = static_cast<Window *>(g_object_get_data(G_OBJECT(app), "editor-window"));
    if (!w) {
        w = new Window(app);
        g_object_set_data_full(
            G_OBJECT(app), "editor-window", w, +[](gpointer p) { delete static_cast<Window *>(p); });
    }
    gtk_window_present(w->window);
    return w;
}
int main(int argc, char **argv) {
    auto app = gtk_application_new("io.github.folio.Markdown", G_APPLICATION_HANDLES_OPEN);
    g_set_application_name("Folio");
    g_signal_connect(app, "startup", G_CALLBACK(+[](GtkApplication *, gpointer) {
                         std::error_code ec;
                         auto exe = fs::read_symlink("/proc/self/exe", ec);
                         auto res = exe.parent_path() / "MicroTeX/res";
                         if (!fs::exists(res / ".clatexmath-res_root"))
                             res = exe.parent_path().parent_path() / "share/folio";
                         if (!fs::exists(res / ".clatexmath-res_root"))
                             g_error("Cannot find the installed MicroTeX fonts and resources");
                         init_math(res.string());
                         auto css = gtk_css_provider_new();
                         gtk_css_provider_load_from_string(css, R"CSS(
.folio headerbar {background:mix(@theme_bg_color,@theme_base_color,.72);border-bottom:1px solid alpha(@theme_fg_color,.12);box-shadow:none;padding:4px 10px;}
.emblem {background:#315e54;color:#f7f6e9;border-radius:8px;padding:7px;}
.brand {font-family:Lato,sans-serif;font-weight:800;font-size:18px;letter-spacing:-.5px;margin-right:7px;}
.breadcrumb,.file-date {font-size:11px;color:alpha(@theme_fg_color,.65);}
.segments,.rail-tabs {background:alpha(@theme_fg_color,.065);border-radius:8px;padding:3px;}
.segments button,.rail-tabs button {background:transparent;box-shadow:none;border:0;border-radius:5px;padding:4px 11px;min-height:20px;color:alpha(@theme_fg_color,.72);}
.segments button:checked,.rail-tabs button:checked {background:@theme_base_color;color:@theme_fg_color;box-shadow:0 1px 3px alpha(black,.14);font-weight:bold;}
.sidebar-panel {background:mix(@theme_bg_color,#619682,.065);}
.rail-tabs {margin-left:12px;margin-right:12px;}
.folder-picker {margin:13px 10px 0;padding:8px 10px;border:0;border-radius:7px;background:transparent;box-shadow:none;font-weight:bold;}
.folder-picker:hover,.file-row:hover {background:alpha(@theme_fg_color,.055);}
.sidebar-panel list,.sidebar-panel row {background:transparent;padding:0;}
.file-row {margin:1px 6px;padding:5px 8px;border-radius:6px;font-weight:normal;}
.file-row image {color:mix(@theme_fg_color,#408974,.48);}
.new-file {margin:3px 7px;padding:6px 9px;}
.filename-form {padding:18px;min-width:300px;}
.file-line .file-row {margin-right:0;}
.file-actions {margin-right:5px;opacity:.55;}
.file-actions button {min-width:20px;min-height:20px;padding:2px;}
.file-line:hover .file-actions,.file-actions:focus-within {opacity:1;}
.current-file,.current-file:hover {background:alpha(#56977f,.21);box-shadow:inset 3px 0 #498873;}
textview.paper,textview.paper text {background-color:mix(@theme_base_color,#ad9a72,.025);color:@theme_text_color;}
.statusbar {padding:3px 12px;border-top:1px solid alpha(@theme_fg_color,.11);font-size:12px;}
.statusbar separator {margin:6px 0;background:alpha(@theme_fg_color,.13);}
.statusbar button {min-height:20px;min-width:18px;padding:2px 5px;}
.statusbar label {font-variant-numeric:tabular-nums;}
)CSS");
                         gtk_style_context_add_provider_for_display(
                             gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                             GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
                         g_object_unref(css);
                     }),
                     nullptr);
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication *a, gpointer) { current(a); }),
                     nullptr);
    g_signal_connect(app, "open",
                     G_CALLBACK(+[](GtkApplication *a, GFile **files, int n, const char *, gpointer) {
                         auto w = current(a);
                         for (int i = 0; i < n; ++i) {
                             auto p = g_file_get_path(files[i]);
                             if (p) {
                                 w->open(p);
                                 g_free(p);
                             }
                         }
                     }),
                     nullptr);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
