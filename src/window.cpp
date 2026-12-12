#include "window.hpp"
#include "document_controller.hpp"
#include "editor.hpp"
#include "filename_dialog.hpp"
#include "fonts.hpp"
#include "image_asset.hpp"
#include "local_link.hpp"
#include "math_macro_tab.hpp"
#include "search_controller.hpp"
#include "workspace_files.hpp"
#include "workspace_sidebar.hpp"
#include <filesystem>

namespace fs = std::filesystem;

namespace {
class Window {
    GtkApplication *app;
    GtkWindow *window;
    Editor editor;
    FontPreferences fonts{editor};
    MathMacroTab macro_tab{editor};
    Dialogs dialogs{window};
    DocumentSession session;
    WorkspaceSidebar sidebar{window, session};
    DocumentController documents{session, editor, sidebar, dialogs};
    WorkspaceFiles files{window, sidebar, documents, dialogs};
    SearchController search{editor};
    AsyncScope clipboard_reads;
    GtkNotebook *tabs;
    GtkWidget *document_label, *macro_label, *mode_switcher;
    GtkWidget *heading, *subtitle, *counter, *mode, *write_mode;
    GtkWidget *zoom_label, *smaller, *larger;
    bool closing = false;

    enum class Scope { Always, Document, Text };
    std::vector<GSimpleAction *> document_actions, text_actions;

  public:
    explicit Window(GtkApplication *application)
        : app(application), window(GTK_WINDOW(gtk_application_window_new(app))) {
        gtk_window_set_default_size(window, 1180, 810);
        gtk_widget_add_css_class(GTK_WIDGET(window), "scrollcase-window");
        auto menu = build_header();
        build_layout();
        build_menu(menu);
        connect_signals();
        documents.new_document();
    }

    GtkWindow *widget() const { return window; }
    const fs::path &path() const { return session.path(); }
    bool blank() const { return path().empty() && !documents.dirty(); }
    void open_folder(const fs::path &folder) { documents.open_folder(folder); }
    void open(const fs::path &file) { documents.open(file); }

