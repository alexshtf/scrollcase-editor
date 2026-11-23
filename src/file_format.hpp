#pragma once
#include <string>

class FileFormat {
  public:
    std::string decode(std::string bytes);
    std::string encode(const std::string &text) const;

  private:
    bool bom = false, crlf = false;
};
