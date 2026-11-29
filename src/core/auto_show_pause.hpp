// Copyright © 2014, 2016-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Auto-show pausing after a key press on a physical keyboard, Onboard's
// "hide-on-key-press" lock (AutoHide.py, Keyboard.auto_show_lock_and_hide):
// typing on a real keyboard hides the on-screen keyboard and keeps it from
// popping up again for a while.

#pragma once

#include "timer.hpp"

namespace onboard {

class AutoShowPause {
public:
    /// A key went down on a physical keyboard. 'seconds': how long auto-show
    /// stays paused afterwards; 0 doesn't pause, negative pauses until
    /// resume(). Returns true for the first key of a pause, when the keyboard
    /// should hide; later keys only extend the pause.
    bool on_physical_key(double seconds)
    {
        const bool first = !paused_;
        if (seconds == 0.0) {
            resume();
            return true;
        }
        paused_ = true;
        if (seconds > 0.0)
            timer_.start_once(seconds, [this] { paused_ = false; });
        else
            timer_.stop();  // until resumed
        return first;
    }

    bool is_paused() const { return paused_; }

    /// Showing the keyboard by hand ends the pause (as Onboard).
    void resume()
    {
        timer_.stop();
        paused_ = false;
    }

private:
    Timer timer_;
    bool paused_ = false;
};

}  // namespace onboard
