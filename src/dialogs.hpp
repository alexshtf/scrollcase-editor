#pragma once
#include "async_scope.hpp"
#include "ui_signal.hpp"
#include <filesystem>

enum class Picker { Document, Folder, Image, SavePng };

class Dialogs {
  public:
    explicit Dialogs(GtkWindow *parent) : parent(parent) {}
    using PathAction = std::function<void(const std::filesystem::path &)>;
    void error(const std::string &message) const;
    void pick(Picker kind, const char *title, const std::filesystem::path &initial, PathAction chosen);
    void save_as(const std::filesystem::path &folder, const std::filesystem::path &name,
                 AsyncScope &requests, PathAction chosen);
    bool busy() const { return confirming; }
    void confirm(GtkAlertDialog *dialog, std::function<void(int)> chosen);
    void ask_to_save(const std::filesystem::path &file, Callback proceed,
                     std::function<void(Callback)> save);

  private:
    GtkWindow *parent;
    AsyncScope requests;
    bool confirming = false;
};
