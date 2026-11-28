// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// onboard-cpp: on-screen keyboard, a C++ port of Onboard.

#include "core/config.hpp"
#include "core/log.hpp"
#include "platform/key_synth.hpp"
#include "ui/application.hpp"
#include "ui/dbus_service.hpp"

#include <glib-unix.h>
#include <gtk/gtk.h>
#ifdef ONBOARD_HAVE_LAYER_SHELL
#include <gtk-layer-shell/gtk-layer-shell.h>
#endif

#include <unistd.h>

#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

using namespace onboard;

#ifndef ONBOARD_DATA_DIR
#define ONBOARD_DATA_DIR "/usr/share/onboard-cpp"
#endif
#ifndef ONBOARD_VERSION
#define ONBOARD_VERSION "0.0.0"
#endif

namespace {

gchar* opt_layout = nullptr;
gchar* opt_theme = nullptr;
gchar* opt_size = nullptr;
gint opt_x = -1, opt_y = -1;
gboolean opt_dock = FALSE, opt_no_dock = FALSE;
gboolean opt_hidden = FALSE, opt_toggle = FALSE, opt_show = FALSE;
gboolean opt_list_layouts = FALSE, opt_list_themes = FALSE, opt_version = FALSE;
gchar* opt_debug = nullptr;
gchar* opt_key_synth = nullptr;
gboolean opt_x11 = FALSE;
gdouble opt_startup_delay = 0.0;

const GOptionEntry entries[] = {
    {"layout", 'l', 0, G_OPTION_ARG_STRING, &opt_layout, "Layout name or file", "LAYOUT"},
    {"theme", 't', 0, G_OPTION_ARG_STRING, &opt_theme, "Theme name or file", "THEME"},
    {"size", 's', 0, G_OPTION_ARG_STRING, &opt_size, "Window size", "WIDTHxHEIGHT"},
    {"position-x", 'x', 0, G_OPTION_ARG_INT, &opt_x, "Window x position", "X"},
    {"position-y", 'y', 0, G_OPTION_ARG_INT, &opt_y, "Window y position", "Y"},
    {"dock", 0, 0, G_OPTION_ARG_NONE, &opt_dock, "Dock to the screen edge", nullptr},
    {"no-dock", 0, 0, G_OPTION_ARG_NONE, &opt_no_dock, "Don't dock", nullptr},
    {"hidden", 0, 0, G_OPTION_ARG_NONE, &opt_hidden, "Start hidden", nullptr},
    {"show", 0, 0, G_OPTION_ARG_NONE, &opt_show, "Show the keyboard of a running instance", nullptr},
    {"toggle", 0, 0, G_OPTION_ARG_NONE, &opt_toggle, "Toggle the keyboard of a running instance", nullptr},
    {"key-synth", 0, 0, G_OPTION_ARG_STRING, &opt_key_synth, "Key synthesis: auto, xtest, uinput", "BACKEND"},
    {"x11", 0, 0, G_OPTION_ARG_NONE, &opt_x11, "Force the X11 (XWayland) backend on Wayland", nullptr},
    {"startup-delay", 0, 0, G_OPTION_ARG_DOUBLE, &opt_startup_delay,
     "Wait before connecting to the display (for autostart)", "SECONDS"},
    {"list-layouts", 0, 0, G_OPTION_ARG_NONE, &opt_list_layouts, "List available layouts", nullptr},
    {"list-themes", 0, 0, G_OPTION_ARG_NONE, &opt_list_themes, "List available themes", nullptr},
    {"debug", 'd', 0, G_OPTION_ARG_STRING, &opt_debug, "Log level: error, warning, info, debug", "LEVEL"},
    {"version", 'v', 0, G_OPTION_ARG_NONE, &opt_version, "Print the version", nullptr},
    {nullptr, 0, 0, G_OPTION_ARG_NONE, nullptr, nullptr, nullptr},
};

/// Re-run ourselves with GDK_BACKEND=x11 (XWayland).
[[noreturn]] void reexec_with_x11(char** argv)
{
    setenv("GDK_BACKEND", "x11", 1);
    execv("/proc/self/exe", argv);
    execvp(argv[0], argv);
    std::perror("execv");
    std::exit(1);
}

gboolean on_unix_signal(gpointer app)
{
    static_cast<Application*>(app)->quit();
    return G_SOURCE_REMOVE;
}

}  // namespace

