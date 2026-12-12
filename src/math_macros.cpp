#include "math_macros.hpp"
#include <nlohmann/json.hpp>
#include <charconv>

using Json = nlohmann::json;

const char MathMacros::defaults[] = R"json({
  "shortcut": "Tab",
  "macros": [
    { "trigger": "v([a-z])", "template": "\\boldsymbol $1" },
    { "trigger": "m([A-Z])", "template": "\\boldsymbol $1" },
    { "trigger": "nrm",      "template": "\\| $0\\|" }
  ]
}
)json";

// Accept both GTK accelerators and the modifier+key spelling used in menus.
static bool parse_shortcut(const Json &value, guint &key, GdkModifierType &modifiers) {
    if (!value.is_string())
        return false;
    auto name = value.get<std::string>();
    if (name.find('\0') != name.npos)
        return false;
    std::string prefix;
    for (auto plus = name.find('+'); plus != name.npos && plus > 0; plus = name.find('+')) {
        prefix += "<" + name.substr(0, plus) + ">";
        name.erase(0, plus + 1);
    }
    if (name.size() == 1 && g_ascii_ispunct(name[0]))
        name = gdk_keyval_name(gdk_unicode_to_keyval(name[0]));
    return gtk_accelerator_parse((prefix + name).c_str(), &key, &modifiers) && key;
}

MathMacros MathMacros::parse(const std::string &text) {
    Json json;
    try {
        json = Json::parse(text);
    } catch (const Json::parse_error &e) {
        throw MacroConfigError(e.what(), e.byte - 1);
    } catch (const Json::exception &e) {
        throw MacroConfigError(e.what());
    }
    if (!json.is_object() || !json.contains("macros") || !json["macros"].is_array())
        throw MacroConfigError("Expected a JSON object with a “macros” array.");

    MathMacros result;
    if (json.contains("shortcut") && !parse_shortcut(json["shortcut"], result.key, result.modifiers))
        throw MacroConfigError("Use a shortcut such as “Tab” or “Alt+/”.", text.find("\"shortcut\""));
    static const std::regex placeholder(R"(\$(\$|[0-9]+))");
    for (const auto &entry : json["macros"]) {
        auto label = "Macro " + std::to_string(result.rules.size() + 1);
        if (!entry.is_object() || !entry.contains("trigger") || !entry["trigger"].is_string() ||
            !entry.contains("template") || !entry["template"].is_string())
            throw MacroConfigError(label + " needs a string “trigger” and a string “template”.");
        const auto &pattern = entry["trigger"].get_ref<const std::string &>();
        const auto &replacement = entry["template"].get_ref<const std::string &>();
        auto fail = [&](const std::string &reason) {
            return MacroConfigError(label + " (“" + pattern + "”): " + reason, text.find(entry["trigger"].dump()));
        };
        if (pattern.empty() || pattern.find('\0') != pattern.npos || replacement.find('\0') != replacement.npos)
            throw fail("Provide a nonempty trigger and use text without NUL characters.");
        Rule rule;
        try {
            rule.trigger = std::regex(pattern);
        } catch (const std::regex_error &e) {
            throw fail(e.what());
        }
        size_t start = 0;
        bool has_cursor = false;
        for (std::sregex_iterator it(replacement.begin(), replacement.end(), placeholder), end; it != end; ++it) {
            const auto &token = *it;
            std::string literal = replacement.substr(start, token.position() - start);
            start = token.position() + token.length();
            int capture = -1;
            if (token[1] == "$") {
                literal += '$';
            } else {
                auto first = replacement.data() + token.position(1);
                auto number = std::from_chars(first, first + token.length(1), capture);
                if (number.ec != std::errc{} || size_t(capture) > rule.trigger.mark_count())
                    throw fail("The trigger has no capture " + token.str() + ".");
                if (capture == 0 && has_cursor)
                    throw fail("Use a single $0 to place the cursor.");
                has_cursor |= capture == 0;
            }
            rule.parts.push_back({std::move(literal), capture});
        }
        rule.parts.push_back({replacement.substr(start), -1});
        result.rules.push_back(std::move(rule));
    }
    return result;
}

std::optional<MathMacros::Expansion> MathMacros::expand(const std::string &source, int caret, Range body) const {
    if (!body.contains_caret(caret) || (body.contains_byte(caret) && g_ascii_isalpha(source[caret])))
        return {};
    int name = caret;
    while (name > body.start && g_ascii_isalpha(source[name - 1]))
        --name;
    int first_slash = name;
    while (first_slash > body.start && source[first_slash - 1] == '\\')
        --first_slash;
    if (name == caret || (name - first_slash) % 2 == 0)
        return {};
    std::smatch match;
    for (const auto &rule : rules) {
        if (!std::regex_match(source.begin() + name, source.begin() + caret, match, rule.trigger))
            continue;
        Expansion expansion{{name - 1, caret}, {}, -1};
        for (const auto &part : rule.parts) {
            expansion.text += part.literal;
            if (part.capture == 0)
                expansion.cursor = expansion.text.size();
            else if (part.capture > 0)
                expansion.text += match[part.capture];
        }
        if (expansion.cursor < 0)
            expansion.cursor = expansion.text.size();
        return expansion;
    }
    return {};
}
