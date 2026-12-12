#include "../src/document_session.hpp"
#include <glib.h>
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

static std::string read(const fs::path &file) {
    std::ifstream input(file, std::ios::binary);
    assert(input);
    return {std::istreambuf_iterator<char>(input), {}};
}

template <typename Operation>
static void expect_failure(Operation operation) {
    try {
        operation();
    } catch (const std::runtime_error &) {
        return;
    }
    assert(false && "Expected the document operation to fail");
}

static void check_failed_operations(const fs::path &dir) {
    auto file = dir / "note.md";
    auto invalid = dir / "binary.md";
    std::ofstream(file) << "\xef\xbb\xbf" "café\r\nsecond\rthird\n";
    std::ofstream(invalid) << "binary" << '\0' << "data";
    DocumentSession session;
    session.load(file);
    expect_failure([&] { session.load(invalid); });
    expect_failure([&] { session.load(dir); });
    expect_failure([&] { session.save(dir / "missing" / "copy.md", "unsaved"); });
    assert(session.path() == file && session.saved_text() == "café\nsecond\nthird\n");
    assert(session.same_revision());

    auto renamed = dir / "renamed.md";
    fs::rename(file, renamed);
    session.renamed(file, renamed);
    assert(session.path() == renamed);
    session.save(session.path(), "café\nedited\nthird\n");
    assert(read(renamed) == "\xef\xbb\xbf" "café\r\nedited\rthird\n");
    assert(session.saved_text() == "café\nedited\nthird\n" && session.same_revision());
}

static void check_revision_conflict(const fs::path &dir) {
    auto file = dir / "original.md";
    auto moved = dir / "moved.md";
    auto copy = dir / "copy.md";
    DocumentSession session;
    assert(session.path().empty() && session.saved_text().empty() && !session.same_revision());
    session.save(file, "original");
    session.renamed(moved, copy);
    assert(session.path() == file && session.same_revision());

    auto revision = fs::last_write_time(file);
    std::ofstream(file) << "external";
    fs::last_write_time(file, revision + std::chrono::seconds(3));
    fs::rename(file, moved);
    session.renamed(file, moved);
    assert(!session.same_revision());
    expect_failure([&] { session.save(moved, "local"); });
    assert(read(moved) == "external");
    assert(session.path() == moved && session.saved_text() == "original");

    session.save(copy, "local");
    assert(read(copy) == "local" && read(moved) == "external");
    assert(session.path() == copy && session.saved_text() == "local" && session.same_revision());
    fs::remove(copy);
    expect_failure([&] { session.save(copy, "new edits"); });
    assert(!fs::exists(copy) && !session.same_revision());
    assert(session.path() == copy && session.saved_text() == "local");
}

int main() {
    g_autofree char *dir = g_dir_make_tmp("scrollcase-session-XXXXXX", nullptr);
    assert(dir);
    check_failed_operations(dir);
    check_revision_conflict(dir);
    fs::remove_all(dir);
    std::cout << "Document session checks passed\n";
}
