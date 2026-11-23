#include "file_format.hpp"
#include <algorithm>
#include <array>

std::string FileFormat::decode(std::string bytes) {
    bom = bytes.compare(0, 3, "\xef\xbb\xbf") == 0;
    if (bom)
        bytes.erase(0, 3);
    mixed.clear();
    preferred = Ending::lf;
    if (bytes.find('\r') == bytes.npos)
        return bytes;
    std::array<size_t, 3> counts{};
    size_t write = 0;
    for (size_t i = 0; i < bytes.size(); ++i) {
        char c = bytes[i];
        if (c != '\n' && c != '\r') {
            bytes[write++] = c;
            continue;
        }
        Ending ending = Ending::lf;
        if (c == '\r') {
            ending = Ending::cr;
            if (i + 1 < bytes.size() && bytes[i + 1] == '\n') {
                ending = Ending::crlf;
                ++i;
            }
        }
        mixed.push_back(ending);
        ++counts[static_cast<size_t>(ending)];
        bytes[write++] = '\n';
    }
    bytes.resize(write);
    auto most = std::max_element(counts.begin(), counts.end());
    preferred = static_cast<Ending>(most - counts.begin());
    if (*most == mixed.size())
        mixed.clear();
    return bytes;
}

std::string FileFormat::encode(const std::string &text, const std::string &baseline) const {
    std::string bytes = bom ? "\xef\xbb\xbf" : "";
    if (mixed.empty() && preferred == Ending::lf)
        return bytes + text;
    size_t prefix = 0, suffix = 0;
    auto lines = size_t(std::count(text.begin(), text.end(), '\n'));
    if (!mixed.empty()) {
        auto same = std::mismatch(text.begin(), text.end(), baseline.begin(), baseline.end()).first;
        prefix = std::count(text.begin(), same, '\n');
        auto new_end = text.end(), old_end = baseline.end();
        size_t matched = same - text.begin();
        while (new_end > same && size_t(old_end - baseline.begin()) > matched &&
               new_end[-1] == old_end[-1]) {
            suffix += new_end[-1] == '\n';
            --new_end;
            --old_end;
        }
    }
    bytes.reserve(bytes.size() + text.size() + lines);
    size_t line = 0;
    for (char c : text) {
        if (c != '\n') {
            bytes += c;
            continue;
        }
        Ending ending = preferred;
        if (!mixed.empty()) {
            if (line >= lines - suffix)
                ending = mixed[mixed.size() - (lines - line)];
            else if (line < mixed.size() - suffix)
                ending = mixed[line];
            else if (prefix)
                ending = mixed[prefix - 1];
        }
        // A bare CR followed immediately by an LF would decode as one line break.
        if (ending != Ending::lf || (!bytes.empty() && bytes.back() == '\r'))
            bytes += '\r';
        if (ending != Ending::cr)
            bytes += '\n';
        ++line;
    }
    return bytes;
}
void FileFormat::saved(const std::string &bytes) {
    if (!mixed.empty())
        decode(bytes);
}
