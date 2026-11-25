#include "image_asset.hpp"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <memory>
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

std::string import_image_asset(const fs::path &file, const fs::path &site) {
    if (!fs::is_regular_file(file) || !gdk_pixbuf_get_file_info(file.c_str(), nullptr, nullptr))
        throw std::runtime_error("Choose a supported image file.");
    auto assets = site / "assets";
    auto relative = fs::relative(file, assets);
    if (relative.empty() || *relative.begin() == "..") {
        fs::create_directories(assets);
        // Publish the completed copy under an unused name. A failed copy or name
        // collision must not leave a partial image at a URL a post might use.
        std::string temporary = (assets / ".scrollcase-image-XXXXXX").string();
        int fd = g_mkstemp(temporary.data());
        if (fd < 0)
            throw fs::filesystem_error("Could not create image asset", assets,
                                       std::error_code(errno, std::generic_category()));
        g_close(fd, nullptr);
        auto cleanup = std::unique_ptr<const char, decltype(&g_unlink)>(temporary.c_str(), g_unlink);
        fs::copy_file(file, temporary, fs::copy_options::overwrite_existing);
        relative = file.filename();
        for (int suffix = 2;; ++suffix) {
            auto destination = assets / relative;
            if (renameat2(AT_FDCWD, temporary.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) == 0) {
                cleanup.release();
                break;
            }
            if (errno != EEXIST)
                throw fs::filesystem_error("Could not copy image", file, assets / relative,
                                           std::error_code(errno, std::generic_category()));
            relative = file.stem().string() + "-" + std::to_string(suffix) + file.extension().string();
        }
    }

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
    auto url = g_uri_escape_string((fs::path("assets") / relative).c_str(), "/", false);
    auto markdown = "![" + alt + "]({{ \"" + url + "\" | absolute_url }})";
    g_free(url);
    return markdown;
}
