// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// RAII wrapper around GLib main loop timeouts and idle callbacks.

#pragma once

#include <glib.h>

#include <functional>
#include <memory>

namespace onboard {

class Timer {
public:
    /// Callback returns true to keep running, false to stop.
    using Callback = std::function<bool()>;

    Timer() = default;
    ~Timer() { stop(); }
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;

    void start(double seconds, Callback cb)
    {
        stop();
        state_ = std::make_shared<State>();
        state_->cb = std::move(cb);
        state_->owner = this;
        auto* holder = new std::shared_ptr<State>(state_);
        const guint ms = seconds <= 0 ? 0u : static_cast<guint>(seconds * 1000.0 + 0.5);
        state_->id = g_timeout_add_full(G_PRIORITY_DEFAULT, ms, &Timer::trampoline, holder, &Timer::destroy);
    }

    /// Single shot convenience.
    void start_once(double seconds, std::function<void()> cb)
    {
        start(seconds, [cb = std::move(cb)] {
            cb();
            return false;
        });
    }

    void stop()
    {
        if (state_) {
            state_->owner = nullptr;
            if (state_->id)
                g_source_remove(state_->id);
            state_.reset();
        }
    }

    bool is_running() const { return state_ && state_->id != 0; }

private:
    struct State {
        Callback cb;
        guint id = 0;
        Timer* owner = nullptr;
    };

    static gboolean trampoline(gpointer data)
    {
        auto state = *static_cast<std::shared_ptr<State>*>(data);  // keep alive during the call
        if (!state->owner)
            return G_SOURCE_REMOVE;
        const bool keep = state->cb();
        if (!keep) {
            state->id = 0;
            if (state->owner && state->owner->state_ == state)
                state->owner->state_.reset();
        }
        return keep ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
    }

    static void destroy(gpointer data) { delete static_cast<std::shared_ptr<State>*>(data); }

    std::shared_ptr<State> state_;
};

}  // namespace onboard