  private:
    GtkWidget *build_header() {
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
        auto side = icon_button("sidebar-show-symbolic", "Toggle sidebar (F9)");
        gtk_header_bar_pack_start(bar, side);
        on_signal(side, "clicked", [this] { toggle_sidebar(); });
        auto open = icon_button("document-open-symbolic", "Open Markdown file (Ctrl+O)");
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
            if (editor.is_source_mode() != bool(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(mode))))
                editor.toggle();
        });
        auto save = icon_button("document-save-symbolic", "Save (Ctrl+S)");
        gtk_header_bar_pack_end(bar, save);
        on_signal(save, "clicked", [this] { save_active(); });
        return menu;
    }

    void build_layout() {
        auto paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_window_set_child(window, paned);
        gtk_paned_set_start_child(GTK_PANED(paned), sidebar.widget());
        gtk_paned_set_resize_start_child(GTK_PANED(paned), false);
        gtk_paned_set_shrink_start_child(GTK_PANED(paned), false);
        gtk_paned_set_position(GTK_PANED(paned), 262);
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
        auto close_macros = icon_button("window-close-symbolic", "Close math macros tab");
        gtk_box_append(GTK_BOX(macro_header), close_macros);
        gtk_notebook_append_page(tabs, macro_tab.page, macro_header);
        gtk_widget_set_visible(macro_tab.page, false);
        on_signal(close_macros, "clicked", [this] {
            guard_macros([this] {
                gtk_notebook_set_current_page(tabs, 0);
                gtk_widget_set_visible(macro_tab.page, false);
                gtk_notebook_set_show_tabs(tabs, false);
            });
        });
        gtk_box_append(GTK_BOX(main), search.widget());
        gtk_box_append(GTK_BOX(main), editor.widget());
        gtk_box_append(GTK_BOX(main), build_status());
    }

    GtkWidget *build_status() {
        auto status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_add_css_class(status, "editor-status-bar");
        gtk_box_append(GTK_BOX(status), editor.language_picker());
        counter = gtk_label_new("0 words");
        gtk_widget_set_hexpand(counter, true);
        gtk_widget_set_halign(counter, GTK_ALIGN_END);
        gtk_box_append(GTK_BOX(status), counter);
        gtk_box_append(GTK_BOX(status), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
        auto zoom_group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        smaller = icon_button("zoom-out-symbolic", "Zoom out (Ctrl+−)");
        larger = icon_button("zoom-in-symbolic", "Zoom in (Ctrl++)");
        zoom_label = gtk_button_new_with_label("100%");
        gtk_widget_add_css_class(zoom_label, "flat");
        gtk_widget_set_tooltip_text(zoom_label, "Reset zoom (Ctrl+0)");
        for (auto w : {smaller, zoom_label, larger})
            gtk_box_append(GTK_BOX(zoom_group), w);
        gtk_box_append(GTK_BOX(status), zoom_group);
        return status;
    }

    void build_menu(GtkWidget *menu) {
        g_autoptr(GMenu) model = g_menu_new();
        g_autoptr(GMenu) section = g_menu_new();
        action(section, Scope::Always, "New", "new", "<Control>n", [this] { documents.new_document(); });
        action(section, Scope::Always, "Open File…", "open", "<Control>o", [this] { choose(false); });
        action(section, Scope::Always, "Open Folder…", "folder", "<Control><Shift>o", [this] { choose(true); });
        action(section, Scope::Always, "Save", "save", "<Control>s", [this] { save_active(); });
        action(section, Scope::Document, "Save As…", "save-as", "<Control><Shift>s", [this] { documents.save_as(); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
        g_autoptr(GMenu) image_menu = g_menu_new();
        action(image_menu, Scope::Text, "Insert image asset", "insert-image-asset", nullptr,
               [this] { choose_image_asset(editor.bookmark_selection()); });
        action(image_menu, Scope::Text, "Paste asset image", "paste-asset-image", nullptr, [this] { paste_asset_image(); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(image_menu));
        editor.add_context_menu(G_MENU_MODEL(image_menu));

        add_edit_menu(model);
        add_format_menu(model);
        g_autoptr(GMenu) macro_section = g_menu_new();
        action(macro_section, Scope::Text, "Expand Math Macro", "expand-math-macro", nullptr,
               [this] { editor.expand_math_macro(); });
        action(macro_section, Scope::Always, "Customize Math Macros…", "customize-math-macros", nullptr,
               [this] { customize_macros(); });
        action(macro_section, Scope::Document, "Source Mode", "source", "<Control>slash", [this] {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(editor.is_source_mode() ? write_mode : mode), true);
        });
        action(macro_section, Scope::Always, "Fonts…", "fonts", nullptr, [this] { fonts.show(window); });
        action(macro_section, Scope::Always, "Toggle Sidebar", "sidebar", "F9", [this] { toggle_sidebar(); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(macro_section));
        add_zoom_menu(model);
        gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu), G_MENU_MODEL(model));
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
    }

    void add_edit_menu(GMenu *model) {
        g_autoptr(GMenu) edit = g_menu_new();
        action(edit, Scope::Always, "Undo", "undo", "<Control>z", [this] { undo(false); });
        action(edit, Scope::Always, "Redo", "redo", "<Control><Shift>z", [this] { undo(true); });
        const char *redo_keys[] = {"<Control><Shift>z", "<Control>y", nullptr};
        gtk_application_set_accels_for_action(app, "win.redo", redo_keys);
        action(edit, Scope::Text, "Select Lines", "select-lines", "<Control>l", [this] { editor.select_lines(); });
        action(edit, Scope::Text, "Duplicate", "duplicate", "<Control><Shift>d", [this] { editor.duplicate(); });
        action(edit, Scope::Text, "Delete Lines", "delete-lines", "<Control><Shift>k", [this] { editor.delete_lines(); });
        action(edit, Scope::Text, "Move Lines Up", "move-up", "<Alt>Up", [this] { editor.move_lines(false); });
        action(edit, Scope::Text, "Move Lines Down", "move-down", "<Alt>Down", [this] { editor.move_lines(true); });
        for (auto name : {"cut", "copy", "paste"}) {
            std::string label = name;
            label[0] = g_ascii_toupper(label[0]);
            action(edit, Scope::Always, label.c_str(), name, nullptr, [this, name] {
                auto focus = gtk_window_get_focus(window);
                if (GTK_IS_EDITABLE(focus))
                    gtk_widget_activate_action(focus, ("clipboard." + std::string(name)).c_str(), nullptr);
                else
                    g_signal_emit_by_name(active_view(), (std::string(name) + "-clipboard").c_str());
            });
        }
        action(edit, Scope::Always, "Select All", "select-all", nullptr, [this] {
            auto focus = gtk_window_get_focus(window);
            if (GTK_IS_EDITABLE(focus))
                gtk_editable_select_region(GTK_EDITABLE(focus), 0, -1);
            else
                g_signal_emit_by_name(active_view(), "select-all", true);
        });
        g_menu_append_submenu(model, "Edit", G_MENU_MODEL(edit));
        g_autoptr(GMenu) section = g_menu_new();
        action(section, Scope::Document, "Next Match", "find-next", "F3", [this] { search.repeat(true); });
        action(section, Scope::Document, "Previous Match", "find-previous", "<Shift>F3", [this] { search.repeat(false); });
        action(section, Scope::Document, "Find…", "find", "<Control>f", [this] { search.start(); });
        g_menu_append_section(model, nullptr, G_MENU_MODEL(section));
    }

    void add_format_menu(GMenu *model) {
        g_autoptr(GMenu) format = g_menu_new();
        action(format, Scope::Text, "Bold", "bold", "<Control>b", [this] { editor.format("**", "**"); });
        action(format, Scope::Text, "Italic", "italic", "<Control>i", [this] { editor.format("*", "*"); });
        action(format, Scope::Text, "Inline Code", "inline-code", "<Control>e", [this] { editor.format("`", "`"); });
        action(format, Scope::Text, "Strikethrough", "strike", nullptr, [this] { editor.format("~~", "~~"); });
        action(format, Scope::Text, "Inline Math", "inline-math", nullptr, [this] { editor.format("$", "$"); });
        action(format, Scope::Text, "Link", "link", "<Control>k", [this] { editor.format("[", "](url)"); });
        action(format, Scope::Text, "Heading", "heading", "<Control>1", [this] { editor.format("# ", "", true); });
        action(format, Scope::Text, "Quote", "quote", nullptr, [this] { editor.format("> ", "", true); });
        action(format, Scope::Text, "Bulleted List", "bullets", nullptr, [this] { editor.format("- ", "", true); });
        action(format, Scope::Text, "Task List", "task", nullptr, [this] { editor.format("- [ ] ", "", true); });
        action(format, Scope::Text, "Code Block", "code", nullptr, [this] { editor.format("\n```\n", "\n```\n"); });
        action(format, Scope::Text, "Math Block", "equation", nullptr, [this] { editor.format("\n$$\n", "\n$$\n"); });
        action(format, Scope::Text, "Table", "table", nullptr,
               [this] { editor.format("\n| Heading | Heading |\n| --- | --- |\n| ", " | |\n"); });
        g_menu_append_submenu(model, "Format", G_MENU_MODEL(format));
    }

    void add_zoom_menu(GMenu *model) {
        g_autoptr(GMenu) zoom_menu = g_menu_new();
        action(zoom_menu, Scope::Always, "Zoom In", "zoom-in", "<Control>plus",
               [this] { zoom(editor.zoom_percent() + 10); });
        action(zoom_menu, Scope::Always, "Zoom Out", "zoom-out", "<Control>minus",
               [this] { zoom(editor.zoom_percent() - 10); });
        action(zoom_menu, Scope::Always, "Actual Size", "zoom-reset", "<Control>0", [this] { zoom(100); });
        const char *plus[] = {"<Control>plus", "<Control>equal", "<Control>KP_Add", nullptr};
        const char *minus[] = {"<Control>minus", "<Control>KP_Subtract", nullptr};
        gtk_application_set_accels_for_action(app, "win.zoom-in", plus);
        gtk_application_set_accels_for_action(app, "win.zoom-out", minus);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(larger), "win.zoom-in");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(smaller), "win.zoom-out");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(zoom_label), "win.zoom-reset");
        g_menu_append_submenu(model, "Zoom", G_MENU_MODEL(zoom_menu));
    }

    void action(GMenu *m, Scope scope, const char *label, const char *name, const char *key, Callback fn) {
        g_autoptr(GSimpleAction) action = g_simple_action_new(name, nullptr);
        on_signal<GVariant *>(action, "activate", std::move(fn));
        g_action_map_add_action(G_ACTION_MAP(window), G_ACTION(action));
        if (scope == Scope::Text)
            text_actions.push_back(action);
        else if (scope == Scope::Document)
            document_actions.push_back(action);
        std::string detailed = "win." + std::string(name);
        g_menu_append(m, label, detailed.c_str());
        if (key) {
            const char *accels[] = {key, nullptr};
            gtk_application_set_accels_for_action(app, detailed.c_str(), accels);
        }
    }

    void connect_signals() {
        sidebar.choose_folder = [this] { choose(true); };
        documents.show_document = [this] { gtk_notebook_set_current_page(tabs, 0); };
        documents.updated = [this] { update_titles(); };
        editor.text_changed = [this](const std::string &text) { update(text); };
        on_signal<GParamSpec *>(window, "notify::focus-widget", [this] { update_actions(); });
        on_signal<GParamSpec *>(tabs, "notify::page", [this] {
            update_actions();
            update_titles();
            gtk_widget_grab_focus(active_view());
        });
        on_signal(macro_tab.buffer, "modified-changed", [this] { update_titles(); });
        editor.open_link = [this](const std::string &url) {
            if (url.empty())
                return;
            if (g_str_has_prefix(url.c_str(), "https://") || g_str_has_prefix(url.c_str(), "http://") ||
                g_str_has_prefix(url.c_str(), "mailto:")) {
                g_autoptr(GtkUriLauncher) launch = gtk_uri_launcher_new(url.c_str());
                gtk_uri_launcher_launch(launch, window, nullptr, nullptr, nullptr);
            } else if (!g_uri_peek_scheme(url.c_str())) {
                if (auto link = local_link(url)) {
                    if (link->path.empty())
                        documents.jump_to_heading(link->fragment);
                    else if (markdown_file(link->path))
                        documents.open(fs::path(editor.document_folder()) / link->path, link->fragment);
                }
            }
        };
        g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer data) -> gboolean {
            return static_cast<Window *>(data)->request_close();
        }), this);
    }

    bool request_close() {
        if (closing || (!documents.dirty() && !macros_dirty()))
            return false;
        documents.guard([this] {
            guard_macros([this] {
                closing = true;
                gtk_window_close(window);
            });
        });
        return true;
    }

    void guard_macros(Callback proceed) {
        if (dialogs.busy())
            return;
        if (!macros_dirty())
            return proceed();
        dialogs.ask_to_save(macro_tab.path, std::move(proceed), [this](Callback done) {
            customize_macros();
            if (macro_tab.save())
                done();
        });
    }

    void zoom(int percent) {
        editor.set_zoom(percent);
        auto value = editor.zoom_percent();
        gtk_button_set_label(GTK_BUTTON(zoom_label), (std::to_string(value) + "%").c_str());
        gtk_widget_set_sensitive(smaller, value > 60);
        gtk_widget_set_sensitive(larger, value < 220);
    }
    void toggle_sidebar() {
        gtk_widget_set_visible(sidebar.widget(), !gtk_widget_get_visible(sidebar.widget()));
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
        bool text = document && !GTK_IS_EDITABLE(gtk_window_get_focus(window));
        for (auto action : text_actions)
            g_simple_action_set_enabled(action, text);
        for (auto action : document_actions)
            g_simple_action_set_enabled(action, document);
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
            documents.save();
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

    void choose(bool folder) {
        dialogs.pick(folder ? Picker::Folder : Picker::Document, folder ? "Open Folder" : "Open Markdown File",
                     sidebar.root(), [this](const fs::path &file) { documents.open(file); });
    }

    void paste_asset_image() {
        auto finish = [this, selection = editor.bookmark_selection(), site = editor.asset_root()]
                      (GObject *object, GAsyncResult *result) {
            if (!selection() || site != editor.asset_root())
                return;
            auto image = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(object), result, nullptr);
            if (image)
                choose_image_asset(selection, {image, g_object_unref});
            else
                dialogs.error("Could not read an image from the clipboard.");
        };
        clipboard_reads.run(gdk_clipboard_read_texture_async, std::move(finish),
                            gtk_widget_get_clipboard(editor.active_view()));
    }

    void choose_image_asset(Editor::SelectionBookmark selection, std::shared_ptr<GdkTexture> image = {}) {
        if (editor.asset_root().empty()) {
            dialogs.pick(Picker::Folder, "Choose the Site Folder for Image Assets", {},
                      [this, selection, image](const fs::path &site) {
                          if (selection()) {
                              documents.open_folder(site);
                              pick_image_asset(selection, image);
                          }
                      });
        } else
            pick_image_asset(selection, image);
    }
    void pick_image_asset(Editor::SelectionBookmark selection, std::shared_ptr<GdkTexture> image) {
        fs::path site = editor.asset_root();
        auto assets = site / "assets";
        std::error_code ec;
        if (image) {
            fs::create_directories(assets, ec);
            if (ec) {
                dialogs.error("Could not open the assets folder. " + ec.message());
                return;
            }
        }
        auto initial = fs::is_directory(assets, ec) ? assets : site;
        dialogs.pick(image ? Picker::SavePng : Picker::Image, image ? "Save image as PNG" : "Insert image asset", initial,
                  [this, site, selection, image](const fs::path &file) {
                      auto target = selection();
                      if (!target || site != editor.asset_root())
                          return;
                      try {
                          auto markdown = image ? save_png_asset(image.get(), file, site)
                                                : import_image_asset(file, site);
                          if (image)
                              editor.refresh_asset_previews();
                          editor.replace(*target, markdown);
                          gtk_widget_grab_focus(editor.active_view());
                      } catch (const std::exception &e) {
                          dialogs.error(e.what());
                      }
                  });
    }

    void update_titles() {
        const auto &path = session.path();
        const auto &root = sidebar.root();
        std::string title = path.empty() ? "Untitled" : path.filename().string();
        if (documents.dirty())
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

    void update(const std::string &text) {
        update_titles();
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
        sidebar.update_outline(editor.document().headings);
    }
};

static Window *present_editor(GtkApplication *app, const fs::path &document = {}, bool multiple = false) {
    Window *candidate = nullptr;
    for (auto item = gtk_application_get_windows(app); item; item = item->next) {
        auto w = static_cast<Window *>(g_object_get_data(G_OBJECT(item->data), "editor-window"));
        if (!w)
            continue;
        if (!document.empty() && w->path() == document) {
            candidate = w;
            break;
        }
        // A batch can reuse a blank window only once.
        if (!candidate && (!multiple || w->blank()))
            candidate = w;
    }
    if (!candidate) {
        candidate = new Window(app);
        g_object_set_data_full(G_OBJECT(candidate->widget()), "editor-window", candidate,
                               +[](gpointer p) { delete static_cast<Window *>(p); });
    }
    gtk_window_present(candidate->widget());
    return candidate;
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
} // namespace

void connect_editor_window(GtkApplication *app) {
    g_signal_connect(app, "activate", G_CALLBACK(+[](GtkApplication *a, gpointer) { present_editor(a); }),
                     nullptr);
    g_signal_connect(app, "open",
                     G_CALLBACK(+[](GtkApplication *a, GFile **files, int n, const char *, gpointer) {
                         open_files(a, files, n);
                     }),
                     nullptr);
}
