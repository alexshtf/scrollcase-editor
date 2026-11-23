#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <functional>

bool dated_filename(const std::string &title);
bool markdown_file(const std::filesystem::path &path);
void prompt_filename(GtkWindow *parent, const std::filesystem::path &dir,
                     const std::filesystem::path &original,
                     std::function<void(const std::filesystem::path &)> chosen,
                     std::function<void()> dismissed = {});
