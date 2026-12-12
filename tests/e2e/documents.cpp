#include "driver.hpp"
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <string>

// Force a distinct revision even when both writes fall in one filesystem clock tick.
static void external_edit(const std::filesystem::path &file, const std::string &bytes) {
    auto previous = std::filesystem::last_write_time(file);
    write_file(file, bytes);
    std::filesystem::last_write_time(file, previous + std::chrono::seconds(3));
}

TEST_CASE("Reopening a changed file reloads clean text and protects a draft", "[documents][reload]") {
    Workspace workspace;
    auto file = workspace.create("note.md", "original");
    App app;
    app.open(file);
    external_edit(file, "revised");
    app.click("note.md");
    app.expect_text("revised");

    app.type("draft ");
    app.expect_text("draft revised");
    external_edit(file, "latest");
    app.click("note.md");
    app.expect_dialog();
    app.click("Cancel");
    app.expect_no_dialog();
    app.expect_text("draft revised");
    REQUIRE(read_file(file) == "latest");

    app.click("note.md");
    app.expect_dialog();
    app.click("Discard");
    app.expect_no_dialog();
    app.expect_text("latest");
    REQUIRE(read_file(file) == "latest");
}

TEST_CASE("Save preserves local edits when the original changes on disk", "[documents][save]") {
    Workspace workspace;
    auto file = workspace.create("note.md", "original");
    auto moved = workspace.path("moved.md");
    App app;
    app.open(file);
    app.type("draft ");
    app.expect_text("draft original");
    SECTION("Another program replaced the contents") {
        external_edit(file, "external");
        app.press("ctrl+s");
        app.expect_dialog();
        REQUIRE(read_file(file) == "external");
    }
    SECTION("Another program renamed the file") {
        std::filesystem::rename(file, moved);
        app.press("ctrl+s");
        app.expect_dialog();
        REQUIRE_FALSE(std::filesystem::exists(file));
        REQUIRE(read_file(moved) == "original");
    }
    app.press("Escape");
    app.expect_no_dialog();
    app.expect_text("draft original");
}

TEST_CASE("Opening a second file cancels the first document's Save As", "[documents][save-as]") {
    Workspace workspace;
    auto first = workspace.create("first.md", "first");
    auto second = workspace.create("second.md", "second");
    App app;
    app.open(first);
    app.press("ctrl+shift+s");
    app.expect_dialog();
    app.press("ctrl+a");
    app.type("copy.md");
    app.open(second);
    app.expect_no_dialog();
    app.focus(second);
    REQUIRE(app.window_count() == 1);
    app.expect_text("second");
    REQUIRE_FALSE(std::filesystem::exists(workspace.path("copy.md")));
    REQUIRE(read_file(first) == "first");
}

TEST_CASE("A new document uses its chosen name for subsequent saves", "[documents][save-as]") {
    Workspace workspace;
    auto original = workspace.create("original.md", "untouched");
    auto created = workspace.path("created.md");
    App app;
    app.open(original);
    app.press("ctrl+n");
    app.expect_text("");
    app.type("new");
    app.press("ctrl+s");
    app.expect_dialog();
    app.press("ctrl+a");
    app.type("created.md");
    app.press("Return");
    app.expect_no_dialog();
    // The file can exist briefly before the editor has finished writing it.
    app.focus(created);
    REQUIRE(read_file(created) == "new");
    app.press("ctrl+End");
    app.type(" text");
    app.save(created, "new text");
    REQUIRE(read_file(original) == "untouched");
}

TEST_CASE("A multi-file launch keeps each window's edits and file format separate", "[documents][windows]") {
    Workspace workspace;
    const std::string bom = "\xef\xbb\xbf";
    auto first = workspace.create("first.md", bom + "one\r\ncafé\r\n");
    auto second = workspace.create("second.md", "two\rthree\nfour\r\n");
    App app;
    app.open({first, second});
    app.focus(first);
    app.type("a ");
    app.expect_text("a one\ncafé\n");
    app.focus(second);
    REQUIRE(app.window_count() == 2);
    app.type("b ");
    app.save(second, "b two\rthree\nfour\r\n");
    REQUIRE(read_file(first) == bom + "one\r\ncafé\r\n");
    app.focus(first);
    app.save(first, bom + "a one\r\ncafé\r\n");
    REQUIRE(read_file(second) == "b two\rthree\nfour\r\n");
}

TEST_CASE("Closing a draft can be canceled and retried with Save", "[documents][close]") {
    Workspace workspace;
    auto file = workspace.create("close.md", "text");
    App app;
    app.open(file);
    app.type("draft ");
    app.expect_text("draft text");
    app.click("Close");
    app.expect_dialog();
    app.click("Cancel");
    app.expect_no_dialog();
    REQUIRE(read_file(file) == "text");
    app.click("Close");
    app.expect_dialog();
    app.click("Save");
    app.expect_exit();
    REQUIRE(read_file(file) == "draft text");
}
