#pragma once
#include "editor.hpp"
#include <filesystem>

class FontPreferences {
  public:
    explicit FontPreferences(Editor &editor);
    ~FontPreferences();
    void show(GtkWindow *parent);

  private:
    Editor &editor;
    std::filesystem::path file;
    GKeyFile *settings;
    GtkWindow *window = nullptr;
    GtkWidget *picker(bool monospace);
    void save();
};
