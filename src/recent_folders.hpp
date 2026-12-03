#pragma once
#include <filesystem>
#include <vector>

class RecentFolders {
  public:
    RecentFolders();
    const std::vector<std::filesystem::path> &entries() const { return folders; }
    void remember(const std::filesystem::path &folder);

  private:
    static constexpr size_t limit = 10;
    std::filesystem::path file;
    std::vector<std::filesystem::path> folders;
};
