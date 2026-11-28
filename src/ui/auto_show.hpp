// Copyright © 2011-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Show the keyboard when an editable text field gets the focus and hide it
// when the focus leaves, using AT-SPI. Simplified port of Onboard/AutoShow.py
// and Onboard/AtspiStateTracker.py.

#pragma once

#include "core/timer.hpp"

namespace onboard {

class Application;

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

private:
    Application& app_;
    bool available_ = false;
    bool locked_visible_ = false;
    Timer timer_;
    void* listener_ = nullptr;
    void* focused_editable_ = nullptr;  // AtspiAccessible*, referenced
};

}  // namespace onboard
