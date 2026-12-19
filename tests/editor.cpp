#include "../src/editor.hpp"
#include "../src/text_index.hpp"
#include "../src/window.hpp"
#include "../src/local_link.hpp"
#include "../src/filename_dialog.hpp"
#include "../src/file_format.hpp"
#include "../src/image_asset.hpp"
#include "atom/atom_basic.h"
#include "core/formula.h"
#include "core/macro.h"
#include "utils/exceptions.h"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <iostream>

static void render_frames(int ms) {
    auto until = g_get_monotonic_time() + ms * 1000;
    do {
        g_main_context_iteration(nullptr, false);
        g_usleep(1000);
    } while (g_get_monotonic_time() < until);
}

static std::string selected(GtkTextBuffer *buffer) {
    GtkTextIter a, z;
    assert(gtk_text_buffer_get_selection_bounds(buffer, &a, &z));
    char *raw = gtk_text_buffer_get_text(buffer, &a, &z, true);
    std::string value(raw);
    g_free(raw);
    return value;
}

static const std::string theorem =
    "A [link](https://example.org/long-link-target) and **emphasis** before the theorem.\n\n"
    "> Suppose $x$ is positive.\n>\n> $$\n> f(x) = x > 0\n> $$\n>\n> Conclusion.\n\n"
    "One more [link](https://example.org/elsewhere) after the theorem.\n";

static void check_range_boundaries() {
    const Range word{2, 5};
    assert(!word.empty() && word.length() == 3);
    assert(!word.contains_byte(1) && !word.contains_caret(1));
    assert(word.contains_byte(2) && word.contains_caret(2));
    assert(word.contains_byte(4) && word.contains_caret(4));
    assert(!word.contains_byte(5) && word.contains_caret(5));
    assert(!word.contains_byte(6) && !word.contains_caret(6));

    const Range insertion{5, 5};
    assert(insertion.empty() && insertion.length() == 0);
    assert(!insertion.contains_byte(5) && insertion.contains_caret(5));
}

static void check_text_index() {
    TextIndex index;
    index.index_text("é中😀x");
    int bytes[] = {0, 2, 5, 9, 10};
    for (int i = 0; i <= 4; ++i) {
        auto source = index.source(ByteOffset{bytes[i]});
        assert(source.value == i);
        assert(index.byte(source).value == bytes[i]);
        assert(index.project(source).value == i);
    }
    // Two adjacent anchors before 中 and a third at the end of the document.
    index.append_anchor({1});
    index.append_anchor({2});
    index.append_anchor({6});
    assert(index.anchor_byte(0).value == 2 && index.anchor_byte(1).value == 2);
    assert(index.anchor_byte(2).value == 10);
    assert(index.project({1}).value == 1);
    assert(index.project({1}, TextIndex::Side::AfterAnchors).value == 3);
    assert(index.project({3}).value == 5);
    // Source can change independently while Write still shows the old text.
    index.index_text("");
    assert(index.project({4}).value == 6);
    index.clear_anchors();
    assert(index.byte({0}).value == 0 && index.project({0}).value == 0);
}

template <class T> static const T &object(const Document &doc, size_t index = 0) {
    return std::get<T>(doc.objects.at(index).content);
}

template <class T> static int count_objects(const Document &doc) {
    return std::count_if(doc.objects.begin(), doc.objects.end(),
                         [](const Object &o) { return o.as<T>() != nullptr; });
}

static void check_inline_boundaries() {
    const std::string text = "Before $y$.\n\n# Contact me at a@example.org\n\nAfter.";
    auto doc = parse_markdown(text);
    assert(doc.headings.at(0).title == "Contact me at a@example.org");
    for (auto &syntax : doc.syntax) {
        assert(syntax.range.start >= syntax.owner.start);
        assert(syntax.range.end <= syntax.owner.end);
    }
    assert(doc.objects.size() == 1 && object<InlineMath>(doc).tex == "y");
    for (auto &link : doc.links)
        assert(!link.range.empty());

    for (std::string line : {"Costs $5. Let $x$ be time.", "From $5 to $10, then $x$.",
                             "Costs $5.50. Let $$x$$ be time.", R"(Costs \$5. Let $x$ be time.)"}) {
        auto parsed = parse_markdown(line);
        assert(parsed.objects.size() == 1 && object<InlineMath>(parsed).tex == "x");
        assert(parsed.math_input.size() == 1 && parsed.math_input[0].start == int(line.find('x')));
    }
    auto math = parse_markdown(R"($5$ and $5 + x$ and $\alpha $ and $a + \$b$)");
    assert(math.objects.size() == 4 && object<InlineMath>(math, 1).tex == "5 + x");
}

static void check_quote_parser() {
    auto doc = parse_markdown(theorem);
    assert(doc.objects.size() == 2);
    auto &formula = doc.objects[1];
    auto &display = object<DisplayMath>(doc, 1);
    assert(formula.quoted && display.lines && display.tex == "\nf(x) = x > 0\n");
    assert(theorem.substr(formula.range.start, formula.range.length()) ==
           "$$\n> f(x) = x > 0\n> $$");
    assert(doc.block_spacing.size() == 2);
    for (auto r : doc.block_spacing)
        assert(theorem.substr(r.start, r.length()) == ">\n");
    auto nested = parse_markdown("> > $$\n> > a > b\n> > $$\n");
    assert(nested.objects.size() == 1 && object<DisplayMath>(nested).tex == "\na > b\n");
    assert(theorem.substr(display.body.start, display.body.length()) == "f(x) = x > 0");
    auto comparison = parse_markdown("> $$\n> x\n> > 0\n> $$\n");
    assert(comparison.objects.size() == 1 && object<DisplayMath>(comparison).tex == "\nx\n> 0\n");
    auto unquoted = parse_markdown("$$\nx\n> 0\n$$\n");
    assert(unquoted.objects.size() == 1 && object<DisplayMath>(unquoted).tex == "\nx\n> 0\n");
    auto single = parse_markdown("> $$x$$");
    assert(single.objects.size() == 1 && single.objects[0].as<DisplayMath>());
    auto inline_formula = parse_markdown("> Compare $$x$$ with $$y$$.\n");
    assert(inline_formula.objects.size() == 2 && inline_formula.objects[0].as<InlineMath>());
    auto unclosed = parse_markdown("> $$\n> f(x)\n\nOutside\n$$\n");
    assert(unclosed.objects.empty());
    auto fenced = parse_markdown("> ```text\n> $$\n> f(x)\n> $$\n> ```");
    assert(fenced.objects.empty());
    const std::string quoted_code = "> Before\n>\n> ~~~c\n> x\n>\n> y\n> ~~~\n>\n> After\n";
    auto quoted = parse_markdown(quoted_code);
    assert(quoted.code.size() == 1 && quoted.block_spacing.size() == 2);
    assert(quoted.code[0].literal == "x\n\ny\n");
    const std::string example = "![plot]({{ \"assets/plot.png\" | absolute_url }})";
    assert(parse_markdown("    " + example).code.at(0).literal == example + "\n");
    for (auto r : quoted.block_spacing)
        assert(quoted_code.substr(r.start, r.length()) == ">\n");
    auto closing = quoted_code.find("> ~~~\n");
    assert(std::any_of(quoted.syntax.begin(), quoted.syntax.end(), [&](const Syntax &syntax) {
        return syntax.range.start == int(closing) && syntax.range.end == int(closing) + 6;
    }));
    const std::string open = "```text\nx\n    ```";
    assert(parse_markdown(open).code.at(0).body.end == int(open.size()));
}

static void check_quote_layout(Editor &editor) {
    editor.load(theorem, ".");
    editor.refresh();
    render_frames(60);
    auto b = editor.active_buffer();
    auto tv = GTK_TEXT_VIEW(editor.write_view());
    auto line_height = [&](int line) {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(b, &it, line);
        int h;
        gtk_text_view_get_line_yrange(tv, &it, nullptr, &h);
        return h;
    };
    for (int line : {3, 4, 5, 7})
        assert(line_height(line) == 0);
    GtkTextIter equation;
    gtk_text_buffer_get_iter_at_line(b, &equation, 6);
    assert(gtk_text_iter_get_child_anchor(&equation));
    GdkRectangle rect;
    gtk_text_view_get_iter_location(tv, &equation, &rect);
    assert(rect.width > 0 && rect.x + rect.width <= gtk_widget_get_width(editor.write_view()));
    // Exercise the exact GTK hit-testing path used by a mouse drag, including
    // whitespace between paragraphs containing links and rendered equations.
    GtkTextIter start, end;
    gtk_text_buffer_get_start_iter(b, &start);
    GdkRectangle visible;
    gtk_text_view_get_visible_rect(tv, &visible);
    for (int y = visible.y; y < visible.y + visible.height; ++y) {
        int trailing;
        gtk_text_view_get_iter_at_position(tv, &end, &trailing, visible.width / 2, y);
        gtk_text_buffer_select_range(b, &end, &start);
    }
    editor.toggle();
    assert(editor.text() == theorem && !gtk_text_buffer_get_modified(editor.active_buffer()));
    editor.toggle();
    editor.jump(theorem.find("f(x)") + 4);
    assert(editor.enter());
    auto expected = theorem;
    expected.insert(theorem.find("f(x)") + 4, "\n> ");
    assert(editor.text() == expected);
    editor.undo(false);
    assert(editor.text() == theorem);
}

