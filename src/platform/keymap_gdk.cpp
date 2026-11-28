// Copyright © 2012-2016 marmuta <marmvta@gmail.com> (label logic, osk_virtkey.c)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "keymap_gdk.hpp"

#include "core/util.hpp"

#include <gdk/gdkkeysyms.h>
#ifdef GDK_WINDOWING_X11
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <gdk/gdkx.h>
#endif

#include <cstdlib>
#include <fstream>
#include <map>

namespace onboard {

std::string label_from_keysym(uint32_t keysym)
{
    static const std::map<uint32_t, const char*> special{
        {GDK_KEY_Scroll_Lock, "Scroll\nLock"},
        {GDK_KEY_space, " "},
        {GDK_KEY_Sys_Req, "Sys Rq"},
        {GDK_KEY_Page_Up, "Page\nUp"},
        {GDK_KEY_Page_Down, "Page\nDown"},
        {GDK_KEY_Num_Lock, "Num\nLock"},
        {GDK_KEY_KP_Page_Up, "Pg Up"},
        {GDK_KEY_KP_Page_Down, "Pg Dn"},
        {GDK_KEY_KP_Home, "Home"},
        {GDK_KEY_KP_Left, "Left"},
        {GDK_KEY_KP_End, "End"},
        {GDK_KEY_KP_Up, "Up"},
        {GDK_KEY_KP_Begin, "Begin"},
        {GDK_KEY_KP_Right, "Right"},
        {GDK_KEY_KP_Enter, "Enter"},
        {GDK_KEY_KP_Down, "Down"},
        {GDK_KEY_KP_Insert, "Ins"},
        {GDK_KEY_KP_Delete, "Del"},
        {GDK_KEY_dead_grave, "ˋ"},
        {GDK_KEY_dead_acute, "ˊ"},
        {GDK_KEY_dead_circumflex, "ˆ"},
        {GDK_KEY_dead_tilde, "~"},
        {GDK_KEY_dead_macron, "ˉ"},
        {GDK_KEY_dead_breve, "˘"},
        {GDK_KEY_dead_abovedot, "˙"},
        {GDK_KEY_dead_diaeresis, "¨"},
        {GDK_KEY_dead_abovering, "˚"},
        {GDK_KEY_dead_doubleacute, "˝"},
        {GDK_KEY_dead_caron, "ˇ"},
        {GDK_KEY_dead_cedilla, "¸"},
        {GDK_KEY_dead_ogonek, "˛"},
        {GDK_KEY_dead_belowdot, "."},
        {GDK_KEY_Mode_switch, "AltGr"},
        {GDK_KEY_Multi_key, "Compose"},
    };
    if (const auto it = special.find(keysym); it != special.end())
        return it->second;

    const gunichar uc = gdk_keyval_to_unicode(keysym);
    if (uc && g_unichar_isgraph(uc))
        return utf8_encode(uc);

    const char* name = gdk_keyval_name(keysym);
    if (!name)
        return {};
    std::string s = name;
    if (s.size() > 2 && s[0] == '0' && s[1] == 'x')
        return s.substr(0, 10);  // erroneous keysym, show the hex number
    return s.substr(0, 2);
}

GdkKeymapAdapter::GdkKeymapAdapter(GdkDisplay* display)
    : display_(display), keymap_(gdk_keymap_get_for_display(display))
{
}

int GdkKeymapAdapter::current_group() const
{
#ifdef GDK_WINDOWING_X11
    if (GDK_IS_X11_DISPLAY(display_)) {
        XkbStateRec state{};
        if (XkbGetState(GDK_DISPLAY_XDISPLAY(display_), XkbUseCoreKbd, &state) == Success)
            return state.group;
    }
#endif
    return 0;
}

uint32_t GdkKeymapAdapter::modifier_state() const { return gdk_keymap_get_modifier_state(keymap_); }

std::string GdkKeymapAdapter::label_from_keycode(int keycode, uint32_t mod_mask) const
{
    guint keyval = 0;
    if (!gdk_keymap_translate_keyboard_state(keymap_, static_cast<guint>(keycode),
                                             static_cast<GdkModifierType>(mod_mask), current_group(), &keyval,
                                             nullptr, nullptr, nullptr) ||
        keyval == 0)
        return {};
    return label_from_keysym(keyval);
}

uint32_t GdkKeymapAdapter::keysym_from_keycode(int keycode, uint32_t mod_mask) const
{
    guint keyval = 0;
    if (!gdk_keymap_translate_keyboard_state(keymap_, static_cast<guint>(keycode),
                                             static_cast<GdkModifierType>(mod_mask), current_group(), &keyval,
                                             nullptr, nullptr, nullptr))
        return 0;
    return keyval;
}

std::string GdkKeymapAdapter::signature() const
{
    const SystemKeyboardLayout sl = system_layout();
    std::string sig = std::to_string(current_group()) + '|' + sl.layout + '|' + sl.variant + '|' + sl.model + '|';
    // Keycodes 9..135 cover all keys in the bundled layouts; the X11 backend
    // remaps keysyms only on the topmost spare keycodes, which stay outside.
    for (int keycode = 9; keycode <= 135; ++keycode) {
        for (uint32_t mask : {0u, static_cast<uint32_t>(GDK_SHIFT_MASK), static_cast<uint32_t>(GDK_MOD5_MASK)}) {
            sig += std::to_string(keysym_from_keycode(keycode, mask));
            sig += ',';
        }
    }
    return sig;
}

namespace {

SystemKeyboardLayout pick_group(const std::string& layouts, const std::string& variants, const std::string& model,
                                int group)
{
    SystemKeyboardLayout r;
    r.model = model;
    const auto ls = split(layouts, ',');
    const auto vs = split(variants, ',');
    if (group >= 0 && group < static_cast<int>(ls.size()))
        r.layout = std::string(trim(ls[static_cast<size_t>(group)]));
    if (group >= 0 && group < static_cast<int>(vs.size()))
        r.variant = std::string(trim(vs[static_cast<size_t>(group)]));
    return r;
}

std::map<std::string, std::string> read_shell_vars(const std::string& path)
{
    std::map<std::string, std::string> vars;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        std::string_view l = trim(line);
        if (l.empty() || l.front() == '#')
            continue;
        if (l.starts_with("export "))
            l.remove_prefix(7);
        const size_t eq = l.find('=');
        if (eq == std::string_view::npos)
            continue;
        std::string key(trim(l.substr(0, eq)));
        std::string value(trim(l.substr(eq + 1)));
        if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
            value = value.substr(1, value.size() - 2);
        vars[key] = value;
    }
    return vars;
}

}  // namespace

