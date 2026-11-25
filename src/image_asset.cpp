#include "image_asset.hpp"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>

namespace fs = std::filesystem;

fs::path site_root(fs::path folder, const fs::path &workspace) {
    std::error_code ec;
    while (folder.has_relative_path()) {
        if (fs::is_regular_file(folder / "_config.yml", ec))
            return folder;
        if (folder.filename() == "_posts")
            return folder.parent_path();
        folder = folder.parent_path();
    }
    return workspace;
}

namespace {
class TemporaryAsset {
  public:
    explicit TemporaryAsset(const fs::path &directory)
        : path((directory / ".scrollcase-image-XXXXXX").string()) {
        int fd = g_mkstemp_full(path.data(), O_RDWR | O_CLOEXEC, 0666);
        if (fd < 0)
            throw fs::filesystem_error("Could not create image asset", directory,
                                       std::error_code(errno, std::generic_category()));
        g_close(fd, nullptr);
    }
    ~TemporaryAsset() {
        if (!path.empty())
            g_unlink(path.c_str());
    }
    TemporaryAsset(const TemporaryAsset &) = delete;
    TemporaryAsset &operator=(const TemporaryAsset &) = delete;

    // An occupied name is recoverable when importing or adding a PNG extension.
    bool publish(const fs::path &destination, bool replace) {
        if (renameat2(AT_FDCWD, path.c_str(), AT_FDCWD, destination.c_str(), replace ? 0 : RENAME_NOREPLACE) == 0) {
            path.clear();
            return true;
        }
        if (!replace && errno == EEXIST)
            return false;
        throw fs::filesystem_error("Could not save image", destination,
                                   std::error_code(errno, std::generic_category()));
    }
    std::string path;
};

std::string image_markdown(const fs::path &file, const fs::path &site_relative) {
    auto display = g_filename_display_basename(file.stem().c_str());
    std::string alt;
    for (char c : std::string(display)) {
        // Keep the filename literal in both Liquid and the Markdown image label.
        switch (c) {
        case '{': alt += "&#123;"; break;
        case '&': alt += "&amp;"; break;
        case '<': alt += "&lt;"; break;
        case '\\': case '[': case ']': alt += '\\'; alt += c; break;
        case '\n': case '\r': alt += ' '; break;
        default: alt += c;
        }
    }
    g_free(display);
    auto url = g_uri_escape_string(site_relative.c_str(), "/", false);
    auto markdown = "![" + alt + "]({{ \"" + url + "\" | absolute_url }})";
    g_free(url);
    return markdown;
}
}

std::string import_image_asset(const fs::path &file, const fs::path &site) {
    if (!fs::is_regular_file(file) || !gdk_pixbuf_get_file_info(file.c_str(), nullptr, nullptr))
        throw std::runtime_error("Choose a supported image file.");
    auto assets = site / "assets";
    auto relative = fs::relative(file, assets);
    if (relative.empty() || *relative.begin() == "..") {
        fs::create_directories(assets);
        TemporaryAsset temp(assets);
        fs::copy_file(file, temp.path, fs::copy_options::overwrite_existing);
        relative = file.filename();
        for (int suffix = 2; !temp.publish(assets / relative, false); ++suffix)
            relative = file.stem().string() + "-" + std::to_string(suffix) + file.extension().string();
    }
    return image_markdown(file, fs::path("assets") / relative);
}

std::string save_png_asset(GdkTexture *image, fs::path file, const fs::path &site) {
    // The native dialog confirms replacement for the exact name the user chose.
    bool exact_name = g_ascii_strcasecmp(file.extension().c_str(), ".png") == 0;
    if (!exact_name)
        file += ".png";

    TemporaryAsset temp(file.parent_path());
    if (!gdk_texture_save_to_png(image, temp.path.c_str()))
        throw std::runtime_error("Could not write the clipboard image as PNG.");
    if (!temp.publish(file, exact_name))
        throw std::runtime_error(file.filename().string() + " already exists. Choose its full name to replace it.");

    auto relative = fs::relative(file, site);
    if (relative.empty() || *relative.begin() == "..")
        return import_image_asset(file, site);
    return image_markdown(file, relative);
}