static void check_math_layout() {
    auto render = [](const std::string &tex) {
        auto image = paint_object(DisplayMath{{tex, {}}, {}}, 780);
        assert(image.surface);
        return image;
    };
    // An unfinished style or an empty inline formula can leave MicroTeX with
    // no atom to style. Keep the source visible until there is something to render.
    for (auto source : {"$$\n\\displaystyle\n$$", "$$\n\\textstyle\n$$", "$$\n\\scriptstyle\n$$",
                        "$$\n\\scriptscriptstyle\n$$", R"(prose \( \))", "prose $%$"}) {
        auto doc = parse_markdown(source);
        assert(doc.objects.size() == 1);
        assert(!paint_object(doc.objects.front().content, 780).surface);
    }
    auto complete = render("\n\\displaystyle x\n");
    assert(complete.width == render("x").width);
    // Angle brackets have larger glyphs but no recipe for stretching them.
    render(R"(\left\langle\sum_1^1\right\rangle)");
    // Definitions belong to one equation, even if parsing fails after a definition.
    const std::string local = R"(\newcommand{\localword}{xyz}\localword)";
    for (int i = 0; i < 2; ++i)
        assert(render(local).width == render("xyz").width);
    assert(!tex::NewCommandMacro::isMacro(L"localword"));
    assert(!tex::MacroInfo::get(L"localword"));
    auto fraction = render(R"(\dfrac{1}{2})");
    render(R"(\renewcommand{\dfrac}[2]{x}\dfrac{1}{2})");
    assert(render(R"(\dfrac{1}{2})").height == fraction.height);
    auto broken = R"(\newcommand{\partialword}{z}\newcommand{\partialword}{y}\partialword)";
    assert(!paint_object(DisplayMath{{broken, {}}, {}}, 780).surface);
    assert(!tex::NewCommandMacro::isMacro(L"partialword"));
    auto original_red = tex::ColorAtom::getColor("red");
    render(R"(\definecolor{red}{rgb}{0,1,0}\color{red}x)");
    assert(tex::ColorAtom::getColor("red") == original_red);
    // A subscript has its own formula. An array-only command there must fail
    // and leave the enclosing array as the parser's target.
    tex::ArrayFormula array;
    tex::TeXParser parser(false, LR"(x_{{\multirow{2}{*}{i}}})", &array, false);
    try {
        parser.parse();
        assert(false && "array command accepted inside a subscript");
    } catch (const tex::ex_parse &) {
        assert(parser._formula == &array && parser.isArrayMode());
    }
    auto labeled = render(R"(\underbrace{x}_{i} = y)");
    auto aligned = render(R"(\begin{aligned}\underbrace{x}_{i} &= y \\ y &= z\end{aligned})");
    assert(aligned.height > labeled.height);
    for (std::string argument : {R"(_{\boldsymbol y})", R"(_{\substack{U\in R^d \\ Z\in R^n}})"}) {
        auto display = render("\\min" + argument);
        auto below = render("\\min\\limits" + argument);
        auto beside = render("\\min\\nolimits" + argument);
        assert(display.height == below.height && display.width == below.width &&
               display.depth > beside.depth);
        auto in_text = paint_object(InlineMath{{"\\min" + argument, {}}}, 780);
        auto text_side = paint_object(InlineMath{{"\\min\\nolimits" + argument, {}}}, 780);
        assert(in_text.surface && text_side.surface);
        assert(in_text.height == text_side.height && in_text.width == text_side.width);
    }
    RenderSettings settings;
    settings.pixel_density = 3.5;
    auto dense = paint_object(InlineMath{{"x^2", {}}}, 780, settings);
    assert(cairo_image_surface_get_width(dense.surface.get()) >= int(dense.width * 3.5));
    auto short_equation = render(R"(.\tag{式 12})");
    assert(short_equation.height >= 18 && short_equation.width == 780);
    auto colored = render(R"({\color{blue}X} + {\color{red}Y})");
    auto surf = colored.surface.get();
    cairo_surface_flush(surf);
    bool blue = false, red = false;
    for (int y = 0; y < cairo_image_surface_get_height(surf); ++y) {
        auto pixels = reinterpret_cast<const guint32 *>(cairo_image_surface_get_data(surf) +
                                                        y * cairo_image_surface_get_stride(surf));
        for (int x = 0; x < cairo_image_surface_get_width(surf); ++x) {
            int r = (pixels[x] >> 16) & 255, b = pixels[x] & 255;
            blue |= b > r + 80;
            red |= r > b + 80;
        }
    }
    assert(blue && red);
    // The right-leaning bold T needs at least as much room for its
    // superscript as the ordinary italic T in the bundled math font.
    assert(render(R"(\boldsymbol T^T)").width >= render("T^T").width);
}

static void check_heading_math(Editor &editor) {
    // Identical TeX must get distinct previews at each heading size.
    editor.load("# Title $x_{t+1}$\n\n## Section $x_{t+1}$\n\nText $x_{t+1}$", ".");
    auto width = [&](int line) {
        GtkTextIter at;
        gtk_text_buffer_get_iter_at_line(editor.active_buffer(), &at, line);
        while (!gtk_text_iter_get_child_anchor(&at) && !gtk_text_iter_ends_line(&at))
            gtk_text_iter_forward_char(&at);
        auto anchor = gtk_text_iter_get_child_anchor(&at);
        assert(anchor);
        guint count;
        g_autofree GtkWidget **widgets = gtk_text_child_anchor_get_widgets(anchor, &count);
        assert(count == 1 && GTK_IS_DRAWING_AREA(widgets[0]));
        return gtk_drawing_area_get_content_width(GTK_DRAWING_AREA(widgets[0]));
    };
    editor.refresh();
    int title = width(0), section = width(2), body = width(4);
    assert(title > section && section > body);
    editor.replace({0, 1}, "##");
    editor.refresh();
    assert(width(0) == section && width(4) == body);
    editor.set_zoom(150);
    editor.refresh();
    assert(width(0) == width(2) && width(0) == (3 * section + 1) / 2);
    assert(width(4) == (3 * body + 1) / 2);
    editor.set_zoom(100);
}

static void check_picture_resolution(Editor &editor) {
    char *tmp = g_dir_make_tmp("scrollcase-editor-picture-XXXXXX", nullptr);
    assert(tmp);
    std::filesystem::path dir(tmp);
    g_free(tmp);
    auto file = dir / "stripes.png";
    auto surface = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1000, 840);
    auto cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 1, 1, 1);
    for (int x = 0; x < 1000; x += 2)
        cairo_rectangle(cr, x, 0, 1, 840);
    cairo_fill(cr);
    cairo_destroy(cr);
    assert(cairo_surface_write_to_png(surface, file.c_str()) == CAIRO_STATUS_SUCCESS);
    cairo_surface_destroy(surface);
    Image diagram{file.filename(), {}};
    for (int density : {1, 2}) {
        RenderSettings settings;
        settings.folder = dir;
        settings.pixel_density = density;
        auto image = paint_object(diagram, 780, settings);
        assert(image.width == 500 && image.height == 420 && image.texture);
        assert(gdk_texture_get_width(image.texture.get()) == density * image.width);
        assert(gdk_texture_get_height(image.texture.get()) == density * image.height);
        if (density == 2) {
            auto reader = gdk_texture_downloader_new(image.texture.get());
            gdk_texture_downloader_set_format(reader, GDK_MEMORY_R8G8B8A8);
            size_t stride;
            auto bytes = gdk_texture_downloader_download_bytes(reader, &stride);
            auto pixels = static_cast<const guint8 *>(g_bytes_get_data(bytes, nullptr));
            for (int x = 0; x < 1000; ++x)
                assert(pixels[stride + 4 * x] == (x % 2 == 0 ? 255 : 0));
            g_bytes_unref(bytes);
            gdk_texture_downloader_free(reader);
        }
    }
    for (int width : {30, 90}) {
        auto path = dir / (std::to_string(width) + ".png");
        auto image = cairo_image_surface_create(CAIRO_FORMAT_RGB24, width, 20);
        assert(cairo_surface_write_to_png(image, path.c_str()) == CAIRO_STATUS_SUCCESS);
        cairo_surface_destroy(image);
    }
    const std::string article = "Intro\n\n![plot][ref]\n\n[ref]: 30.png\n";
    editor.load(article, dir);
    auto preview_width = [&] {
        editor.refresh();
        GtkTextIter at;
        gtk_text_buffer_get_iter_at_line(editor.active_buffer(), &at, 2);
        auto anchor = gtk_text_iter_get_child_anchor(&at);
        assert(anchor);
        guint count;
        g_autofree GtkWidget **widgets = gtk_text_child_anchor_get_widgets(anchor, &count);
        assert(count == 1 && GTK_IS_PICTURE(widgets[0]));
        return gdk_paintable_get_intrinsic_width(gtk_picture_get_paintable(GTK_PICTURE(widgets[0])));
    };
    assert(preview_width() == 30);
    int number = article.find("30");
    editor.replace({number, number + 2}, "90");
    assert(preview_width() == 90);
    editor.undo(false);
    assert(preview_width() == 30);
    auto site = dir / "my site";
    auto posts = site / "_posts";
    std::filesystem::create_directories(posts);
    assert(site_root(posts, posts) == site);
    assert(import_image_asset(file, site) == "![stripes]({{ \"assets/stripes.png\" | absolute_url }})");
    auto copied = site / "assets/stripes.png";
    assert(std::filesystem::file_size(copied) == std::filesystem::file_size(file));
    assert(import_image_asset(copied, site) == "![stripes]({{ \"assets/stripes.png\" | absolute_url }})");
    assert(import_image_asset(file, site) == "![stripes]({{ \"assets/stripes-2.png\" | absolute_url }})");
    auto nested = site / "assets/plots/λ [1]#%.png";
    std::filesystem::create_directories(nested.parent_path());
    std::filesystem::rename(copied, nested);
    auto doc = parse_markdown(import_image_asset(nested, site));
    assert(doc.objects.size() == 1 && object<Image>(doc).description == "λ [1]#%");
    assert(object<Image>(doc).destination == "/assets/plots/%CE%BB%20%5B1%5D%23%25.png");
    auto texture = gdk_texture_new_from_filename(file.c_str(), nullptr);
    assert(texture);
    auto dest = site / "assets/plots/clipboard";
    assert(save_png_asset(texture, dest, site) == "![clipboard]({{ \"assets/plots/clipboard.png\" | absolute_url }})");
    auto png = gdk_texture_new_from_filename((dest.string() + ".png").c_str(), nullptr);
    assert(png && gdk_texture_get_width(png) == gdk_texture_get_width(texture));
    g_object_unref(png);
    bool collision = false;
    try {
        save_png_asset(texture, dest, site);
    } catch (const std::runtime_error &) {
        collision = true;
    }
    assert(collision);
    g_object_unref(texture);
    std::filesystem::remove_all(dir);
}

