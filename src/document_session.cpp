#include "document_session.hpp"
#include <gio/gio.h>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;

bool DocumentSession::same_revision() const {
    if (etag.empty())
        return false;
    g_autoptr(GFile) file = g_file_new_for_path(active_path.c_str());
    g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE,
                                                 G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
    return info && g_strcmp0(g_file_info_get_etag(info), etag.c_str()) == 0;
}

void DocumentSession::load(const fs::path &absolute) {
    std::error_code ec;
    if (!fs::is_regular_file(absolute, ec))
        throw std::runtime_error(ec ? ec.message() : "Choose a regular text file.");

    g_autoptr(GFile) file = g_file_new_for_path(absolute.c_str());
    g_autoptr(GError) error = nullptr;
    g_autofree char *bytes = nullptr;
    g_autofree char *tag = nullptr;
    gsize size = 0;
    if (!g_file_load_contents(file, nullptr, &bytes, &size, &tag, &error))
        throw std::runtime_error(error->message);
    if (!g_utf8_validate(bytes, size, nullptr))
        throw std::runtime_error("This file contains binary data or invalid UTF-8.");

    DocumentSession loaded;
    loaded.active_path = absolute;
    loaded.baseline = loaded.format.decode(std::string(bytes, size));
    loaded.etag = tag ? tag : "";
    *this = std::move(loaded);
}

void DocumentSession::save(const fs::path &dest, std::string text) {
    bool replacing = dest == active_path;
    // GIO can create a missing file even when given the original ETag.
    std::error_code ec;
    if (replacing && !fs::is_regular_file(dest, ec))
        throw std::runtime_error("The original file is no longer available at “" + dest.string() +
                                 "”. Use Save As to save your changes to a new file.");

    auto bytes = format.encode(text, baseline);
    auto expected = replacing && !etag.empty() ? etag.c_str() : nullptr;
    g_autoptr(GFile) file = g_file_new_for_path(dest.c_str());
    g_autoptr(GError) error = nullptr;
    g_autofree char *tag = nullptr;
    if (!g_file_replace_contents(file, bytes.data(), bytes.size(), expected, false, G_FILE_CREATE_NONE,
                                 &tag, nullptr, &error))
        throw std::runtime_error(error->message);

    if (!replacing)
        active_path = dest;
    format.saved(bytes);
    baseline = std::move(text);
    etag = tag ? tag : "";
}

void DocumentSession::renamed(const fs::path &original, const fs::path &dest) {
    // An external edit may have preceded the rename. Keep testing the loaded revision.
    if (active_path == original)
        active_path = dest;
}
