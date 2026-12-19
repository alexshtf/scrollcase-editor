#pragma once
#include "markdown.hpp"
#include <array>
#include <cairo.h>
#include <gdk/gdk.h>
#include <memory>

inline constexpr double prose_font_size = 17;
// Indexed by Markdown heading level, with zero for body text.
inline constexpr std::array<double, 7> heading_scales{1., 1.95, 1.58, 1.32, 1.16, 1.08, 1.};

struct Visual {
    int width = 0, height = 0;
    std::shared_ptr<cairo_surface_t> surface;
    int depth = 0;
    std::vector<int> row_heights;
    std::shared_ptr<GdkTexture> texture;
};
void init_math(const std::string &resources);
struct RenderSettings {
    std::string folder, workspace;
    std::string family = "Noto Serif";
    double pixel_density = 1;
    bool dark = false;
};
Visual paint_object(const Object::Content &content, int width, const RenderSettings &settings = {});