static void check_code_spacing(Editor &editor) {
    auto layout = [&](const std::string &separator, bool editing) {
        std::string before = "A paragraph.\n";
        std::string src = before + separator + "```python\nfirst\n\nlast\n```\n" + separator + "After.\n";
        editor.load(src, ".");
        editor.refresh();
        if (editing)
            editor.jump(src.find("first"));
        editor.refresh();
        render_frames(35);
        auto b = editor.active_buffer();
        auto tv = GTK_TEXT_VIEW(editor.write_view());
        auto line = [&](size_t offset) {
            GtkTextIter it;
            gtk_text_buffer_get_iter_at_offset(b, &it, offset);
            int y, h;
            gtk_text_view_get_line_yrange(tv, &it, &y, &h);
            return std::pair{y, h};
        };
        assert(line(src.find("\n\nlast") + 1).second > 0);
        if (!editing)
            assert(line(src.find("```\n")).second == 0);
        assert(editor.text() == src);
        return std::pair{line(src.find("first")).first, line(src.find("After.")).first};
    };
    for (bool editing : {false, true})
        assert(layout("", editing) == layout(" \t\n", editing));
}

static void check_code_undo(Editor &editor) {
    std::string src;
    for (int i = 0; i < 90; ++i)
        src += "A paragraph with $x$ and a [link](long/path).\n\n";
    src += "```python\n";
    for (int i = 0; i < 60; ++i)
        src += "value_" + std::to_string(i) + " = 'café'\n";
    src += "```\n\nAfter.\n";
    editor.load(src, ".");
    editor.refresh();
    size_t target = src.find("value_35") + 8;
    editor.jump(target);
    editor.refresh();
    render_frames(300);
    auto b = editor.active_buffer();
    auto tv = GTK_TEXT_VIEW(editor.write_view());
    GtkTextIter caret;
    gtk_text_buffer_get_iter_at_mark(b, &caret, gtk_text_buffer_get_insert(b));
    gtk_text_view_scroll_to_iter(tv, &caret, 0, true, 0, .5);
    render_frames(300);
    auto position = [&] {
        gtk_text_buffer_get_iter_at_mark(b, &caret, gtk_text_buffer_get_insert(b));
        GdkRectangle rect, visible;
        gtk_text_view_get_iter_location(tv, &caret, &rect);
        gtk_text_view_get_visible_rect(tv, &visible);
        assert(rect.y >= visible.y && rect.y + rect.height <= visible.y + visible.height);
        return rect.y - visible.y;
    };
    int initial_y = position(), initial_offset = gtk_text_iter_get_offset(&caret);
    gtk_text_buffer_begin_user_action(b);
    gtk_text_buffer_insert_at_cursor(b, "α", -1);
    gtk_text_buffer_end_user_action(b);
    // Undo before the queued projection refresh, as with fast key events.
    for (bool redo : {false, true, false}) {
        editor.undo(redo);
        render_frames(140);
        assert(editor.text() == (redo ? std::string(src).insert(target, "α") : src));
        assert(position() == initial_y);
        assert(gtk_text_iter_get_offset(&caret) == initial_offset + int(redo));
    }
    editor.jump(0);
    editor.refresh();
    render_frames(300);
    editor.undo(true);
    render_frames(350);
    position();
    assert(gtk_text_iter_get_offset(&caret) == initial_offset + 1);
}

// The preview inserts GTK child anchors among editable UTF-8 characters.
// Exercise the source-offset mapping and history through public editing commands.
static void select_first_preview(Editor &editor, bool backward = false) {
    auto buffer = editor.active_buffer();
    GtkTextIter at;
    gtk_text_buffer_get_start_iter(buffer, &at);
    while (!gtk_text_iter_get_child_anchor(&at))
        assert(gtk_text_iter_forward_char(&at));
    auto end = at;
    gtk_text_iter_forward_char(&end);
    gtk_text_buffer_select_range(buffer, backward ? &at : &end, backward ? &end : &at);
}

static void check_formula_search(Editor &editor) {
    const std::string latex = R"(p = \langle)";
    const std::string source = "Résumé $x$\n\n$$\n" + latex + " x,y " + R"(\rangle)" + "\n$$\n";
    std::string intro;
    for (int i = 0; i < 25; ++i)
        intro += "A paragraph before the equation with _emphasis_ and an inline formula $x$.\n\n";
    auto article = intro + source + intro;
    editor.load(article, ".");
    editor.jump(0);
    editor.refresh();
    auto settings = gtk_source_search_settings_new();
    gtk_source_search_settings_set_search_text(settings, latex.c_str());
    gtk_source_search_settings_set_wrap_around(settings, true);
    auto search = gtk_source_search_context_new(editor.source_buffer(), settings);
    assert(editor.find(search, true));
    assert(editor.selected_text() == latex);
    GtkTextIter start, end;
    assert(gtk_text_buffer_get_selection_bounds(editor.active_buffer(), &start, &end));
    auto visible = gtk_text_iter_get_visible_text(&start, &end);
    assert(visible == latex);
    g_free(visible);
    editor.toggle();
    assert(editor.selected_text() == latex && editor.find(search, false));
    editor.toggle();
    assert(editor.selected_text() == latex && editor.text() == article);
    // Find the LaTeX while Write mode has its caret in a different paragraph.
    editor.jump(0);
    editor.refresh();
    editor.toggle();
    render_frames(100);
    assert(editor.find(search, true));
    auto caret_on_screen = [&] {
        auto view = GTK_TEXT_VIEW(editor.active_view());
        auto tb = editor.active_buffer();
        GtkTextIter caret;
        gtk_text_buffer_get_iter_at_mark(tb, &caret, gtk_text_buffer_get_insert(tb));
        GdkRectangle rect, viewport;
        gtk_text_view_get_iter_location(view, &caret, &rect);
        gtk_text_view_get_visible_rect(view, &viewport);
        return rect.y >= viewport.y && rect.y + rect.height <= viewport.y + viewport.height;
    };
    render_frames(400);
    assert(caret_on_screen());
    editor.toggle();
    render_frames(400);
    assert(caret_on_screen());
    assert(gtk_text_buffer_get_selection_bounds(editor.active_buffer(), &start, &end));
    visible = gtk_text_iter_get_visible_text(&start, &end);
    assert(visible == latex);
    g_free(visible);
    g_object_unref(search);
    g_object_unref(settings);
}

