#pragma once
#include "editor.hpp"
#include <filesystem>

class MathMacroTab {
  public:
    explicit MathMacroTab(Editor &editor);
    GtkWidget *page, *view;
    GtkTextBuffer *buffer;
    const std::filesystem::path path;
    void load();
    bool save();
    bool dirty() const;

  private:
    Editor &editor;
    GtkWidget *message;
    std::string etag, saved;
    std::string text() const;
    void feedback(const char *error = nullptr);
    void invalid(const MacroConfigError &error, const std::string &json);
};
