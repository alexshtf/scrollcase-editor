#include "text_index.hpp"
#include <algorithm>
#include <glib.h>

void TextIndex::index_text(const std::string &text) {
    bytes.clear();
    for (auto p = text.c_str(); *p; p = g_utf8_next_char(p))
        bytes.push_back(p - text.c_str());
    bytes.push_back(text.size());
}

SourceOffset TextIndex::source(ByteOffset byte) const {
    return {int(std::lower_bound(bytes.begin(), bytes.end(), byte.value) - bytes.begin())};
}

void TextIndex::append_anchor(ProjectionOffset position) {
    // Append in projection order so all previously recorded anchors precede this one.
    anchors.push_back(position.without_anchors(anchors.size()).value);
}

ProjectionOffset TextIndex::project(SourceOffset source, Side side) const {
    auto end = side == Side::BeforeAnchors
                   ? std::lower_bound(anchors.begin(), anchors.end(), source.value)
                   : std::upper_bound(anchors.begin(), anchors.end(), source.value);
    return {source.value + int(end - anchors.begin())};
}