// Exercise the same commit handler as typing, including GTK's selection deletion.
static void type_text(Editor &editor, const char *text) {
    auto controllers = gtk_widget_observe_controllers(editor.active_view());
    bool committed = false;
    for (guint i = 0; !committed && i < g_list_model_get_n_items(controllers); ++i) {
        auto controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_KEY(controller)) {
            auto im = gtk_event_controller_key_get_im_context(GTK_EVENT_CONTROLLER_KEY(controller));
            if (im) {
                g_signal_emit_by_name(im, "commit", text);
                committed = true;
            }
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    assert(committed);
}

static void check_projection_updates(Editor &editor) {
    auto write = editor.active_buffer();
    auto write_text = [&] {
        GtkTextIter first, last;
        gtk_text_buffer_get_bounds(write, &first, &last);
        g_autofree char *raw = gtk_text_buffer_get_text(write, &first, &last, true);
        return std::string(raw);
    };
    std::vector<std::string> changes;
    editor.text_changed = [&](const std::string &text) {
        assert(text == editor.current_text());
        changes.push_back(text);
    };
    const std::string original = "# Title\n\nIntro $x$";
    const std::string revised = "# Café α Title\n\nIntro $x$";
    editor.load(original, ".");
    editor.jump(2);
    editor.toggle();
    auto source = editor.active_buffer();
    gtk_text_buffer_begin_user_action(source);
    gtk_text_buffer_insert_at_cursor(source, "Café ", -1);
    gtk_text_buffer_insert_at_cursor(source, "α ", -1);
    gtk_text_buffer_end_user_action(source);
    // Parsing can advance while Write still holds the previous projection.
    assert(editor.current_text() == revised && write_text() == original);
    assert(editor.document().headings.at(0).title == "Café α Title");
    editor.set_zoom(110);
    editor.refresh();
    editor.toggle();
    assert(write_text() == revised && changes.size() == 2 && changes.back() == revised);
    // History changes drive Write even when undo comes directly from GTK.
    gtk_text_buffer_undo(source);
    editor.refresh();
    assert(write_text() == original && changes.size() == 3 && changes.back() == original);
    editor.text_changed = {};
    editor.set_zoom(100);

    // An edit can move an anchor and be undone before GTK dispatches the next idle.
    editor.load("A $x$", ".");
    editor.refresh();
    gtk_text_buffer_begin_user_action(write);
    gtk_text_buffer_insert_at_cursor(write, "long", -1);
    gtk_text_buffer_end_user_action(write);
    gtk_text_buffer_undo(source);
    editor.refresh();
    assert(editor.text() == "A $x$" && write_text() == editor.text());
    GtkTextIter at;
    gtk_text_buffer_get_iter_at_offset(write, &at, 2);
    assert(gtk_text_iter_get_child_anchor(&at));

    // Redo can likewise be followed by input without a trip through the main loop.
    gtk_text_buffer_redo(source);
    gtk_text_buffer_insert_at_cursor(write, "!", -1);
    editor.refresh();
    assert(editor.text() == "long!A $x$" && write_text() == editor.text());
}

static void check_table_focus(Editor &editor) {
    editor.load("Intro\n\n| A | B |\n|---|---|\n| 1 | 2 |\n", ".");
    editor.refresh();
    render_frames(60);
    auto edit = [&](bool right) {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(editor.active_buffer(), &it, 2);
        auto anchor = gtk_text_iter_get_child_anchor(&it);
        assert(anchor);
        guint count;
        g_autofree GtkWidget **widgets = gtk_text_child_anchor_get_widgets(anchor, &count);
        assert(count == 1);
        auto area = widgets[0];
        g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(area);
        for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
            g_autoptr(GObject) controller = G_OBJECT(g_list_model_get_item(controllers, i));
            if (GTK_IS_GESTURE_CLICK(controller)) {
                double x = gtk_widget_get_width(area) * (right ? .75 : .25);
                g_signal_emit_by_name(controller, "pressed", 1, x, gtk_widget_get_height(area) - 5.);
                break;
            }
        }
        auto entry = gtk_widget_get_last_child(editor.widget());
        assert(GTK_IS_ENTRY(entry));
        assert(std::string(gtk_editable_get_text(GTK_EDITABLE(entry))) == (right ? "2" : "1"));
        return entry;
    };
    // A pending close for the first cell must not remove its replacement.
    edit(true);
    assert(gtk_widget_grab_focus(editor.write_view()));
    auto entry = edit(false);
    render_frames(60);
    assert(gtk_widget_get_last_child(editor.widget()) == entry);
    gtk_editable_set_text(GTK_EDITABLE(entry), "7");
    render_frames(60);
    // Move focus directly to the prose, without pressing Enter in the cell.
    assert(gtk_widget_grab_focus(editor.write_view()));
    render_frames(60);
    assert(gtk_root_get_focus(gtk_widget_get_root(editor.widget())) == editor.write_view());
    assert(!GTK_IS_ENTRY(gtk_widget_get_last_child(editor.widget())));
    type_text(editor, "!");
    assert(editor.text() == "!Intro\n\n| A | B |\n|---|---|\n| 7 | 2 |\n");
}

static void check_decoration_frames(Editor &editor) {
    const std::string article = "---\ntitle: Café\n---\n\n# Intro\n\nFirst paragraph.\n\n## Details\n\nTyping here";
    editor.load(article, ".");
    editor.jump(article.size());
    render_frames(60);

    // Snapshot just the below-text layer, so the caret and new glyphs don't affect the comparison.
    auto decorations = [&] {
        auto snapshot = gtk_snapshot_new();
        auto view = GTK_TEXT_VIEW(editor.write_view());
        GTK_TEXT_VIEW_GET_CLASS(view)->snapshot_layer(view, GTK_TEXT_VIEW_LAYER_BELOW_TEXT, snapshot);
        auto node = gtk_snapshot_free_to_node(snapshot);
        std::vector<std::pair<float, float>> bands;
        if (node) {
            assert(gsk_render_node_get_node_type(node) == GSK_CONTAINER_NODE);
            for (guint i = 0; i < gsk_container_node_get_n_children(node); ++i) {
                graphene_rect_t rect;
                gsk_render_node_get_bounds(gsk_container_node_get_child(node, i), &rect);
                bands.emplace_back(rect.origin.y, rect.size.height);
            }
            gsk_render_node_unref(node);
        }
        return bands;
    };
    auto before = decorations();
    assert(before.size() == 3 && before[0].second > 1 && before[1].second == 1 && before[2].second == 1);
    for (auto input : {"é", "!"}) {
        type_text(editor, input);
        assert(decorations() == before); // GTK can paint before the queued Markdown refresh.
        editor.refresh();
        assert(decorations() == before);
    }

    editor.jump(article.find("First paragraph."));
    type_text(editor, "\n");
    auto shifted = decorations();
    assert(shifted.size() == 3 && shifted[0] == before[0] && shifted[1] == before[1]);
    // GTK validates the new paragraph height on its next layout pass.
    render_frames(60);
    auto settled = decorations();
    assert(settled.size() == 3 && settled[0] == before[0] && settled[1] == before[1]);
    assert(settled[2].first > before[2].first);
    editor.load("Plain text", ".");
    assert(decorations().empty());
}

static void check_live_preview_deletion(Editor &editor) {
    const std::string formula = "$$\nα + 1\n$$";
    const std::string original = "Intro\n\n" + formula + "\n\nAfter";
    editor.load(original, ".");
    editor.jump(original.find("α"));
    editor.refresh();
    auto buffer = editor.active_buffer();
    auto source = GTK_TEXT_BUFFER(editor.source_buffer());
    for (bool backspace : {false, true}) {
        GtkTextIter at;
        gtk_text_buffer_get_iter_at_line_offset(buffer, &at, 4, 2); // Just after the closing $$.
        assert(gtk_text_iter_get_child_anchor(&at));
        if (backspace)
            gtk_text_iter_forward_char(&at);
        gtk_text_buffer_place_cursor(buffer, &at);
        if (backspace)
            g_signal_emit_by_name(editor.write_view(), "backspace");
        else
            g_signal_emit_by_name(editor.write_view(), "delete-from-cursor", GTK_DELETE_CHARS, 1);
        editor.refresh();
        assert(editor.text() == original);
        assert(!gtk_text_buffer_get_modified(source) && !gtk_text_buffer_get_can_undo(source));
    }
    select_first_preview(editor);
    assert(editor.selected_text().empty());
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_line(buffer, &start, 4);
    gtk_text_buffer_get_iter_at_line(buffer, &end, 5);
    gtk_text_buffer_select_range(buffer, &end, &start);
    assert(editor.selected_text() == "$$\n");

    // A folded preview still stands for the whole equation.
    editor.jump(0);
    editor.refresh();
    select_first_preview(editor);
    assert(editor.selected_text() == formula);
    gtk_text_buffer_delete_selection(buffer, true, true);
    assert(editor.text() == "Intro\n\n\n\nAfter");
    editor.undo(false);
    assert(editor.text() == original);
}

