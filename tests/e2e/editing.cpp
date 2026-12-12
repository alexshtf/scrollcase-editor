#include "driver.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <random>
#include <string>

TEST_CASE("Ctrl+A in an empty code block preserves both fences", "[editing][code]") {
    bool source = GENERATE(false, true);
    CAPTURE(source);
    Workspace workspace;
    auto file = workspace.create("example.md", "~~~python\n~~~\n");
    App app;
    app.open(file);
    if (source)
        app.press("ctrl+slash");
    app.press("ctrl+a");
    app.type("abc");
    app.save(file, "~~~python\nabc\n~~~\n");
}

TEST_CASE("Unicode selection, clipboard and undo survive mode changes", "[editing][clipboard]") {
    Workspace workspace;
    auto file = workspace.create("notes.md", "Résumé\n次");
    App app;
    app.open(file);
    app.press("shift+End");
    app.press("ctrl+c");
    app.expect_clipboard("Résumé");
    app.press("ctrl+slash");
    app.press("ctrl+x");
    app.expect_text("\n次");
    app.press("ctrl+End");
    app.press("ctrl+v");
    app.expect_text("\n次Résumé");
    app.press("ctrl+slash");
    app.press("ctrl+z");
    app.expect_text("\n次");
    app.press("ctrl+shift+z");
    app.expect_text("\n次Résumé");
    app.save(file, "\n次Résumé");
}

TEST_CASE("Bold wraps just the selected line of pasted text", "[editing][clipboard]") {
    Workspace workspace;
    auto file = workspace.create("paste.md", "replace me");
    App app;
    app.open(file);
    app.press("ctrl+a");
    app.paste("first\r\ncafé\rlast");
    app.expect_text("first\ncafé\nlast");
    app.press("ctrl+Home");
    app.press("Down");
    app.press("Home");
    app.press("shift+End");
    app.press("ctrl+b");
    app.save(file, "first\n**café**\nlast");
}

TEST_CASE("Find next selects a match inside a rendered formula", "[editing][find]") {
    Workspace workspace;
    auto file = workspace.create("find.md", "term\n\nA $term + 1$ here.");
    App app;
    app.open(file);
    app.expect_preview("$term + 1$");
    app.press("shift+End");
    app.press("ctrl+f");
    app.press("F3");
    app.press("Escape");
    app.type("x");
    app.save(file, "term\n\nA $x + 1$ here.");
}

TEST_CASE("Enter continues the numbering and exits an empty list item", "[editing][list]") {
    Workspace workspace;
    auto file = workspace.create("list.md", "009) one");
    App app;
    app.open(file);
    app.press("End");
    app.press("Return");
    app.type("two");
    app.press("Return");
    app.press("Return");
    app.type("done");
    app.save(file, "009) one\n010) two\ndone");
}

TEST_CASE("Editing at the end of a long document keeps the caret across modes", "[editing][navigation]") {
    Workspace workspace;
    std::string body;
    for (int i = 0; i < 150; ++i)
        body += "Paragraph " + std::to_string(i) + "\n\n";
    auto file = workspace.create("long.md", body + "Last line");
    App app;
    app.open(file);
    app.press("ctrl+End");
    app.type("!");
    app.press("ctrl+slash");
    app.press("shift+Home");
    app.press("ctrl+c");
    app.expect_clipboard("Last line!");
    app.save(file, body + "Last line!");
}

TEST_CASE("Interleaved keystrokes keep the same caret and text across modes", "[editing][stress]") {
    Workspace workspace;
    std::string expected = "abc";
    auto file = workspace.create("sequence.md", expected);
    App app;
    app.open(file);
    std::mt19937 keys(1729);
    std::size_t cursor = 0;
    for (int step = 1; step <= 32; ++step) {
        CAPTURE(step, cursor, expected);
        auto action = keys() % 6;
        if (action == 0 && cursor > 0) {
            app.press("Left");
            --cursor;
        } else if (action == 1 && cursor < expected.size()) {
            app.press("Right");
            ++cursor;
        } else if (action == 2 && cursor > 0) {
            app.press("BackSpace");
            expected.erase(--cursor, 1);
        } else if (action == 3 && cursor < expected.size()) {
            app.press("Delete");
            expected.erase(cursor, 1);
        } else {
            std::string letter(1, 'a' + keys() % 26);
            app.type(letter);
            expected.insert(cursor++, letter);
        }
        if (step % 8 == 0) {
            app.expect_text(expected);
            app.press("ctrl+slash");
        }
    }
    app.save(file, expected);
}
