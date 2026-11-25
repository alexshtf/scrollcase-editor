#pragma once
#include <gdk/gdk.h>
#include <filesystem>
#include <string>

std::filesystem::path site_root(std::filesystem::path folder, const std::filesystem::path &workspace);
std::string import_image_asset(const std::filesystem::path &file, const std::filesystem::path &site);
std::string save_png_asset(GdkTexture *image, std::filesystem::path file, const std::filesystem::path &site);
