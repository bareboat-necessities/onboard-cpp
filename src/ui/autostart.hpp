// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Per-user "start at login" through an XDG autostart entry.

#pragma once

#include <filesystem>

namespace onboard {

/// $XDG_CONFIG_HOME/autostart/onboard-cpp.desktop
std::filesystem::path user_autostart_file();

/// True if the user's autostart entry exists and isn't disabled.
bool is_autostart_enabled();

/// Create (from @p template_file, or built-in contents if that is missing)
/// or remove the user's autostart entry. Returns false on I/O errors.
bool set_autostart_enabled(bool enable, const std::filesystem::path& template_file);

}  // namespace onboard
