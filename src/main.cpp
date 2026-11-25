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
                         gtk_css_provider_load_from_resource(css, "/io/github/alexshtf/Scrollcase/scrollcase.css");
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
