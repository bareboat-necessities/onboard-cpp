// Copyright © 2011-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "auto_show.hpp"

#include "application.hpp"
#include "core/log.hpp"

#ifdef ONBOARD_HAVE_ATSPI
#include <atspi/atspi.h>
#include <unistd.h>
#endif

namespace onboard {

namespace {

constexpr std::string_view LOG = "AutoShow";
constexpr double SHOW_DELAY = 0.1;  // seconds
constexpr double HIDE_DELAY = 0.5;

#ifdef ONBOARD_HAVE_ATSPI
bool is_editable(AtspiAccessible* acc)
{
    AtspiStateSet* states = atspi_accessible_get_state_set(acc);
    if (!states)
        return false;
    const bool editable = atspi_state_set_contains(states, ATSPI_STATE_EDITABLE) &&
                          !atspi_state_set_contains(states, ATSPI_STATE_READ_ONLY);
    g_object_unref(states);
    return editable;
}

void on_atspi_event(AtspiEvent* event, void* data)
{
    auto* self = static_cast<AutoShow*>(data);
    if (!event->source)
        return;
    // ignore our own windows
    GError* error = nullptr;
    const guint pid = atspi_accessible_get_process_id(event->source, &error);
    if (error)
        g_error_free(error);
    else if (pid == static_cast<guint>(getpid()))
        return;

    if (event->detail1) {  // focus gained
        const bool editable = is_editable(event->source);
        self->on_focus_changed(editable);
        if (editable)
            self->set_focused_editable(event->source);
    }
    else  // focus lost; focus may move somewhere inaccessible (desktop)
        self->on_focus_lost(event->source);
}
#endif

}  // namespace

AutoShow::AutoShow(Application& app) : app_(app)
{
#ifdef ONBOARD_HAVE_ATSPI
    if (atspi_init() > 1) {  // 0: ok, 1: already initialized
        OB_WARN(LOG, "AT-SPI initialization failed, auto-show disabled");
        return;
    }
    AtspiEventListener* listener = atspi_event_listener_new(&on_atspi_event, this, nullptr);
    GError* error = nullptr;
    if (!atspi_event_listener_register(listener, "object:state-changed:focused", &error)) {
        OB_WARN(LOG, "AT-SPI listener registration failed: ", error ? error->message : "?");
        if (error)
            g_error_free(error);
        g_object_unref(listener);
        return;
    }
    listener_ = listener;
    available_ = true;
    OB_INFO(LOG, "auto-show enabled");
#else
    OB_WARN(LOG, "built without AT-SPI support, auto-show unavailable");
#endif
}

void AutoShow::set_focused_editable(void* accessible)
{
#ifdef ONBOARD_HAVE_ATSPI
    if (focused_editable_)
        g_object_unref(focused_editable_);
    focused_editable_ = accessible ? g_object_ref(accessible) : nullptr;
#else
    (void)accessible;
#endif
}

AutoShow::~AutoShow()
{
    set_focused_editable(nullptr);
#ifdef ONBOARD_HAVE_ATSPI
    if (listener_) {
        auto* listener = static_cast<AtspiEventListener*>(listener_);
        atspi_event_listener_deregister(listener, "object:state-changed:focused", nullptr);
        g_object_unref(listener);
    }
#endif
}

void AutoShow::on_focus_lost(void* accessible)
{
    // Only the focused editable losing focus matters; other widgets losing
    // focus are followed by a focus gain elsewhere.
    if (accessible && accessible == focused_editable_)
        on_focus_changed(false);
}

void AutoShow::on_focus_changed(bool editable_focused)
{
    if (!editable_focused)
        set_focused_editable(nullptr);
    if (editable_focused) {
        timer_.start_once(SHOW_DELAY, [this] { app_.show_keyboard_auto(); });
    }
    else if (!locked_visible_) {
        timer_.start_once(HIDE_DELAY, [this] { app_.hide_keyboard_auto(); });
    }
}

}  // namespace onboard
