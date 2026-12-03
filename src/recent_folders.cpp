#include "recent_folders.hpp"
#include <glib/gstdio.h>
#include <algorithm>

namespace fs = std::filesystem;

RecentFolders::RecentFolders()
    : file(fs::path(g_get_user_state_dir()) / "scrollcase-editor" / "recent-folders") {
    char *contents = nullptr;
    if (!g_file_get_contents(file.c_str(), &contents, nullptr, nullptr))
        return;
    auto uris = g_uri_list_extract_uris(contents);
    for (auto uri = uris; *uri && folders.size() < limit; ++uri) {
        auto path = g_filename_from_uri(*uri, nullptr, nullptr);
        if (path && std::find(folders.begin(), folders.end(), path) == folders.end())
            folders.emplace_back(path);
        g_free(path);
    }
    g_strfreev(uris);
    g_free(contents);
}

void RecentFolders::remember(const fs::path &folder) {
    folders.erase(std::remove(folders.begin(), folders.end(), folder), folders.end());
    folders.insert(folders.begin(), folder);
    if (folders.size() > limit)
        folders.resize(limit);

    std::string contents;
    for (const auto &entry : folders) {
        auto uri = g_filename_to_uri(entry.c_str(), nullptr, nullptr);
        if (uri) {
            contents += uri;
            contents += '\n';
            g_free(uri);
        }
    }
    GError *error = nullptr;
    if (g_mkdir_with_parents(file.parent_path().c_str(), 0700) != 0)
        g_warning("Could not create the recent folders directory: %s", g_strerror(errno));
    else if (!g_file_set_contents(file.c_str(), contents.c_str(), contents.size(), &error)) {
        g_warning("Could not save recent folders: %s", error->message);
        g_error_free(error);
    }
}