static void check_typing_over_selection(Editor &editor) {
    const std::string document = "café before $x$ and `code`\n\n~~~cpp\nα + β\n~~~\nafter";
    auto check_text = [&](const std::string &expected) {
        assert(editor.text() == expected);
        auto buffer = editor.active_buffer();
        GtkTextIter start, end;
        gtk_text_buffer_get_bounds(buffer, &start, &end);
        auto projected = gtk_text_buffer_get_text(buffer, &start, &end, true);
        assert(expected == projected);
        g_free(projected);
    };
    auto select = [&](const char *needle, bool backward) {
        auto buffer = editor.active_buffer();
        GtkTextIter start, a, b;
        gtk_text_buffer_get_start_iter(buffer, &start);
        assert(gtk_text_iter_forward_search(&start, needle, GTK_TEXT_SEARCH_TEXT_ONLY, &a, &b, nullptr));
        gtk_text_buffer_select_range(buffer, backward ? &a : &b, backward ? &b : &a);
    };
    for (bool source : {true, false}) {
        editor.toggle();
        assert(editor.is_source_mode() == source);
        for (auto needle : {"before", "x", "od", "fore $x$ and `code`\n\n~~~cpp\nα", "α + β",
                            "after", document.c_str()}) {
            for (bool backward : {false, true}) {
                editor.load(document, ".");
                editor.jump(document.find(needle));
                editor.refresh();
                select(needle, backward);
                type_text(editor, "λé");
                assert(!gtk_text_buffer_get_has_selection(editor.active_buffer()));
                type_text(editor, "!");
                auto expected = document;
                expected.replace(expected.find(needle), std::string(needle).size(), "λé!");
                check_text(expected);
            }
        }
    }
    // Selecting just the widget, in either direction, covers its hidden Markdown.
    // A preceding edit can move the widget before the queued reparse runs.
    for (auto object : {"$x^2$", "$$\nα + β\n$$", "| A | B |\n|---|---|\n| x | y |"}) {
        std::string original = "intro\n\n" + std::string(object) + "\n\nafter $z$";
        for (bool pending_edit : {false, true}) {
            editor.load(original, ".");
            editor.refresh();
            if (pending_edit)
                type_text(editor, "é");
            select_first_preview(editor, pending_edit);
            type_text(editor, "λ");
            std::string expected = pending_edit ? "éintro" : "intro";
            expected += "\n\nλ\n\nafter $z$";
            check_text(expected);
            editor.undo(false);
            check_text(pending_edit ? "é" + original : original);
            editor.undo(true);
            check_text(expected);
        }
    }
}

static void check_copy_code(Editor &editor) {
    const std::string document = "Intro\n\n> ~~~python\n>   α()\n>\n>   β()\n> ~~~\n\n"
                                 "Paragraph\n\n    second()\n";
    editor.load(document, ".");
    editor.refresh();
    render_frames(80);
    auto tv = GTK_TEXT_VIEW(editor.write_view());
    auto pick_button = [&](int line) {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(editor.active_buffer(), &it, line);
        GdkRectangle glyph;
        gtk_text_view_get_iter_location(tv, &it, &glyph);
        int y;
        gtk_text_view_buffer_to_window_coords(tv, GTK_TEXT_WINDOW_WIDGET, 0, glyph.y + glyph.height / 2,
                                              nullptr, &y);
        for (int x = gtk_widget_get_width(editor.write_view()) - 1; x >= glyph.x; --x) {
            auto target = gtk_widget_pick(editor.widget(), x, y, GTK_PICK_DEFAULT);
            auto button = target ? gtk_widget_get_ancestor(target, GTK_TYPE_BUTTON) : nullptr;
            if (button && gtk_widget_has_css_class(button, "copy-code-button"))
                return button;
        }
        return static_cast<GtkWidget *>(nullptr);
    };
    auto button_at_line = [&](int line) {
        auto button = pick_button(line);
        for (int frame = 0; !button && frame < 30; ++frame) {
            render_frames(20);
            button = pick_button(line);
        }
        if (!button) {
            auto scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tv));
            std::cerr << "Missing Copy code button at line " << line << " of "
                      << gtk_text_buffer_get_line_count(editor.active_buffer())
                      << ", scroll position " << gtk_adjustment_get_value(scroll)
                      << " of " << gtk_adjustment_get_upper(scroll) - gtk_adjustment_get_page_size(scroll) << '\n';
        }
        return button;
    };
    auto check = [&](GtkWidget *button, const char *expected) {
        assert(button);
        g_signal_emit_by_name(button, "clicked");
        auto provider = gdk_clipboard_get_content(gtk_widget_get_clipboard(editor.write_view()));
        GValue value = G_VALUE_INIT;
        g_value_init(&value, G_TYPE_STRING);
        assert(provider && gdk_content_provider_get_value(provider, &value, nullptr));
        assert(g_strcmp0(g_value_get_string(&value), expected) == 0);
        g_value_unset(&value);
    };
    check(button_at_line(3), "  α()\n\n  β()\n");
    auto second = button_at_line(10);
    check(second, "second()\n");
    assert(editor.text() == document && !gtk_text_buffer_get_modified(editor.active_buffer()));
    editor.jump(document.find("second"));
    gtk_text_buffer_insert_at_cursor(editor.active_buffer(), "λ", -1);
    check(second, "λsecond()\n"); // Click before the queued reparse.

    std::string long_doc = document;
    for (int line = 0; line < 100; ++line)
        long_doc += "prose\n";
    editor.load(long_doc + "\n~~~\nlast\n~~~", ".");
    editor.refresh();
    // A pending allocation can reset the scrollbar while GTK measures the
    // newly loaded lines. Wait for a full frame at the end of the document.
    auto scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tv));
    auto at_bottom = [&] {
        auto end = gtk_adjustment_get_upper(scroll) - gtk_adjustment_get_page_size(scroll);
        return end > 0 && gtk_adjustment_get_value(scroll) >= end - 1;
    };
    for (int frame = 0; frame < 50; ++frame) {
        bool reached = at_bottom();
        if (!reached)
            gtk_adjustment_set_value(scroll, gtk_adjustment_get_upper(scroll));
        render_frames(20);
        if (reached && at_bottom())
            break;
    }
    assert(at_bottom());
    check(button_at_line(gtk_text_buffer_get_line_count(editor.active_buffer()) - 2), "last\n");

    auto window = GTK_WINDOW(gtk_widget_get_root(editor.widget()));
    int original_width = gtk_widget_get_width(GTK_WIDGET(window));
    int original_height = gtk_widget_get_height(GTK_WIDGET(window));
    gtk_window_set_default_size(window, 420, original_height);
    editor.set_zoom(150);
    std::string code(120, 'x');
    editor.load("Intro\n\n```python\n" + code + "\n```", ".");
    render_frames(120);
    auto button = button_at_line(3);
    check(button, (code + "\n").c_str());
    graphene_rect_t bounds;
    assert(gtk_widget_compute_bounds(button, editor.write_view(), &bounds));
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(editor.active_buffer(), &it, 3);
    int first_y = -1, last_y = -1;
    while (!gtk_text_iter_ends_line(&it)) {
        GdkRectangle glyph;
        gtk_text_view_get_iter_location(tv, &it, &glyph);
        int right;
        gtk_text_view_buffer_to_window_coords(tv, GTK_TEXT_WINDOW_WIDGET, glyph.x + glyph.width, glyph.y,
                                              &right, &last_y);
        assert(right < bounds.origin.x);
        if (first_y < 0)
            first_y = last_y;
        gtk_text_iter_forward_char(&it);
    }
    assert(last_y > first_y);
    editor.set_zoom(100);
    gtk_window_set_default_size(window, original_width, original_height);
}

static void check_macro_rules() {
    auto macros = MathMacros::parse(R"json({
        "shortcut": "Alt+/",
        "macros": [
            {"trigger":"v(alpha|beta)", "template":"α$0\\$1$$"},
            {"trigger":"v([a-z]+)", "template":"$1"}
        ]
    })json");
    assert(macros.key == GDK_KEY_slash && macros.modifiers == GDK_ALT_MASK);
    auto match = macros.expand("\\vbeta", 6, {0, 6});
    assert(match && match->text == "α\\beta$" && match->cursor == 2);
    assert(!macros.expand("\\vbeta", 4, {0, 6}));
    for (auto json : {"{", "1e1000", R"({"macros":null})", R"({"macros":[{"trigger":"[","template":""}]})",
                      R"({"macros":[{"trigger":"x","template":"$1"}]})",
                      R"({"macros":[{"trigger":"x","template":"$0$0"}]})",
                      R"({"macros":[],"shortcut":"NoSuchKey"})"}) {
        try {
            MathMacros::parse(json);
            assert(false && "Invalid macro configuration accepted");
        } catch (const MacroConfigError &) {}
    }
}

