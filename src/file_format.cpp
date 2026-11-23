#include "file_format.hpp"

std::string FileFormat::decode(std::string value) {
    bom = value.compare(0, 3, "\xef\xbb\xbf") == 0;
    if (bom)
        value.erase(0, 3);
    crlf = value.find("\r\n") != value.npos;
    if (crlf) {
        std::string normalized;
        normalized.reserve(value.size());
        for (size_t i = 0; i < value.size(); ++i)
            if (value[i] != '\r' || i + 1 >= value.size() || value[i + 1] != '\n')
                normalized += value[i];
        value.swap(normalized);
    }
    return value;
}

std::string FileFormat::encode(const std::string &raw) const {
    std::string bytes = bom ? "\xef\xbb\xbf" : "";
    if (crlf) {
        for (char c : raw) {
            if (c == '\n')
                bytes += '\r';
            bytes += c;
        }
    } else
        bytes += raw;
    return bytes;
}
