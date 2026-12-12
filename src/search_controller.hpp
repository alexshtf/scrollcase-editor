#pragma once
#include "ui_signal.hpp"
#include <gtksourceview/gtksource.h>

class Editor;

class SearchController {
  public:
    explicit SearchController(Editor &editor);
    SearchController(const SearchController &) = delete;
    SearchController &operator=(const SearchController &) = delete;
    GtkWidget *widget() const {
        return GTK_WIDGET(bar);
    }
    void start();
    void repeat(bool forward);

  private:
    Editor &editor;
    GtkSearchBar *bar;
    GtkWidget *entry;
    GObjectPtr<GtkSourceSearchContext> source, write;
    void find(bool forward);
    void clear_feedback();
};