static void check_math_macros(Editor &editor) {
    assert(!editor.is_source_mode());
    for (int mode = 0; mode < 2; ++mode) {
        const std::string start = "é $x$ and $\\nrm$";
        editor.load(start, ".");
        editor.jump(start.size() - 1);
        assert(editor.expand_math_macro());
        assert(editor.text() == "é $x$ and $\\| \\|$");
        type_text(editor, "\\vx");
        assert(editor.expand_math_macro());
        assert(editor.text() == "é $x$ and $\\| \\boldsymbol x\\|$");
        editor.undo(false);
        assert(editor.text() == "é $x$ and $\\| \\vx\\|$");
        editor.undo(true);
        type_text(editor, "_t");
        assert(editor.text() == "é $x$ and $\\| \\boldsymbol x_t\\|$");

        for (std::string math : {"$\\vu$", "\\(\\vu\\)", "$$\\vu$$", "> $$\n> \\vu\n> $$",
                                 "still typing $\\vu", "\\[\n\\vu"}) {
            auto macro = math.find("\\vu");
            editor.load(math, ".");
            editor.jump(macro + 3);
            assert(editor.expand_math_macro());
            math.replace(macro, 3, "\\boldsymbol u");
            assert(editor.text() == math);
            editor.refresh();
            if (math.front() == '$')
                assert(!editor.document().objects.empty());
        }
        for (std::string other : {"plain \\vu", "$\\vU$", "$\\vuu$", "$\\\\vu$", "escaped \\$\\vu",
                                  "~~~tex\n$\\vu$\n~~~", "\x60$\\vu$\x60", "$x$ then \\vu"}) {
            editor.load(other, ".");
            editor.jump(other.find_last_of("uU") + 1);
            assert(!editor.expand_math_macro() && editor.text() == other);
        }
        editor.load("$\\mL$", ".");
        editor.jump(4);
        auto buffer = editor.active_buffer();
        GtkTextIter end, start_iter;
        gtk_text_buffer_get_iter_at_mark(buffer, &end, gtk_text_buffer_get_insert(buffer));
        start_iter = end;
        gtk_text_iter_backward_char(&start_iter);
        gtk_text_buffer_select_range(buffer, &end, &start_iter);
        assert(!editor.expand_math_macro() && editor.selected_text() == "L");
        editor.jump(4);
        assert(editor.expand_math_macro() && editor.text() == "$\\boldsymbol L$");
        type_text(editor, "^T");
        assert(editor.text() == "$\\boldsymbol L^T$");
        editor.toggle();
    }
}

static void check_block_selection(Editor &editor) {
    const std::string document = "Prose $x$\n\n~~~python\nα()\nβ()\n~~~\n\n"
                                 "$$\nx + y\n- z\n$$\n\n\\[w\\]\n\n> ```\n> quoted\n> ```\n\n"
                                 "    indented\n\n~~~\n\n~~~\n";
    for (int mode = 0; mode < 2; ++mode) {
        editor.load(document, ".");
        auto check = [&](const char *caret, const std::string &expected) {
            editor.jump(document.find(caret));
            g_signal_emit_by_name(editor.active_view(), "select-all", true);
            assert(editor.selected_text() == expected);
        };
        check("β", "α()\nβ()");
        check("x +", "x + y\n- z");
        check("w", "w");
        check("quoted", "quoted");
        check("indented", "indented");
        check("~~~\n\n~~~", "");
        check("$x$", document);
        g_signal_emit_by_name(editor.active_view(), "select-all", false);
        assert(!gtk_text_buffer_get_has_selection(editor.active_buffer()));
        check("x +", "x + y\n- z");
        type_text(editor, "λ");
        auto expected = document;
        expected.replace(expected.find("x + y"), std::string("x + y\n- z").size(), "λ");
        assert(editor.text() == expected);
        for (std::string prefix : {"", "> "}) {
            auto opening = prefix + "~~~python\n";
            auto closing = prefix + "~~~\n";
            auto empty = opening + closing;
            editor.load(empty, ".");
            editor.jump(empty.find("python"));
            g_signal_emit_by_name(editor.active_view(), "select-all", true);
            assert(editor.text() == empty);
            assert(!gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(editor.source_buffer())));
            type_text(editor, "λ");
            assert(editor.text() == opening + prefix + "λ\n" + closing);
            editor.undo(false);
            assert(editor.text() == empty);
            editor.undo(true);
            type_text(editor, "x");
            assert(editor.text() == opening + prefix + "λx\n" + closing);

            editor.load(empty + "After", ".");
            editor.jump(empty.find("python"));
            g_signal_emit_by_name(editor.active_view(), "select-all", true);
            editor.jump(empty.size());
            type_text(editor, "!");
            assert(editor.text() == empty + "!After");
        }
        render_frames(60);
        editor.toggle();
    }
}

static void check_clipboard(Editor &editor) {
    const std::string document = "prose $x^2$\n\n~~~tex\nα\n~~~";
    editor.load(document, ".");
    editor.refresh();
    select_first_preview(editor);
    assert(gtk_widget_activate_action(editor.active_view(), "clipboard.copy", nullptr));
    editor.toggle();
    assert(selected(editor.active_buffer()) == "$x^2$");
    editor.jump(document.find("α"));
    assert(gtk_widget_activate_action(editor.active_view(), "clipboard.paste", nullptr));
    render_frames(120);
    assert(editor.text() == "prose $x^2$\n\n~~~tex\n$x^2$α\n~~~");
    editor.undo(false);
    assert(editor.text() == document);
    editor.toggle();
    editor.jump(document.find("2"));
    gdk_clipboard_set_text(gtk_widget_get_clipboard(editor.active_view()), "a\r\nb\rc");
    g_signal_emit_by_name(editor.active_view(), "paste-clipboard");
    render_frames(100);
    assert(editor.text() == "prose $x^a\nb\nc2$\n\n~~~tex\nα\n~~~");
    editor.undo(false);
    assert(editor.text() == document);
    editor.jump(0);
    editor.refresh();
    select_first_preview(editor);
    auto buffer = editor.active_buffer();
    gtk_text_buffer_begin_user_action(buffer);
    gtk_text_buffer_delete_selection(buffer, true, true);
    gtk_text_buffer_insert_at_cursor(buffer, "formula", -1);
    gtk_text_buffer_end_user_action(buffer);
    assert(editor.text() == "prose formula\n\n~~~tex\nα\n~~~");
    editor.undo(false);
    assert(editor.text() == document);
    g_signal_emit_by_name(editor.active_view(), "paste-clipboard");
    editor.load("another document", ".");
    render_frames(100);
    assert(editor.text() == "another document");

    editor.load(document, ".");
    editor.toggle();
    GtkTextIter start, end;
    auto source = editor.active_buffer();
    gtk_text_buffer_get_iter_at_line(source, &start, 3);
    end = start;
    gtk_text_iter_forward_char(&end);
    gtk_text_buffer_select_range(source, &start, &end);
    auto restore = editor.remember_selection();
    assert(restore);
    assert(gtk_widget_activate_action(editor.active_view(), "clipboard.cut", nullptr));
    editor.jump(document.find('x'));
    g_signal_emit_by_name(editor.active_view(), "paste-clipboard");
    editor.toggle();
    render_frames(120);
    assert(editor.text() == "prose $αx^2$\n\n~~~tex\n\n~~~");
    editor.undo(false);
    assert(editor.text() == "prose $x^2$\n\n~~~tex\n\n~~~");
    editor.undo(false);
    assert(editor.text() == document);

    // A filename prompt can outlive a reload, even for the same pathname.
    editor.load(document, ".");
    restore();
    assert(!gtk_text_buffer_get_has_selection(editor.active_buffer()));
}

