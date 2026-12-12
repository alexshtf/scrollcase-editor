#include "search_controller.hpp"
#include "editor.hpp"

SearchController::SearchController(Editor &editor)
    : editor(editor), bar(GTK_SEARCH_BAR(gtk_search_bar_new())), entry(gtk_search_entry_new()) {
    // Search the canonical text. Both buffers highlight the same query.
    g_autoptr(GtkSourceSearchSettings) settings = gtk_source_search_settings_new();
    gtk_source_search_settings_set_wrap_around(settings, true);
    source.reset(gtk_source_search_context_new(editor.source_buffer(), settings));
    write.reset(gtk_source_search_context_new(editor.write_buffer(), settings));

    auto line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_search_bar_set_child(bar, line);
    // A delayed focus grab by the bar can select and overwrite the first part of a query.
    if (auto reveal = gtk_widget_get_ancestor(line, GTK_TYPE_REVEALER))
        gtk_revealer_set_transition_duration(GTK_REVEALER(reveal), 0);
    gtk_search_bar_set_show_close_button(bar, true);
    gtk_box_append(GTK_BOX(line), entry);
    gtk_search_bar_connect_entry(bar, GTK_EDITABLE(entry));
    auto prev = icon_button("go-up-symbolic", "Previous match");
    auto next = icon_button("go-down-symbolic", "Next match");
    gtk_box_append(GTK_BOX(line), prev);
    gtk_box_append(GTK_BOX(line), next);

    on_signal(entry, "changed", [this] {
        clear_feedback();
        gtk_source_search_settings_set_search_text(gtk_source_search_context_get_settings(source.get()),
                                                   gtk_editable_get_text(GTK_EDITABLE(entry)));
    });
    g_signal_connect(
        bar, "notify::search-mode-enabled",
        G_CALLBACK(+[](GtkSearchBar *bar, GParamSpec *, gpointer p) {
            auto &search = *static_cast<SearchController *>(p);
            bool visible = gtk_search_bar_get_search_mode(bar);
            gtk_source_search_context_set_highlight(search.write.get(), visible);
            gtk_source_search_context_set_highlight(search.source.get(), visible);
            if (!visible)
                gtk_widget_grab_focus(search.editor.active_view());
        }),
        this);
    on_signal(entry, "next-match", [this] { find(true); });
    on_signal(entry, "previous-match", [this] { find(false); });
    on_signal(entry, "activate", [this] { find(true); });
    on_signal(prev, "clicked", [this] { find(false); });
    on_signal(next, "clicked", [this] { find(true); });
}

void SearchController::start() {
    auto query = editor.selected_text();
    if (!query.empty() && query.find('\n') == query.npos)
        gtk_editable_set_text(GTK_EDITABLE(entry), query.c_str());
    gtk_search_bar_set_search_mode(bar, true);
    gtk_widget_grab_focus(entry);
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
}

void SearchController::repeat(bool forward) {
    gtk_search_bar_set_search_mode(bar, true);
    if (*gtk_editable_get_text(GTK_EDITABLE(entry)))
        find(forward);
    else
        gtk_widget_grab_focus(entry);
}

void SearchController::clear_feedback() {
    gtk_widget_remove_css_class(entry, "error");
    gtk_widget_set_tooltip_text(entry, nullptr);
}

void SearchController::find(bool forward) {
    if (editor.find(source.get(), forward) || !*gtk_editable_get_text(GTK_EDITABLE(entry))) {
        clear_feedback();
        return;
    }
    gtk_widget_add_css_class(entry, "error");
    gtk_widget_set_tooltip_text(entry, "No matches");
    gtk_accessible_announce(GTK_ACCESSIBLE(entry), "No matches",
                            GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
}
