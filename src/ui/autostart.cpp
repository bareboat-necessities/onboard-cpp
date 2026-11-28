// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "autostart.hpp"

#include "core/log.hpp"

#include <glib.h>

#include <fstream>
#include <sstream>
#include <system_error>

namespace onboard {

namespace {

constexpr std::string_view LOG = "Autostart";

constexpr const char* BUILTIN_ENTRY = "[Desktop Entry]\n"
                                      "Type=Application\n"
                                      "Name=Onboard (C++)\n"
                                      "Comment=Start the on-screen keyboard at login\n"
                                      "Exec=onboard-cpp --startup-delay=2\n"
                                      "TryExec=onboard-cpp\n"
                                      "Icon=onboard-cpp\n"
                                      "Terminal=false\n"
                                      "NoDisplay=true\n";

}  // namespace

std::filesystem::path user_autostart_file()
{
    return std::filesystem::path(g_get_user_config_dir()) / "autostart" / "onboard-cpp.desktop";
}

bool is_autostart_enabled()
{
    GKeyFile* kf = g_key_file_new();
    const std::string path = user_autostart_file().string();
    bool enabled = false;
    if (g_key_file_load_from_file(kf, path.c_str(), G_KEY_FILE_NONE, nullptr)) {
        const auto flag = [kf](const char* key) {
            return g_key_file_get_boolean(kf, G_KEY_FILE_DESKTOP_GROUP, key, nullptr) != FALSE;
        };
        const bool gnome_disabled = g_key_file_has_key(kf, G_KEY_FILE_DESKTOP_GROUP, "X-GNOME-Autostart-enabled",
                                                       nullptr) &&
                                    !flag("X-GNOME-Autostart-enabled");
        enabled = !flag(G_KEY_FILE_DESKTOP_KEY_HIDDEN) && !gnome_disabled;
    }
    g_key_file_free(kf);
    return enabled;
}

bool set_autostart_enabled(bool enable, const std::filesystem::path& template_file)
{
    const std::filesystem::path file = user_autostart_file();
    std::error_code ec;
    if (!enable) {
        std::filesystem::remove(file, ec);
        if (ec)
            OB_WARN(LOG, "removing ", file.string(), " failed: ", ec.message());
        return !ec;
    }

    std::string contents = BUILTIN_ENTRY;
    if (std::ifstream in(template_file); in) {
        std::ostringstream ss;
        ss << in.rdbuf();
        if (!ss.str().empty())
            contents = ss.str();
    }
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::trunc);
    out << contents;
    out.close();
    if (!out) {
        OB_WARN(LOG, "writing ", file.string(), " failed");
        return false;
    }
    OB_INFO(LOG, "created ", file.string());
    return true;
}

}  // namespace onboard
