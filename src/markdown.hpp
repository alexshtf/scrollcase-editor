#pragma once
#include <optional>
#include <string>
#include <variant>
#include <vector>

// Offsets count UTF-8 bytes in the normalized Markdown. A caret can sit just
// past the last byte of a range, even when the range is empty.
struct Range {
    int start = 0, end = 0;
    constexpr int length() const {
        return end - start;
    }
    constexpr bool empty() const {
        return start >= end;
    }
    constexpr bool contains_byte(int offset) const {
        return start <= offset && offset < end;
    }
    constexpr bool contains_caret(int offset) const {
        return start <= offset && offset <= end;
    }
};
struct Span {
    Range range;
    std::string style;
};
struct Syntax {
    Range range, owner;
};
struct Equation {
    std::string tex;
    Range body; // Editable source, excluding delimiters and their empty lines.
};
struct InlineMath : Equation {
    int heading_level = 0;
};
struct DisplayMath : Equation {
    std::optional<Range> lines; // Whole lines to fold for a standalone display.
};
struct Image {
    std::string destination, description;
};
struct Table {
    struct Cell {
        std::string text;
        std::optional<Range> source; // cmark pads short rows with implicit cells.
    };
    struct Row {
        int end;
        std::vector<Cell> cells;
    };
    std::string align;
    std::vector<Row> rows;
};
struct Rule {};
struct Bullet {};
struct Task {
    bool checked;
};
struct Literal {
    std::string text;
};
struct Object {
    using Content = std::variant<InlineMath, DisplayMath, Image, Table, Rule, Bullet, Task, Literal>;
    Range range;
    Content content;
    bool quoted = false;
    int preview_offset = range.start;
    template <class T> const T *as() const {
        return std::get_if<T>(&content);
    }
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
