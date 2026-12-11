#pragma once
#include "markdown.hpp"
#include <gtk/gtk.h>
#include <regex>
#include <stdexcept>

struct MacroConfigError : std::runtime_error {
    size_t byte;
    MacroConfigError(const std::string &message, size_t byte = std::string::npos)
        : std::runtime_error(message), byte(byte) {}
};

class MathMacros {
  public:
    static const char defaults[];
    static MathMacros parse(const std::string &json);
    guint key = GDK_KEY_Tab;
    GdkModifierType modifiers{};
    struct Expansion {
        Range trigger;
        std::string text;
        int cursor; // UTF-8 byte offset within the replacement.
    };
    std::optional<Expansion> expand(const std::string &source, int caret, Range body) const;

  private:
    struct Part {
        std::string literal;
        int capture; // Append this capture after the literal. Zero places the caret.
    };
    struct Rule {
        std::regex trigger;
        std::vector<Part> parts;
    };
    std::vector<Rule> rules;
};
