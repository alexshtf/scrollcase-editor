#pragma once
#include <string>
#include <vector>

class FileFormat {
  public:
    std::string decode(std::string bytes);
    std::string encode(const std::string &text, const std::string &baseline) const;
    void saved(const std::string &bytes);

  private:
    enum class Ending { lf, crlf, cr };
    bool bom = false;
    Ending preferred = Ending::lf;
    std::vector<Ending> mixed;
};
