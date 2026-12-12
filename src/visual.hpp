#pragma once
#include "markdown.hpp"
#include <cairo.h>
#include <gdk/gdk.h>
#include <memory>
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
