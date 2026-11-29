// Copyright © 2011-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Show the keyboard when an editable text field gets the focus and hide it
// when the focus leaves, using AT-SPI. Simplified port of Onboard/AutoShow.py
// and Onboard/AtspiStateTracker.py.

#pragma once

#include "core/auto_show_pause.hpp"
#include "core/timer.hpp"

#include <memory>
#include <string>

namespace onboard {

class Application;
class InputDeviceWatcher;
class PhysicalKeyMonitor;

class AutoShow {
public:
    explicit AutoShow(Application& app);
    ~AutoShow();
    AutoShow(const AutoShow&) = delete;
    AutoShow& operator=(const AutoShow&) = delete;

    /// False if AT-SPI isn't available in this build or session.
    bool is_available() const { return available_; }
    void on_focus_changed(bool editable_focused);
    /// An accessible lost the focus (AtspiAccessible*).
    void on_focus_lost(void* accessible);
    void set_focused_editable(void* accessible);

    /// Suppress auto-hiding after the user showed the keyboard manually.
    void lock_visible(bool visible) { locked_visible_ = visible; }

    /// Hide-on-key-press and keyboard detection settings changed (and the
    /// scanner's switch, which doesn't count as keyboard).
    void apply_settings();
    /// A key on a physical keyboard: hide, and pause auto-show for a while.
    void on_physical_key(const std::string& device);
    /// Auto-show is paused after typing on a physical keyboard.
    bool is_paused() const { return pause_.is_paused(); }
    void resume() { pause_.resume(); }
    /// A keyboard is plugged in and keyboard detection is on: no auto-show.
    bool keyboard_detected() const { return keyboard_detected_; }

private:
    Application& app_;
    bool available_ = false;
    bool locked_visible_ = false;
    Timer timer_;
    AutoShowPause pause_;
    std::unique_ptr<PhysicalKeyMonitor> key_monitor_;
    // keyboard device detection (Onboard's "External Keyboards")
    void update_keyboard_detection();
    std::unique_ptr<InputDeviceWatcher> device_watcher_;
    bool keyboard_detected_ = false;
    void* listener_ = nullptr;
    void* focused_editable_ = nullptr;  // AtspiAccessible*, referenced
};

}  // namespace onboard
