#pragma once
#include "markdown.hpp"
#include <optional>

struct LocalLink {
    std::string path, fragment;
};
std::optional<LocalLink> local_link(const std::string &url);
int heading_offset(const std::vector<Heading> &headings, const std::string &fragment);
