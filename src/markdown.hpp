#pragma once
#include <optional>
#include <string>
#include <vector>

// All offsets are UTF-8 bytes in the unchanged Markdown file.
struct Range {
    int a = 0, b = 0;
    bool contains(int p) const {
        return a <= p && p <= b;
    }
};
struct Span {
    Range range;
    std::string style;
};
struct Syntax {
    Range range, owner;
};
enum class Kind { InlineMath, DisplayMath, Picture, Table, Rule, Bullet, Task, Literal };
struct Object {
    Range range;
    Kind kind;
    std::string value;
    std::vector<std::vector<std::string>> cells;
    std::string align;
    std::vector<std::vector<Range>> cell_ranges;
    bool quoted = false;
    int preview_offset = -1;
    Range math_body{-1, -1};
    Range display_lines{};
    std::string description{};
    std::vector<int> row_ends{};
};
struct CodeBlock {
    Range range, body, language;
    std::string id;
    bool fenced;
    unsigned quote_depth = 0;
    std::optional<std::string> literal{}; // Front matter also has a panel, but is not a code block.
};
struct Heading {
    int offset, level;
    std::string title;
};
struct Document {
    std::vector<Span> spans;
    std::vector<Span> links;
    std::vector<Syntax> syntax;
    std::vector<Object> objects;
    std::vector<Range> math_input; // TeX bodies, including equations still being typed.
    std::vector<CodeBlock> code;
    std::vector<Range> block_spacing;
    std::vector<Heading> headings;
};
Document parse_markdown(const std::string &source);
