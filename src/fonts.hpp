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
    GtkFontDialog *code_dialog = nullptr; // Owned by the code font button.
    GtkWidget *picker(bool monospace);
    void set_code_font_filter(bool show_all);
    void save();
};
