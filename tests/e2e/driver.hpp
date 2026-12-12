#pragma once

#include <filesystem>
#include <initializer_list>
#include <memory>
#include <string>

namespace fs = std::filesystem;
std::string read_file(const fs::path &file);
void write_file(const fs::path &file, const std::string &bytes);

class Workspace {
    fs::path root;

  public:
    Workspace();
    ~Workspace();
    Workspace(const Workspace &) = delete;
    Workspace &operator=(const Workspace &) = delete;
    fs::path path(const std::string &name) const { return root / name; }
    fs::path create(const std::string &name, const std::string &bytes) const;
};

// All observations come from the running application, the desktop or the filesystem.
class App {
    struct Driver;
    std::unique_ptr<Driver> driver;

  public:
    App();
    ~App();
    void open(std::initializer_list<fs::path> paths);
    void open(const fs::path &file) { open({file}); }
    void focus(const fs::path &file);
    int window_count();
    void expect_dialog();
    void expect_no_dialog();
    void expect_exit();
    void press(const std::string &chord);
    void type(const std::string &ascii);
    void paste(const std::string &text);
    void expect_clipboard(const std::string &text);
    void expect_text(const std::string &text);
    void click(const std::string &button);
    void expect_button(const std::string &button);
    void expect_preview(const std::string &label, int width = 0);
    void click_preview(const std::string &label, double x = .5, double y = .5);
    void click_prose();
    void save(const fs::path &file, const std::string &bytes);
};
