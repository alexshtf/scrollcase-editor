#include "driver.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

TEST_CASE("Typing an unfinished math style recovers as soon as it has a body", "[rendering][math]") {
    Workspace workspace;
    const std::string formula = "$$\nx+1\n$$";
    auto file = workspace.create("formula.md", "Intro\n\n" + formula + "\n\nAfter");
    App app;
    app.open(file);
    app.click_preview(formula);
    app.press("ctrl+a");
    app.type("\\displaystyle");
    // Write folds the blank lines next to a display equation.
    app.expect_text("Intro\n$$\n\\displaystyle\n$$\nAfter");
    app.type(" x");
    app.expect_preview("$$\n\\displaystyle x\n$$");
    app.save(file, "Intro\n\n$$\n\\displaystyle x\n$$\n\nAfter");
}

TEST_CASE("Deleting a live preview preserves the equation", "[rendering][math]") {
    bool backspace = GENERATE(false, true);
    CAPTURE(backspace);
    Workspace workspace;
    const std::string formula = "$$\nx+1\n$$";
    auto original = "Intro\n\n" + formula + "\n\nAfter";
    auto file = workspace.create("delete.md", original);
    App app;
    app.open(file);
    app.click_preview(formula);
    app.expect_text("Intro\n" + formula + "\nAfter");
    app.press("End");
    app.press("Right");
    app.press("Right");
    app.press("Right");
    if (backspace)
        app.press("Right");
    app.press(backspace ? "BackSpace" : "Delete");
    app.save(file, original);
    app.expect_preview(formula);
}

TEST_CASE("A formula can define a command again after zooming", "[rendering][math]") {
    Workspace workspace;
    const std::string formula = "$$\n\\newcommand{\\foo}{x}\\foo + y\n$$";
    auto file = workspace.create("definition.md", "Intro\n\n" + formula);
    App app;
    app.open(file);
    app.expect_preview(formula);
    app.press("ctrl+equal");
    app.expect_button("110%");
    app.expect_preview(formula);
    // Force a fresh preview so an old drawing cannot satisfy this check.
    app.press("ctrl+slash");
    app.expect_text("Intro\n\n" + formula);
    app.press("ctrl+slash");
    app.expect_preview(formula);
}

TEST_CASE("Tab expands a math macro in one undo step and positions the caret", "[rendering][math][macro]") {
    Workspace workspace;
    const std::string formula = "$$\nx\n$$";
    auto file = workspace.create("vector.md", "Intro\n\n" + formula + "\n\nAfter");
    App app;
    app.open(file);
    app.click_preview(formula);
    app.press("ctrl+a");
    app.type("\\vx");
    app.press("Tab");
    app.expect_preview("$$\n\\boldsymbol x\n$$");
    app.press("ctrl+z");
    app.expect_text("Intro\n$$\n\\vx\n$$\nAfter");
    app.press("Tab");
    app.type("_t");
    app.save(file, "Intro\n\n$$\n\\boldsymbol x_t\n$$\n\nAfter");
}

TEST_CASE("A heading ending with a bare email leaves earlier paragraphs visible", "[rendering]") {
    Workspace workspace;
    auto file = workspace.create("heading.md", "Before\n\n# Contact me at a@example.org\n\nAfter");
    App app;
    app.open(file);
    app.expect_text("Before\n\nContact me at a@example.org\n\nAfter");
}

TEST_CASE("A price before a formula stays visible as prose", "[rendering][math]") {
    Workspace workspace;
    auto file = workspace.create("cost.md", "Costs $5. Let $x$ be time.");
    App app;
    app.open(file);
    app.expect_preview("$x$");
    app.expect_text("Costs $5. Let  be time.");
}

TEST_CASE("A reference image follows its changed destination and undo", "[rendering][images]") {
    Workspace workspace;
    for (auto width : {"30", "90"})
        workspace.create(std::string(width) + ".svg",
                         std::string("<svg xmlns='http://www.w3.org/2000/svg' width='") + width +
                         "' height='20'><rect width='100%' height='20'/></svg>");
    auto file = workspace.create("image.md", "Intro\n\n![plot][ref]\n\n[ref]: 30.svg");
    App app;
    app.open(file);
    app.expect_preview("plot", 30);
    app.press("ctrl+slash");
    app.press("ctrl+End");
    app.press("shift+Home");
    app.paste("[ref]: 90.svg");
    app.expect_text("Intro\n\n![plot][ref]\n\n[ref]: 90.svg");
    app.press("ctrl+slash");
    app.expect_preview("plot", 90);
    app.press("ctrl+z");
    app.expect_preview("plot", 30);
}

TEST_CASE("Moving focus from a table into prose keeps the cell edit", "[rendering][table]") {
    Workspace workspace;
    const std::string table = "| A | B |\n|---|---|\n| 1 | 2 |";
    const std::string edited = "| A | B |\n|---|---|\n| 7 | 2 |";
    auto file = workspace.create("table.md", "Intro\n\n" + table + "\n\nAfter");
    App app;
    app.open(file);
    app.click_preview(table, .25, .84);
    app.type("7");
    app.expect_preview(edited);
    app.click_prose();
    app.press("ctrl+End");
    app.type("!");
    app.save(file, "Intro\n\n" + edited + "\n\nAfter!");
}