int main(int argc, char** argv)
{
    std::setlocale(LC_ALL, "");
    g_set_prgname("onboard-cpp");  // WM_CLASS and Wayland app_id
    g_set_application_name("Onboard");

    // Keep argv for a possible re-exec; GTK modifies argc/argv.
    std::vector<char*> orig_argv(argv, argv + argc);
    orig_argv.push_back(nullptr);

    // Wayland: prefer native Wayland with layer-shell, else XWayland.
    const char* backend = std::getenv("GDK_BACKEND");
    const bool wayland_session = is_wayland_session();
    for (int i = 1; i < argc; ++i)
        if (std::strcmp(argv[i], "--x11") == 0)
            setenv("GDK_BACKEND", "x11", 1);
#ifndef ONBOARD_HAVE_LAYER_SHELL
    if (wayland_session && !backend)
        setenv("GDK_BACKEND", "x11", 1);
#endif

    // Memory: GDK 3 initializes OpenGL on X11 to pick visuals, which maps
    // Mesa and LLVM (~45 MB RSS) although nothing here draws with GL. The
    // AT-SPI bridge exports our own widgets to the accessibility bus, which
    // an on-screen keyboard doesn't need. Both can be overridden from the
    // environment. GDK reads GDK_GL while parsing options, so set it first;
    // both are unset again once GTK is up, so launched programs don't
    // inherit them.
    const bool set_gl = !g_getenv("GDK_GL");
    const bool set_at = !g_getenv("NO_AT_BRIDGE");
    if (set_gl)
        g_setenv("GDK_GL", "disable", TRUE);
    if (set_at)
        g_setenv("NO_AT_BRIDGE", "1", TRUE);

    // Parse options without opening the display, so informational options
    // work anywhere; the display is opened below.
    GError* error = nullptr;
    GOptionContext* octx = g_option_context_new("- on-screen keyboard");
    g_option_context_add_main_entries(octx, entries, nullptr);
    g_option_context_add_group(octx, gtk_get_option_group(FALSE));
    const bool parsed = g_option_context_parse(octx, &argc, &argv, &error);
    g_option_context_free(octx);
    if (!parsed) {
        std::cerr << (error ? error->message : "invalid options") << "\n";
        g_clear_error(&error);
        return 1;
    }

    if (opt_version) {
        std::cout << "onboard-cpp " << ONBOARD_VERSION << "\n";
        return 0;
    }
    if (opt_debug) {
        LogLevel level;
        if (parse_log_level(opt_debug, level))
            set_log_level(level);
    }

    const char* env_data = std::getenv("ONBOARD_CPP_DATA_DIR");
    Config config(env_data && *env_data ? env_data : ONBOARD_DATA_DIR);
    config.load();

    if (opt_list_layouts) {
        for (const auto& info : config.list_layouts())
            std::cout << info.filename.stem().string() << "\t" << info.summary << "\n";
        return 0;
    }
    if (opt_list_themes) {
        for (const auto& [base, name] : config.list_themes())
            std::cout << base << "\t" << name << "\n";
        return 0;
    }

    // Autostart: give the session (compositor, panel) time to come up.
    if (opt_startup_delay > 0.0)
        g_usleep(static_cast<gulong>(std::min(opt_startup_delay, 60.0) * G_USEC_PER_SEC));

    if (!gtk_init_check(&argc, &argv)) {
        std::cerr << "onboard-cpp: cannot open display\n";
        return 1;
    }
    if (set_gl)
        g_unsetenv("GDK_GL");
    if (set_at)
        g_unsetenv("NO_AT_BRIDGE");

    // A second start shows (or toggles) the running keyboard.
    if (forward_to_running_instance(opt_toggle)) {
        OB_INFO("main", "forwarded to the running instance");
        return 0;
    }
    if (opt_toggle || opt_show)
        return 0;  // nothing running to talk to, don't start a new instance

    CommandLineOptions options;
    if (opt_layout)
        options.layout = opt_layout;
    if (opt_theme)
        options.theme = opt_theme;
    if (opt_size) {
        int w = 0, h = 0;
        if (std::sscanf(opt_size, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
            options.width = w;
            options.height = h;
        }
    }
    if (opt_x >= 0)
        options.x = opt_x;
    if (opt_y >= 0)
        options.y = opt_y;
    if (opt_dock)
        options.dock = true;
    if (opt_no_dock)
        options.dock = false;
    options.start_hidden = opt_hidden;
    if (opt_key_synth) {
        const std::string ks = opt_key_synth;
        config.settings().key_synth = ks == "xtest"    ? KeySynthKind::XTest
                                      : ks == "uinput" ? KeySynthKind::UInput
                                      : ks == "none"   ? KeySynthKind::Disabled
                                                       : KeySynthKind::Auto;
    }

    // gdkwayland.h would pull in wayland-client headers; the type name will do.
    const bool wayland_display =
        std::strcmp(G_OBJECT_TYPE_NAME(gdk_display_get_default()), "GdkWaylandDisplay") == 0;
    if (wayland_display) {
#ifdef ONBOARD_HAVE_LAYER_SHELL
        if (gtk_layer_is_supported()) {
            options.use_layer_shell = true;
            OB_INFO("main", "Wayland with layer-shell");
        }
        else
#endif
        {
            // Without layer-shell the keyboard would take the focus.
            OB_INFO("main", "compositor lacks layer-shell, restarting on XWayland");
            reexec_with_x11(orig_argv.data());
        }
    }
    if (wayland_session && !options.use_layer_shell)
        OB_INFO("main", "running on XWayland");
    (void)backend;

    Application app(config, options);
    if (!app.init())
        return 1;

    g_unix_signal_add(SIGINT, on_unix_signal, &app);
    g_unix_signal_add(SIGTERM, on_unix_signal, &app);
    g_unix_signal_add(SIGHUP, on_unix_signal, &app);

    gtk_main();
    return 0;
}
