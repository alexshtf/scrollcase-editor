#pragma once
#include "async_scope.hpp"
#include "markdown.hpp"
#include "math_macros.hpp"
#include "text_index.hpp"
#include "visual.hpp"
#include <gtksourceview/gtksource.h>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_map>
#include <utility>

class Editor {
    GtkSourceBuffer *buffer;
    GtkWidget *view;
    GtkWidget *pane;
    GtkWidget *languages;
    Document doc;
    std::string folder, workspace;
    bool source = false;

  public:
    std::function<void(const std::string &)> open_link;
    std::function<void(const std::string &)> text_changed;
    Editor();
    ~Editor();
    Editor(const Editor &) = delete;
    Editor &operator=(const Editor &) = delete;
    GtkWidget *widget() const { return pane; }
    GtkWidget *language_picker() const { return languages; }
    GtkWidget *write_view() const { return view; }
    GtkSourceBuffer *write_buffer() const { return buffer; }
    const std::string &document_folder() const { return folder; }
    const std::string &asset_root() const { return workspace; }
    const Document &document() {
        ensure_current();
        return doc;
    }
    void load(const std::string &text, const std::string &base);
    std::string text() const;
    const std::string &current_text() {
        ensure_current();
        return contents;
    }
    void toggle();
    bool is_source_mode() const {
        return source;
    }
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
    // The parser and Write buffer can catch up to history independently.
    // In Source mode we keep parsing, but leave Write untouched until toggle().
    struct Revisions {
        std::uint64_t document = 1;
        std::uint64_t parsed = 0;
        std::uint64_t projected = 1;
        bool needs_parse() const { return parsed != document; }
        bool needs_projection() const { return projected != document; }
    } revisions;
    enum class Presentation { Caret, Layout, Restyle };
    Presentation pending_presentation = Presentation::Restyle;
    guint refresh_idle = 0;
    void request_refresh(Presentation work = Presentation::Caret);
    void ensure_current();
    void refresh_projection(bool edited);

    // GTK emits synchronous signals even for changes we make ourselves.
    enum class Origin { Input, Replacement, Projection };
    Origin origin = Origin::Input;
    struct ScopedOrigin {
        Origin &slot;
        Origin previous;
        ScopedOrigin(Origin &slot, Origin next) : slot(slot), previous(std::exchange(slot, next)) {}
        ~ScopedOrigin() { slot = previous; }
    };

    MathMacros math_macros;
    GtkShortcut *math_shortcut;
    GtkWidget *stack, *source_view, *write_overlay;
    GtkCssProvider *zoom_css;
    std::string prose_family = "Noto Serif", code_family = "DejaVu Sans Mono";
    int column = 150;
    int copy_gutter = 0;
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
    struct Preview {
        const Object &object; // Used only while reconciling this parse.
        int offset;
        int width;
        bool replaces_source;
        Visual image;
        std::string key;
    };
    std::vector<GtkTextChildAnchor *> anchors;
    std::unordered_map<std::string, Visual> pictures;
    void clear_anchors();
    void synchronize_projection();
    void index_anchors();
    void reconcile(std::vector<Preview> &, bool resize);
    void mount(const Preview &preview);
    void activate_object(Range);
    GtkWidget *cell_entry = nullptr;
    guint pending_cell_close = 0;
    void close_cell();
    void edit_cell(GtkWidget *, Range, double, double);
    void include_previews(GtkTextIter &a, GtkTextIter &b) const;
    Range selection_range();
    Range line_range();
    void select_bytes(Range range);
    std::optional<std::string> empty_fence_prefix;
    bool select_block_contents();
    void copy(bool cut);
    void paste();
    bool erase_code_indent();
    // Bookmarks keep a weak reference. Loading another document invalidates
    // outstanding selections and cancels clipboard reads, even for the same path.
    std::shared_ptr<AsyncScope> document_session = std::make_shared<AsyncScope>();
    TextIndex positions;
    SourceOffset source_offset(GtkTextIter) const;
    GtkTextIter history_iter(SourceOffset offset) const;
    GtkTextIter from_source_offset(SourceOffset offset,
                                  TextIndex::Side side = TextIndex::Side::BeforeAnchors) const;
    GtkTextIter iter(int byte, TextIndex::Side side = TextIndex::Side::BeforeAnchors) const;
    int byte(GtkTextIter at) const;
    std::vector<std::string> language_ids;
    std::string contents;
    int active_code = -1, last_width = -1;
    std::vector<int> active_signature;
    bool dark = false, theme_initialized = false;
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
