#include "local_link.hpp"
#include <glib.h>
#include <set>

std::optional<LocalLink> local_link(const std::string &url) {
    auto hash = url.find('#');
    auto raw = url.substr(0, std::min(hash, url.find('?')));
    auto fragment = hash == url.npos ? std::string() : url.substr(hash + 1);
    g_autofree char *path = g_uri_unescape_string(raw.c_str(), nullptr);
    g_autofree char *anchor = g_uri_unescape_string(fragment.c_str(), nullptr);
    if (!path || !anchor)
        return std::nullopt;
    return LocalLink{path, anchor};
}

int heading_offset(const std::vector<Heading> &headings, const std::string &fragment) {
    std::set<std::string> seen;
    for (const auto &heading : headings) {
        std::string base;
        for (const char *p = heading.title.c_str(); *p; p = g_utf8_next_char(p)) {
            auto c = g_utf8_get_char(p);
            if (g_unichar_isspace(c))
                base += '-';
            else if (g_unichar_isalnum(c) || g_unichar_ismark(c) || c == '-' || c == '_') {
                char bytes[6];
                auto n = g_unichar_to_utf8(g_unichar_tolower(c), bytes);
                base.append(bytes, n);
            }
        }
        auto slug = base;
        for (int suffix = 1; !seen.insert(slug).second; ++suffix)
            slug = base + "-" + std::to_string(suffix);
        if (slug == fragment)
            return heading.offset;
    }
    return -1;
}
