#include "visual.hpp"
#include <gdk/gdk.h>
#include <pangomm/init.h>
#include <pango/pangocairo.h>
#include "latex.h"
#include "platform/cairo/graphic_cairo.h"
#include "utils/utf.h"
#include <filesystem>
#include <functional>
#include <cmath>
#include <regex>

G_DEFINE_AUTOPTR_CLEANUP_FUNC(cairo_t, cairo_destroy)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(cairo_surface_t, cairo_surface_destroy)

void init_math(const std::string &resources) {
    Pango::init();
    tex::LaTeX::init(resources);
}
namespace {
Visual canvas(int w, int h, double density, const std::function<void(cairo_t *)> &draw) {
    if (w < 1 || h < 1 || w > 4096 || h > 8192 || (long)w * h > 5000000)
        return {};
    density = std::clamp(density, 2., std::sqrt(20000000. / (double(w) * h)));
    int pixels_w = std::max(1, int(std::floor(w * density)));
    int pixels_h = std::max(1, int(std::floor(h * density)));
    g_autoptr(cairo_surface_t) surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pixels_w, pixels_h);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS)
        return {};
    cairo_surface_set_device_scale(surf, double(pixels_w) / w, double(pixels_h) / h);
    g_autoptr(cairo_t) cr = cairo_create(surf);
    draw(cr);
    return {w, h, {g_steal_pointer(&surf), cairo_surface_destroy}, 0, {}, {}};
}
void ink(cairo_t *cr, bool dark) {
    double v = dark ? .88 : .16;
    cairo_set_source_rgb(cr, v, v, v);
}
PangoLayout *label(cairo_t *cr, const std::string &text, int size, const std::string &family,
                   bool bold = false) {
    auto l = pango_cairo_create_layout(cr);
    g_autoptr(PangoFontDescription) font = pango_font_description_new();
    pango_font_description_set_family(font, family.c_str());
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    if (bold)
        pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
    pango_layout_set_font_description(l, font);
    pango_layout_set_text(l, text.c_str(), text.size());
    return l;
}

struct Painter {
    const RenderSettings &settings;
    int width;

