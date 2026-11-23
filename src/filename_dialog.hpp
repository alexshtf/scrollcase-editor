#pragma once
#include <gtk/gtk.h>
#include <filesystem>
#include <functional>

bool dated_filename(const std::string &title);
bool markdown_file(const std::filesystem::path &path);
void prompt_new_filename(GtkWindow *parent, const std::filesystem::path &dir,
                         std::function<void(const std::filesystem::path &)> chosen);
