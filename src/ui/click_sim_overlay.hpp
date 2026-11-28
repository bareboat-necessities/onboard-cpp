// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/keyboard.hpp"

#include <memory>

namespace onboard {

class Application;

/// Click simulator for Wayland compositors with layer-shell: while a click
/// type is armed, a transparent overlay on every monitor catches the next
/// click or tap (everywhere except on the keyboard), then disappears and
/// the requested click is injected at that spot through a virtual uinput
/// pointer. Drag clicks take two taps: where to press and where to release.
/// nullptr if layer-shell or uinput isn't available.
std::unique_ptr<ClickSimulator> create_click_simulator_overlay(Application& app);

}  // namespace onboard