SystemKeyboardLayout wayland_system_layout()
{
    auto env = [](const char* n) -> std::string {
        const char* v = std::getenv(n);
        return v ? v : "";
    };
    std::string layout = env("XKB_DEFAULT_LAYOUT");
    std::string variant = env("XKB_DEFAULT_VARIANT");
    std::string model = env("XKB_DEFAULT_MODEL");

    if (layout.empty()) {
        // labwc (Raspberry Pi OS) keeps them in its environment file.
        const std::string home = env("HOME");
        std::string config_home = env("XDG_CONFIG_HOME");
        if (config_home.empty() && !home.empty())
            config_home = home + "/.config";
        if (!config_home.empty()) {
            auto vars = read_shell_vars(config_home + "/labwc/environment");
            layout = vars["XKB_DEFAULT_LAYOUT"];
            if (variant.empty())
                variant = vars["XKB_DEFAULT_VARIANT"];
            if (model.empty())
                model = vars["XKB_DEFAULT_MODEL"];
        }
    }
    if (layout.empty()) {
        auto vars = read_shell_vars("/etc/default/keyboard");
        layout = vars["XKBLAYOUT"];
        if (variant.empty())
            variant = vars["XKBVARIANT"];
        if (model.empty())
            model = vars["XKBMODEL"];
    }
    return pick_group(layout, variant, model, 0);
}

SystemKeyboardLayout GdkKeymapAdapter::system_layout() const
{
#ifdef GDK_WINDOWING_X11
    if (GDK_IS_X11_DISPLAY(display_)) {
        Display* dpy = GDK_DISPLAY_XDISPLAY(display_);
        const Atom atom = XInternAtom(dpy, "_XKB_RULES_NAMES", True);
        if (atom != None) {
            Atom type = None;
            int format = 0;
            unsigned long n = 0, after = 0;
            unsigned char* data = nullptr;
            if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), atom, 0, 1024, False, XA_STRING, &type, &format, &n,
                                   &after, &data) == Success &&
                data) {
                // rules \0 model \0 layout \0 variant \0 options
                std::vector<std::string> names;
                std::string cur;
                for (unsigned long i = 0; i < n; ++i) {
                    if (data[i] == '\0') {
                        names.push_back(cur);
                        cur.clear();
                    }
                    else {
                        cur += static_cast<char>(data[i]);
                    }
                }
                names.push_back(cur);
                XFree(data);
                names.resize(5);
                auto r = pick_group(names[2], names[3], names[1], current_group());
                if (!r.layout.empty())
                    return r;
            }
        }
    }
#endif
    return wayland_system_layout();
}

}  // namespace onboard
