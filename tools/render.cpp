// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// onboard-cpp-render: render a layout with a theme into a PNG file.
// Useful to check layouts and themes without running the keyboard.
//
//   onboard-cpp-render -l Compact -t Nightshade -s 900x320 -o out.png

#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "core/us_keymap.hpp"
#include "platform/keymap_gdk.hpp"
#include "render/renderer.hpp"

#include <gdk/gdk.h>
#include <pango/pangocairo.h>

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using namespace onboard;

#ifndef ONBOARD_DATA_DIR
#define ONBOARD_DATA_DIR "/usr/share/onboard-cpp"
#endif

namespace {

fs::path find_file(const std::string& name, const fs::path& dir, const char* ext)
{
    fs::path p(name);
    if (fs::exists(p))
        return p;
    p = dir / (name + ext);
    return p;
}

void usage()
{
    std::cerr << "usage: onboard-cpp-render [-d DATA_DIR] [-l LAYOUT] [-t THEME] [-s WxH] [-L LAYER] "
                 "[-m MODMASK] [--opaque] [--pressed KEYID] [--active KEYID] -o OUT.png\n";
}

}  // namespace

int main(int argc, char** argv)
{
    // A display is optional: without one, labels come from a built-in US keymap.
    const bool have_display = gdk_init_check(&argc, &argv);

    fs::path data_dir = ONBOARD_DATA_DIR;
    std::string layout_name = "Compact", theme_name = "Classic Onboard", out, layer;
    std::vector<std::string> pressed, active;
    int width = 900, height = 320;
    uint32_t mods = 0;
    bool opaque = false;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "-d")
            data_dir = next();
        else if (a == "-l")
            layout_name = next();
        else if (a == "-t")
            theme_name = next();
        else if (a == "-o")
            out = next();
        else if (a == "-L")
            layer = next();
        else if (a == "-m")
            mods = static_cast<uint32_t>(std::stoul(next()));
        else if (a == "--opaque")
            opaque = true;
        else if (a == "--pressed")
            pressed.push_back(next());
        else if (a == "--active")
            active.push_back(next());
        else if (a == "-s") {
            const std::string s = next();
            width = std::stoi(s.substr(0, s.find('x')));
            height = std::stoi(s.substr(s.find('x') + 1));
        }
        else if (a == "-v")
            set_log_level(LogLevel::Debug);
        else {
            usage();
            return 2;
        }
    }
    if (out.empty()) {
        usage();
        return 2;
    }

    std::unique_ptr<Keymap> keymap;
    if (have_display)
        keymap = std::make_unique<GdkKeymapAdapter>(gdk_display_get_default());
    else
        keymap = std::make_unique<UsKeymap>();

    auto theme = Theme::load(find_file(theme_name, data_dir / "themes", ".theme"));
    if (!theme)
        return 1;
    auto scheme = ColorScheme::load(data_dir / "themes" / (theme->color_scheme_basename + ".colors"));

    LayoutLoadOptions opt;
    opt.keymap = keymap.get();
    opt.theme = &*theme;
    opt.color_scheme = scheme ? &*scheme : nullptr;
    opt.layout_dirs = {data_dir / "layouts"};
    std::unique_ptr<LayoutRoot> layout;
    try {
        layout = load_layout(find_file(layout_name, data_dir / "layouts", ".onboard"), opt);
    }
    catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return 1;
    }

    // layer visibility as the keyboard would set it
    const auto& layer_ids = layout->layer_ids();
    std::vector<LayerId> visible{std::nullopt};
    if (!layer_ids.empty())
        visible.emplace_back(layer_ids[0]);
    if (!layer.empty())
        visible.emplace_back(layer);
    layout->set_visible_layers(visible);

    for (Key* k : layout->item().keys()) {
        for (const auto& id : pressed)
            if (k->id == id)
                k->pressed = true;
        for (const auto& id : active)
            if (k->id == id)
                k->active = true;
    }

    ViewStyle style;
    style.supports_alpha = !opaque;
    const Rect allocation{0, 0, static_cast<double>(width), static_cast<double>(height)};
    layout->fit_inside_canvas(allocation.deflate(style.frame_width));

    PangoContext* pctx = have_display ? gdk_pango_context_get()
                                      : pango_font_map_create_context(pango_cairo_font_map_get_default());
    Renderer renderer(pctx);
    g_object_unref(pctx);
    renderer.set_theme(&*theme);
    renderer.set_color_scheme(opt.color_scheme);
    renderer.set_image_dirs({data_dir / "layouts" / "images"});
    renderer.update_labels(*layout, mods);

    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t* cr = cairo_create(surface);
    renderer.draw_layout(cr, *layout, style, allocation, LOD::Full, true);
    cairo_destroy(cr);
    const cairo_status_t st = cairo_surface_write_to_png(surface, out.c_str());
    cairo_surface_destroy(surface);
    if (st != CAIRO_STATUS_SUCCESS) {
        std::cerr << "writing " << out << " failed\n";
        return 1;
    }
    return 0;
}