    Visual operator()(const InlineMath &math) const {
        return equation(math, false, prose_font_size * heading_scales.at(math.heading_level));
    }
    Visual operator()(const DisplayMath &math) const {
        return equation(math, true, 21);
    }
    Visual equation(const Equation &math, bool display, float font_size) const {
        try {
            std::string input = math.tex, number;
            static const std::regex starred(R"(\\operatorname\*\s*\{([^{}]*)\})");
            static const std::regex tag(R"(\\tag\s*\{([^{}]*)\})");
            input = std::regex_replace(input, starred, R"(\mathop{\mathrm{$1}})");
            static const std::regex unnumbered(R"(\\(begin|end)\{align\*\})");
            input = std::regex_replace(input, unnumbered, R"(\$1{aligned})");
            std::smatch m;
            if (display && std::regex_search(input, m, tag)) {
                number = "(" + m[1].str() + ")";
                input.erase(m.position(), m.length());
            }
            if (!display)
                input = "\\textstyle " + input;
            std::unique_ptr<tex::TeXRender> eq(tex::LaTeX::parse(
                tex::utf82wide(input), width, font_size, 4, settings.dark ? 0xffdedede : 0xff2b2928));
            int w = std::max(1, eq->getWidth()), h = std::max(1, eq->getHeight());
            g_autoptr(PangoLayout) tag_layout = nullptr;
            int tag_width = 0, tag_height = 0;
            if (!number.empty()) {
                g_autoptr(cairo_surface_t) scratch = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
                g_autoptr(cairo_t) measure = cairo_create(scratch);
                tag_layout = label(measure, number, 15, settings.family);
                pango_layout_get_pixel_size(tag_layout, &tag_width, &tag_height);
            }
            int reserve = tag_layout ? tag_width + 12 : 0;
            double scale = std::min(1.0, double(std::max(40, width - reserve * 2)) / w);
            int formula_width = std::ceil(w * scale) + 4;
            int image_width = number.empty() ? formula_width : width;
            int image_height = std::max(int(std::ceil(h * scale)), tag_height) + 4;
            auto image = canvas(image_width, image_height, settings.pixel_density, [&](auto cr) {
                cairo_save(cr);
                cairo_translate(cr, (image_width - formula_width) / 2.,
                                (image_height - 4 - h * scale) / 2.);
                cairo_scale(cr, scale, scale);
                tex::Graphics2D_cairo graphics(
                    Cairo::RefPtr<Cairo::Context>(new Cairo::Context(cr, false)));
                eq->draw(graphics, 2, 2);
                cairo_restore(cr);
                if (tag_layout) {
                    ink(cr, settings.dark);
                    cairo_move_to(cr, width - tag_width - 4, (image_height - tag_height) / 2.);
                    pango_cairo_show_layout(cr, tag_layout);
                }
            });
            image.depth = std::round(eq->getDepth() * scale) + 2;
            return image;
        } catch (const std::exception &) {
            return {};
        }
    }
    Visual operator()(const Literal &literal) const {
        g_autoptr(cairo_surface_t) temp = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
        g_autoptr(cairo_t) context = cairo_create(temp);
        g_autoptr(PangoLayout) l = label(context, literal.text, 16, settings.family);
        int w, h;
        pango_layout_get_pixel_size(l, &w, &h);
        auto result = canvas(w, h, settings.pixel_density, [&](auto cr) {
            ink(cr, settings.dark);
            pango_cairo_show_layout(cr, l);
        });
        return result;
    }
    Visual operator()(Rule) const {
        return canvas(width, 14, settings.pixel_density, [&](auto cr) {
            cairo_set_source_rgba(cr, .5, .5, .5, .45);
            cairo_rectangle(cr, 0, 6, width, 1);
            cairo_fill(cr);
        });
    }
    Visual operator()(Bullet) const {
        return canvas(11, 18, settings.pixel_density, [&](auto cr) {
            ink(cr, settings.dark);
            cairo_arc(cr, 5, 10, 2.7, 0, 2 * M_PI);
            cairo_fill(cr);
        });
    }
    Visual operator()(Task task) const {
        return canvas(19, 18, settings.pixel_density, [&](auto cr) {
            ink(cr, settings.dark);
            cairo_set_line_width(cr, 1.4);
            cairo_rectangle(cr, 2, 2, 13, 13);
            cairo_stroke(cr);
            if (task.checked) {
                cairo_move_to(cr, 4, 8);
                cairo_line_to(cr, 7, 11);
                cairo_line_to(cr, 13, 4);
                cairo_stroke(cr);
            }
        });
    }
    Visual operator()(const Image &source) const {
        auto destination = source.destination;
        if (destination.find("://") != std::string::npos || destination.empty())
            return {};
        std::filesystem::path base = settings.folder;
        std::error_code ec;
        if (!settings.workspace.empty() && destination.front() == '/' &&
            !std::filesystem::is_regular_file(destination, ec)) {
            destination = std::filesystem::path(destination).relative_path().string();
            base = settings.workspace;
        }
        g_autofree char *decoded = g_uri_unescape_string(destination.c_str(), nullptr);
        if (!decoded)
            return {};
        auto path = base / decoded;
        int original_w = 0, original_h = 0;
        auto format = gdk_pixbuf_get_file_info(path.c_str(), &original_w, &original_h);
        if (!format || original_w <= 0 || original_h <= 0)
            return {};
        double scale = std::min({1., double(width) / original_w, 420. / original_h});
        Visual image;
        image.width = std::max(1, int(std::lround(original_w * scale)));
        image.height = std::max(1, int(std::lround(original_h * scale)));
        double decode_scale = scale * settings.pixel_density;
        if (!gdk_pixbuf_format_is_scalable(format))
            decode_scale = std::min(1., decode_scale);
        int pixels_w = std::max(1, int(std::ceil(original_w * decode_scale)));
        int pixels_h = std::max(1, int(std::ceil(original_h * decode_scale)));
        g_autoptr(GdkPixbuf) p = gdk_pixbuf_new_from_file_at_scale(path.c_str(), pixels_w, pixels_h, true, nullptr);
        if (!p)
            return {};
        g_autoptr(GBytes) bytes = gdk_pixbuf_read_pixel_bytes(p);
        auto layout = gdk_pixbuf_get_has_alpha(p) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8;
        image.texture = {gdk_memory_texture_new(gdk_pixbuf_get_width(p), gdk_pixbuf_get_height(p), layout,
                                                bytes, gdk_pixbuf_get_rowstride(p)),
                         g_object_unref};
        return image;
    }
    Visual operator()(const Table &table) const {
        const auto &rows = table.rows;
        if (rows.empty() || rows.front().cells.empty())
            return {};
        int cols = rows.front().cells.size(), cw = width / cols;
        if (cw < 16)
            return {};
        g_autoptr(cairo_surface_t) scratch = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
        g_autoptr(cairo_t) measure = cairo_create(scratch);
        std::vector<int> heights;
        int height = 1;
        auto cell = [&](cairo_t *cr, int row, int col) {
            auto layout = label(cr, rows[row].cells[col].text, 15, settings.family, row == 0);
            pango_layout_set_width(layout, (cw - 14) * PANGO_SCALE);
            pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
            if (col < int(table.align.size()))
                pango_layout_set_alignment(layout, table.align[col] == 'r'   ? PANGO_ALIGN_RIGHT
                                                   : table.align[col] == 'c' ? PANGO_ALIGN_CENTER
                                                                             : PANGO_ALIGN_LEFT);
            return layout;
        };
        for (int i = 0; i < int(rows.size()); ++i) {
            int rh = 28;
            for (int j = 0; j < std::min(cols, int(rows[i].cells.size())); ++j) {
                g_autoptr(PangoLayout) l = cell(measure, i, j);
                int h;
                pango_layout_get_pixel_size(l, nullptr, &h);
                rh = std::max(rh, h + 12);
            }
            heights.push_back(rh);
            height += rh;
        }
        auto result = canvas(cw * cols + 1, height, settings.pixel_density, [&](auto cr) {
            int y = 0;
            for (int i = 0; i < int(rows.size()); ++i) {
                for (int j = 0; j < std::min(cols, int(rows[i].cells.size())); ++j) {
                    if (i == 0) {
                        cairo_set_source_rgba(cr, .5, .5, .5, .12);
                        cairo_rectangle(cr, j * cw, y, cw, heights[i]);
                        cairo_fill(cr);
                    }
                    cairo_set_source_rgba(cr, .5, .5, .5, .45);
                    cairo_set_line_width(cr, 1);
                    cairo_rectangle(cr, j * cw + .5, y + .5, cw, heights[i]);
                    cairo_stroke(cr);
                    ink(cr, settings.dark);
                    g_autoptr(PangoLayout) l = cell(cr, i, j);
                    cairo_move_to(cr, j * cw + 7, y + 6);
                    pango_cairo_show_layout(cr, l);
                }
                y += heights[i];
            }
        });
        result.row_heights = std::move(heights);
        return result;
    }
};
} // namespace

Visual paint_object(const Object::Content &content, int width, const RenderSettings &settings) {
    return std::visit(Painter{settings, std::clamp(width, 100, 900)}, content);
}
