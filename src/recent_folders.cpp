#include "recent_folders.hpp"
#include <glib/gstdio.h>
#include <algorithm>

namespace fs = std::filesystem;

RecentFolders::RecentFolders()
    : file(fs::path(g_get_user_state_dir()) / "scrollcase-editor" / "recent-folders") {
    g_autofree char *contents = nullptr;
    if (!g_file_get_contents(file.c_str(), &contents, nullptr, nullptr))
        return;
    g_auto(GStrv) uris = g_uri_list_extract_uris(contents);
    for (auto uri = uris; *uri && folders.size() < limit; ++uri) {
        g_autofree char *path = g_filename_from_uri(*uri, nullptr, nullptr);
        if (path && std::find(folders.begin(), folders.end(), path) == folders.end())
            folders.emplace_back(path);
    }
}

void RecentFolders::remember(const fs::path &folder) {
    folders.erase(std::remove(folders.begin(), folders.end(), folder), folders.end());
    folders.insert(folders.begin(), folder);
    if (folders.size() > limit)
        folders.resize(limit);

    std::string contents;
    for (const auto &entry : folders) {
        g_autofree char *uri = g_filename_to_uri(entry.c_str(), nullptr, nullptr);
        if (uri) {
            contents += uri;
            contents += '\n';
        }
    }
    g_autoptr(GError) error = nullptr;
    if (g_mkdir_with_parents(file.parent_path().c_str(), 0700) != 0)
        g_warning("Could not create the recent folders directory: %s", g_strerror(errno));
    else if (!g_file_set_contents(file.c_str(), contents.c_str(), contents.size(), &error))
        g_warning("Could not save recent folders: %s", error->message);
}