int main(int argc, char **argv) {
    FileFormat format;
    std::string disk = "\xef\xbb\xbf# Title\r\ncafé\r\n";
    auto normalized = format.decode(disk);
    assert(normalized == "# Title\ncafé\n" && format.encode(normalized, normalized) == disk);
    assert(format.decode("plain\n") == "plain\n" && format.encode("next\n", "plain\n") == "next\n");
    auto adjacent = format.decode("a\rb\n");
    auto separated = format.encode("a\n\n", adjacent);
    assert(separated == "a\r\r\n");
    assert(format.decode(separated) == "a\n\n");
    auto mixed = format.decode("a\r\nb\nc\rd\r\n");
    assert(format.encode(mixed, mixed) == "a\r\nb\nc\rd\r\n");
    auto edited_bytes = format.encode("a\nnew\nb\nc\nd\n", mixed);
    assert(edited_bytes == "a\r\nnew\r\nb\nc\rd\r\n");
    format.saved(edited_bytes);
    assert(format.encode("a\nnew\nb\nc\nd\n", "a\nnew\nb\nc\nd\n") == edited_bytes);
    assert(format.decode("legacy\rtext\r") == "legacy\ntext\n");
    assert(format.encode("next\n", "legacy\ntext\n") == "next\r");
    check_range_boundaries();
    check_text_index();
    check_quote_parser();
    check_inline_boundaries();
    check_macro_rules();
    const std::string sample = "---\ntitle: '$not_math$'\n---\n\n# Résumé\n\n"
                               "α **bold** $$x_1$$ and `$not_math$`.\n\n"
                               "$$\n\\begin{aligned} a &= b \\\\ c &= d \\end{aligned}\n$$\n\n"
                               "| A | B |\n|---|---|\n| x | y |\n\n"
                               "```python\nprint('$code$')\n```\n\n"
                               "- [ ] task\n\n![plot]({{ \"assets/plot.png\" | absolute_url }})\n";
    auto doc = parse_markdown(sample);
    assert(count_objects<InlineMath>(doc) == 1 && count_objects<DisplayMath>(doc) == 1);
    assert(count_objects<Task>(doc) == 1 && count_objects<Table>(doc) == 1 && count_objects<Image>(doc) == 1);
    assert(doc.headings.size() == 1 && doc.headings[0].title == "Résumé");
    assert(doc.code.size() == 2 && doc.code[0].id == "yaml" && doc.code[1].id == "python");
    auto lang = doc.code[1].language;
    assert(sample.substr(lang.start, lang.length()) == "python");
    for (auto &o : doc.objects) {
        assert(o.range.start >= 0 && o.range.end <= int(sample.size()));
        if (auto image = o.as<Image>())
            assert(image->destination == "/assets/plot.png");
        if (auto table = o.as<Table>()) {
            auto cell = table->rows.at(1).cells.at(1).source.value();
            assert(sample.substr(cell.start, cell.length()) == "y");
        }
    }
    auto destinations = parse_markdown("[link $x$](path/$keep$) and [ref][r].\n\n[r]: /$also_keep$\n");
    assert(destinations.objects.size() == 1 && object<InlineMath>(destinations).tex == "x");
    assert(destinations.links.size() == 2 && destinations.links[0].style == "path/$keep$" &&
           destinations.links[1].style == "/$also_keep$");
    auto yaml = parse_markdown("--- \t\ntitle: $value$\n... \nbody\n");
    assert(yaml.code.size() == 1 && yaml.code.front().id == "yaml" && yaml.objects.empty());
    auto multiline_title = parse_markdown("A long\nheading\n=======\n");
    assert(multiline_title.headings.at(0).title == "A long heading");
    auto numbered_task = parse_markdown("12) [x] done\n");
    assert(numbered_task.objects.size() == 1 && numbered_task.objects[0].range.start == 4 &&
           object<Task>(numbered_task).checked);
    auto padded_code = parse_markdown("`` `x` ``");
    assert(padded_code.syntax.size() == 4 && parse_markdown("`   `").syntax.size() == 2);
    auto bare_url = parse_markdown("<https://example.org/$x$> $y$");
    assert(bare_url.objects.size() == 1 && object<InlineMath>(bare_url).tex == "y" &&
           bare_url.links[0].style == "https://example.org/$x$");
    auto headings = parse_markdown("# First $x$\n\n## Second $y$\n");
    assert(headings.headings.size() == 2 && headings.headings[1].title == "Second $y$");
    assert(parse_markdown(std::string(8192, '\\') + " $x$").objects.size() == 1);
    assert(object<Image>(parse_markdown("![Learning **curve**](photo.png)")).description ==
           "Learning curve");
    auto ragged = parse_markdown("| A | B |\n|---|---|\n| tea |\n");
    const auto &row = object<Table>(ragged).rows.at(1);
    assert(!row.cells.at(1).source && row.end == 27);
    assert(dated_filename("2024-02-29-note.md"));
    assert(!dated_filename("2025-02-29-note.md"));
    assert(!dated_filename("2abc-xx-xx-note.md"));
    auto link = local_link("hello%23world.md?q=1#r%C3%A9sum%C3%A9");
    assert(link && link->path == "hello#world.md" && link->fragment == "résumé");
    assert(!local_link("bad%ZZ.md"));
    auto sections = parse_markdown("# Résumé\n\n# Résumé\n\n# Résumé 1\n");
    assert(heading_offset(sections.headings, "résumé") == 0);
    assert(heading_offset(sections.headings, "résumé-1") == sections.headings[1].offset);
    assert(heading_offset(sections.headings, "missing") == -1);
    auto bracketed = parse_markdown("- [a] literal\n- [x] done");
    assert(bracketed.objects.size() == 2 && bracketed.objects[0].as<Bullet>() &&
           bracketed.objects[1].as<Task>());
    auto unmatched = parse_markdown("Unfinished $x\n\n```c++\n42");
    assert(unmatched.objects.empty() && unmatched.code.size() == 1);
    if (argc < 2 || std::string(argv[1]) != "--gtk") {
        std::cout << "Markdown checks passed\n";
        return 0;
    }
    gtk_init();
    init_math((std::filesystem::canonical(argv[0]).parent_path() / "MicroTeX/res").string());
    auto win = gtk_window_new();
    auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    auto split = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    auto side = gtk_label_new("Files");
    gtk_widget_set_size_request(side, 180, -1);
    gtk_paned_set_start_child(GTK_PANED(split), side);
    gtk_paned_set_resize_start_child(GTK_PANED(split), false);
    gtk_paned_set_shrink_start_child(GTK_PANED(split), false);
    gtk_paned_set_position(GTK_PANED(split), 180);
    gtk_paned_set_end_child(GTK_PANED(split), box);
    gtk_window_set_child(GTK_WINDOW(win), split);
    Editor editor;
    gtk_box_append(GTK_BOX(box), editor.widget());
    gtk_box_append(GTK_BOX(box), editor.language_picker());
    editor.load(sample, ".");
    editor.refresh();
    assert(editor.text() == sample);
    auto b = GTK_TEXT_BUFFER(editor.write_buffer());
    assert(gtk_text_buffer_get_char_count(b) > g_utf8_strlen(sample.c_str(), -1));
    editor.jump(sample.find("bold") + 2);
    editor.refresh();
    gtk_text_buffer_insert_at_cursor(b, "ñ", -1);
    editor.refresh();
    std::string expected = sample;
    expected.insert(sample.find("bold") + 2, "ñ");
    assert(editor.text() == expected);
    editor.toggle();
    assert(editor.text() == expected);
    assert(gtk_text_buffer_get_char_count(editor.active_buffer()) == g_utf8_strlen(expected.c_str(), -1));
    assert(gtk_text_buffer_get_char_count(b) > gtk_text_buffer_get_char_count(editor.active_buffer()));
    editor.undo(false);
    editor.refresh();
    assert(editor.text() == sample);
    editor.undo(true);
    editor.refresh();
    assert(editor.text() == expected);
    editor.toggle();
    editor.jump(expected.find("print"));
    editor.refresh();
    assert(gtk_widget_get_visible(editor.language_picker()));
    auto menu = GTK_DROP_DOWN(editor.language_picker());
    auto model = gtk_drop_down_get_model(menu);
    for (guint i = 0; i < g_list_model_get_n_items(model); ++i) {
        if (std::string(gtk_string_list_get_string(GTK_STRING_LIST(model), i)) == "Rust") {
            gtk_drop_down_set_selected(menu, i);
            break;
        }
    }
    assert(editor.text().find("```rust\nprint") != std::string::npos);
    editor.undo(false);
    editor.refresh();
    assert(editor.text() == expected);
    editor.load("```cpp", ".");
    editor.refresh();
    editor.jump(6);
    assert(editor.enter());
    assert(editor.text() == "```cpp\n\n```");
    editor.load("~~~tex\n$$\n~~~", ".");
    editor.jump(9);
    assert(!editor.enter() && editor.text() == "~~~tex\n$$\n~~~");
    editor.load("~~~python\n    pass\n~~~", ".");
    editor.jump(18);
    assert(editor.enter() && editor.text() == "~~~python\n    pass\n    \n~~~");
    editor.undo(false);
    assert(editor.text() == "~~~python\n    pass\n~~~");
    editor.load("~~~python\nx\n~~~", ".");
    editor.jump(9);
    assert(!editor.enter());
    editor.load("$$\nx\n$$", ".");
    editor.jump(2);
    assert(!editor.enter());
    editor.load("- item", ".");
    editor.jump(2);
    assert(editor.enter() && editor.text() == "- \n- item");
    editor.load("009) item", ".");
    editor.jump(9);
    assert(editor.enter() && editor.text() == "009) item\n010) ");
    editor.load("999999999. end", ".");
    editor.jump(14);
    assert(editor.enter() && editor.text() == "999999999. end\n999999999. ");
    editor.load("> > One", ".");
    editor.jump(7);
    assert(editor.enter() && editor.text() == "> > One\n> > ");
    editor.load("> 1. item", ".");
    editor.jump(9);
    assert(editor.enter() && editor.text() == "> 1. item\n> 2. ");
    const std::string quoted_fence = "> > ~~~python\n> >     pass\n> > ~~~";
    editor.load(quoted_fence, ".");
    editor.jump(quoted_fence.find("pass") + 4);
    assert(editor.enter());
    assert(editor.text() == "> > ~~~python\n> >     pass\n> >     \n> > ~~~");
    editor.load("~~~PyThOn\npass\n~~~", ".");
    editor.jump(12);
    editor.refresh();
    assert(std::string(gtk_string_object_get_string(GTK_STRING_OBJECT(
               gtk_drop_down_get_selected_item(GTK_DROP_DOWN(editor.language_picker()))))) == "Python");
    editor.load("~~~python title=example", ".");
    editor.jump(editor.text().size());
    assert(editor.enter() && editor.text() == "~~~python title=example\n\n~~~");
    editor.load("one\n  \ntwo", ".");
    editor.jump(6);
    assert(!editor.enter());
    editor.load("before $xy$ after", ".");
    editor.jump(9);
    assert(!editor.enter());
    editor.load("a`b", ".");
    GtkTextIter a_fmt, z_fmt;
    gtk_text_buffer_get_bounds(b, &a_fmt, &z_fmt);
    gtk_text_buffer_select_range(b, &z_fmt, &a_fmt);
    editor.format("`", "`");
    assert(editor.text() == "``a`b``");
    editor.format("`", "`");
    assert(editor.text() == "a`b");
    editor.load("", ".");
    editor.format("\n$$\n", "\n$$\n");
    assert(editor.text() == "$$\n\n$$");
    editor.load("first\nαβ\nlast", ".");
    editor.jump(8);
    editor.select_lines();
    assert(editor.selected_text() == "αβ\n");
    editor.load("first\nαβ", ".");
    editor.jump(8);
    editor.duplicate();
    assert(editor.text() == "first\nαβ\nαβ");
    editor.undo(false);
    assert(editor.text() == "first\nαβ");
    editor.load("first\nαβ\nlast", ".");
    editor.jump(12);
    editor.delete_lines();
    assert(editor.text() == "first\nαβ");
    editor.undo(false);
    assert(editor.text() == "first\nαβ\nlast");
    editor.load("one\nβ\nthree", ".");
    editor.jump(4);
    editor.select_lines();
    editor.move_lines(true);
    assert(editor.text() == "one\nthree\nβ" && editor.selected_text() == "β");
    editor.move_lines(false);
    assert(editor.text() == "one\nβ\nthree");
    editor.load("~~~\nα\n  β\n~~~", ".");
    editor.jump(4);
    editor.refresh();
    GtkTextIter indent_a, indent_b;
    gtk_text_buffer_get_iter_at_line(b, &indent_a, 1);
    gtk_text_buffer_get_iter_at_line(b, &indent_b, 3);
    gtk_text_buffer_select_range(b, &indent_b, &indent_a);
    assert(editor.indent_code() && editor.text() == "~~~\n    α\n      β\n~~~");
    assert(editor.indent_code(true) && editor.text() == "~~~\nα\n  β\n~~~");
    editor.load("before `foo bar` after", ".");
    editor.jump(11);
    assert(!editor.enter());
    editor.load("x", ".");
    editor.select_lines();
    editor.format("\n$$\n", "\n$$\n");
    assert(editor.text() == "$$\nx\n$$");
    editor.format("\n$$\n", "\n$$\n");
    assert(editor.text() == "x");
    editor.load("café here", ".");
    editor.jump(5);
    editor.format("# ", "", true);
    assert(editor.text() == "# café here" && !gtk_text_buffer_get_has_selection(b));
    editor.load("- [x] one", ".");
    editor.refresh();
    editor.jump(9);
    assert(editor.enter());
    assert(editor.text() == "- [x] one\n- [ ] ");
    editor.refresh();
    assert(editor.enter());
    assert(editor.text() == "- [x] one\n");
    editor.load("$$", ".");
    editor.refresh();
    editor.jump(2);
    assert(editor.enter());
    assert(editor.text() == "$$\n\n$$");
    auto long_token = std::string(50000, 'x');
    editor.load(long_token, ".");
    editor.jump(long_token.size());
    assert(editor.text() == long_token);
    editor.load("", ".");
    // Frames exercise GTK's text layout and snapshot paths during a scrolled switch.
    gtk_window_set_default_size(GTK_WINDOW(win), 800, 500);
    gtk_window_present(GTK_WINDOW(win));
    render_frames(50);
    check_projection_updates(editor);
    check_table_focus(editor);
    check_decoration_frames(editor);
    check_live_preview_deletion(editor);
    check_typing_over_selection(editor);
    std::string long_item = "-";
    for (int i = 0; i < 10000; ++i)
        long_item += " word";
    editor.load(long_item, ".");
    GtkTextIter item_end;
    gtk_text_buffer_get_end_iter(b, &item_end);
    gtk_text_buffer_place_cursor(b, &item_end);
    assert(editor.enter() && editor.text() == long_item + "\n- ");
    check_math_layout();
    check_heading_math(editor);
    check_picture_resolution(editor);
    check_code_spacing(editor);
    check_code_undo(editor);
    check_formula_search(editor);
    check_copy_code(editor);
    check_block_selection(editor);
    check_clipboard(editor);
    std::string article;
    for (int i = 0; i < 75; ++i)
        article += "## A section\n\nA café with $x_{t+1}$ and **emphasis**.\n\n";
    editor.load(article, ".");
    editor.refresh();
    render_frames(75);
    auto search = gtk_source_search_context_new(editor.write_buffer(), nullptr);
    GtkTextIter at;
    gtk_text_buffer_get_start_iter(b, &at);
    while (!gtk_text_iter_get_child_anchor(&at) && gtk_text_iter_forward_char(&at)) {
    }
    auto anchor = gtk_text_iter_get_child_anchor(&at);
    assert(anchor);
    g_object_ref(anchor);
    for (int i = 0; i < 40; ++i) {
        auto adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(editor.active_view()));
        gtk_adjustment_set_value(adj, gtk_adjustment_get_upper(adj) * (1 + i % 7) / 10.);
        editor.toggle();
        render_frames(22);
        assert(!gtk_text_child_anchor_get_deleted(anchor));
    }
    g_object_unref(search);
    editor.toggle();
    auto raw = editor.active_buffer();
    auto start = article.rfind("café");
    GtkTextIter a, z;
    gtk_text_buffer_get_iter_at_offset(raw, &a,
                                       g_utf8_pointer_to_offset(article.data(), article.data() + start));
    z = a;
    gtk_text_iter_forward_chars(&z, 4);
    gtk_text_buffer_select_range(raw, &z, &a);
    editor.toggle();
    assert(selected(editor.active_buffer()) == "café");
    editor.toggle();
    assert(selected(editor.active_buffer()) == "café");
    gtk_text_buffer_begin_user_action(raw);
    gtk_text_buffer_delete_selection(raw, true, true);
    gtk_text_buffer_insert_at_cursor(raw, "cafè", -1);
    gtk_text_buffer_end_user_action(raw);
    editor.toggle();
    gtk_text_buffer_get_bounds(b, &a, &z);
    char *projected = gtk_text_buffer_get_text(b, &a, &z, true);
    std::string edited = article;
    edited.replace(start, std::string("café").size(), "cafè");
    assert(editor.text() == edited && projected == edited);
    assert(!gtk_text_child_anchor_get_deleted(anchor));
    g_free(projected);
    g_object_unref(anchor);
    editor.undo(false);
    assert(editor.text() == article);
    editor.set_zoom(110);
    assert(editor.zoom_percent() == 110);
    editor.set_zoom(1000);
    assert(editor.zoom_percent() == 220);
    editor.toggle();
    editor.set_zoom(1);
    assert(editor.zoom_percent() == 60);
    editor.set_zoom(100);
    editor.load("## Other file\n\n$x$\n", ".");
    editor.toggle();
    assert(gtk_text_buffer_get_char_count(b) > gtk_text_buffer_get_char_count(raw));
    check_quote_layout(editor);
    check_math_macros(editor);
    render_frames(70);
    int window_width = gtk_widget_get_width(win);
    int narrow = gtk_widget_get_width(editor.write_view());
    auto allocate_split = [&] {
        gtk_widget_allocate(split, gtk_widget_get_width(split), gtk_widget_get_height(split), -1, nullptr);
    };
    gtk_widget_set_visible(side, false);
    allocate_split();
    assert(gtk_widget_get_width(editor.write_view()) >= narrow + 175);
    gtk_widget_set_visible(side, true);
    allocate_split();
    assert(gtk_widget_get_width(editor.write_view()) == narrow && gtk_widget_get_width(win) == window_width);
    auto settings = gtk_widget_get_settings(editor.write_view());
    gboolean previous_dark;
    g_object_get(settings, "gtk-application-prefer-dark-theme", &previous_dark, nullptr);
    g_object_set(settings, "gtk-application-prefer-dark-theme", true, nullptr);
    render_frames(120);
    auto scheme = gtk_source_buffer_get_style_scheme(editor.source_buffer());
    assert(std::string(gtk_source_style_scheme_get_id(scheme)) == "Adwaita-dark");
    g_object_set(settings, "gtk-application-prefer-dark-theme", previous_dark, nullptr);
    render_frames(120);
    editor.set_fonts("DejaVu Serif", "Liberation Mono");
    render_frames(60);
    auto font_at = [](GtkWidget *widget) {
        auto desc = pango_context_get_font_description(gtk_widget_get_pango_context(widget));
        return std::string(pango_font_description_get_family(desc));
    };
    assert(font_at(editor.write_view()).find("DejaVu Serif") != std::string::npos);
    auto tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(b), "code-block");
    char *family;
    g_object_get(tag, "family", &family, nullptr);
    assert(std::string(family) == "Liberation Mono");
    g_free(family);
    editor.toggle();
    render_frames(60);
    assert(font_at(editor.active_view()).find("Liberation Mono") != std::string::npos);
    gtk_window_destroy(GTK_WINDOW(win));
    auto app = gtk_application_new("io.github.alexshtf.Scrollcase.WindowRegression", G_APPLICATION_NON_UNIQUE);
    connect_editor_window(app);
    assert(g_application_register(G_APPLICATION(app), nullptr, nullptr));
    for (int i = 0; i < 2; ++i) {
        g_application_activate(G_APPLICATION(app));
        auto current = gtk_application_get_active_window(app);
        assert(GTK_IS_APPLICATION_WINDOW(current));
        gtk_window_destroy(current);
        render_frames(30);
        assert(!gtk_application_get_windows(app));
    }
    g_object_unref(app);
    std::cout << "GTK editing checks passed\n";
}
