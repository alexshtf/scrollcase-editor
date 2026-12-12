#pragma once
#include "markdown.hpp"
#include "math_macros.hpp"
#include "visual.hpp"
#include <gtksourceview/gtksource.h>
#include <functional>
#include <map>
#include <unordered_map>

class Editor {
  public:
    GtkSourceBuffer *buffer;
    GtkWidget *view;
    GtkWidget *pane;
    GtkWidget *languages;
    Document doc;
    std::string folder, workspace;
    std::function<void(const std::string &)> open_link;
    bool source = false;
    std::function<void(bool)> updated;
    Editor();
    ~Editor();
    void load(const std::string &text, const std::string &base);
    std::string text() const;
    void toggle();
    GtkTextBuffer *active_buffer() const {
        return source ? history : GTK_TEXT_BUFFER(buffer);
    }
    GtkWidget *active_view() const {
        return source ? source_view : view;
    }
    GtkSourceBuffer *source_buffer() const {
        return GTK_SOURCE_BUFFER(history);
    }
    int zoom_percent() const {
        return zoom;
    }
    void set_zoom(int percent);
    void set_fonts(std::string prose, std::string code);
    void set_location(const std::string &base, const std::string &root);
    void refresh_asset_previews();
    const std::string &prose_font() const {
        return prose_family;
    }
    const std::string &code_font() const {
        return code_family;
    }
    using SelectionBookmark = std::function<std::optional<Range>()>;
    SelectionBookmark bookmark_selection();
    void replace(Range, const std::string &, int cursor = -1);
    void set_math_macros(MathMacros macros);
    std::string math_macro_shortcut_label() const;
    bool expand_math_macro();
    void add_context_menu(GMenuModel *section);
    void select_lines();
    void duplicate();
    void delete_lines();
    void move_lines(bool down);
    void jump(int byte);
    std::string selected_text();
    bool find(GtkSourceSearchContext *source_search, bool forward);
    std::function<void()> remember_selection();
    void format(const std::string &before, const std::string &after, bool prefix = false);
    void queue(bool changed);
    void refresh();
    void undo(bool redo);
    void draw_rules(GtkSnapshot *);
    void resized(int);
    void sync_theme();
    bool indent_code(bool outdent = false);
    bool enter();
    void change_language();

  private:
    GtkTextBuffer *history;
    MathMacros math_macros;
    GtkShortcut *math_shortcut;
    GtkWidget *stack, *source_view, *write_overlay;
    GtkCssProvider *zoom_css;
    std::string prose_family = "Noto Serif", code_family = "DejaVu Sans Mono";
    int column = 150;
    int copy_gutter = 0;
    bool geometry_changed = true;
    int zoom = 100, byte_cursor = 0;
    struct Decoration {
        enum Style { Panel, FencedPanel, HeadingRule, QuoteBar } style;
        GtkTextMark *start = nullptr, *end = nullptr;
        bool draw_when_empty = false;
    };
    std::vector<Decoration> decorations;
    std::map<size_t, GtkWidget *> copy_buttons;
    guint pending_buttons = 0;
    void queue_copy_buttons();
    void update_copy_buttons();
    void copy_code(GtkWidget *button);
    void update_decorations();
    void trim_decorations(size_t count);
    bool projection_stale = false;
    GtkTextIter from_source_offset(int offset) const;
    struct Preview {
        Range range;
        Kind kind;
        int offset;
        int width;
        bool replaces_source;
        Visual image;
        std::string key;
        std::string description{};
    };
    std::vector<GtkTextChildAnchor *> anchors;
    std::vector<int> anchor_bytes;
    std::unordered_map<std::string, Visual> pictures;
    void clear_anchors();
    void synchronize_projection();
    void index_anchors();
    void reconcile(std::vector<Preview> &);
    void mount(const Preview &preview);
    void activate_object(Range, Kind);
    GtkWidget *cell_entry = nullptr;
    guint pending_cell_close = 0;
    void close_cell();
    void edit_cell(GtkWidget *, Range, double, double);
    bool replacing = false;
    void include_previews(GtkTextIter &a, GtkTextIter &b) const;
    Range selection_range();
    Range line_range();
    void select_bytes(Range range);
    std::optional<std::string> empty_fence_prefix;
    bool select_block_contents();
    void copy(bool cut);
    void paste();
    bool erase_code_indent();
    std::shared_ptr<int> document_session = std::make_shared<int>(0);
    int source_offset(GtkTextIter) const;
    std::vector<int> offsets;
    std::vector<std::string> language_ids;
    std::string contents;
    int active_code = -1, last_width = -1;
    std::vector<int> active_signature;
    guint pending = 0;
    bool changed = true, refreshing = false, force = true, dark = false, theme_initialized = false;
    GtkTextIter iter(int byte) const;
    int byte(GtkTextIter at) const;
    GtkTextTag *named(const std::string &name) const;
    void apply(GtkTextTag *, Range);
    struct Token {
        int start, end;
        GtkTextTag *tag;
    };
    std::unordered_map<std::string, std::vector<Token>> tokens;
    static GtkSourceLanguage *language(std::string id);
    void color_code(const CodeBlock &);
};
