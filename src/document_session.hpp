#pragma once
#include "file_format.hpp"
#include <filesystem>
#include <string>

// The last successfully loaded or saved document. Edits live in the editor.
class DocumentSession {
  public:
    const std::filesystem::path &path() const {
        return active_path;
    }
    const std::string &saved_text() const {
        return baseline;
    }
    bool same_revision() const;
    void load(const std::filesystem::path &absolute);
    void save(const std::filesystem::path &dest, std::string text);
    void renamed(const std::filesystem::path &original, const std::filesystem::path &dest);

  private:
    std::filesystem::path active_path;
    std::string baseline, etag;
    FileFormat format;
};
