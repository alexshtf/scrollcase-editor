#include "window.hpp"
#include "visual.hpp"
#include <filesystem>

namespace fs = std::filesystem;
int main(int argc, char **argv) {
    auto app = gtk_application_new("io.github.alexshtf.Scrollcase", G_APPLICATION_HANDLES_OPEN);
    g_set_application_name("Scrollcase");
    g_signal_connect(app, "startup", G_CALLBACK(+[](GtkApplication *app, gpointer) {
                         std::error_code ec;
                         auto exe = fs::read_symlink("/proc/self/exe", ec);
                         auto prefix = exe.parent_path().parent_path();
                         auto res = exe.parent_path() / "MicroTeX/res";
                         auto icons = prefix / "data/icons";
                         if (!fs::exists(res / ".clatexmath-res_root")) {
                             res = prefix / "share/scrollcase-editor";
                             icons = prefix / "share/icons";
                         }
                         if (!fs::exists(res / ".clatexmath-res_root"))
                             g_error("Cannot find the installed MicroTeX fonts and resources");
                         auto theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
                         gtk_icon_theme_add_search_path(theme, icons.c_str());
                         gtk_window_set_default_icon_name(g_application_get_application_id(G_APPLICATION(app)));
                         init_math(res.string());
                         auto css = gtk_css_provider_new();
                         gtk_css_provider_load_from_string(css, R"CSS(
.scrollcase-editor headerbar {background:mix(@theme_bg_color,@theme_base_color,.72);border-bottom:1px solid alpha(@theme_fg_color,.12);box-shadow:none;padding:4px 10px;}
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
.copy-code {min-width:18px;min-height:18px;padding:2px;}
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
    connect_editor_window(app);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
