// Copyright © 2011-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "auto_show.hpp"

#include "application.hpp"
#include "core/log.hpp"
#include "platform/physical_keys.hpp"

#include <algorithm>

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
    key_monitor_.reset();
    device_watcher_.reset();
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

void AutoShow::apply_settings()
{
    const Settings& s = app_.settings();
    if (s.auto_show_keyboard_device_detection) {
        if (!device_watcher_)
            device_watcher_ = std::make_unique<InputDeviceWatcher>([this] { update_keyboard_detection(); });
        update_keyboard_detection();  // the exceptions may have changed
    }
    else if (device_watcher_) {
        device_watcher_.reset();
        keyboard_detected_ = false;
    }

    if (!s.auto_show_hide_on_key_press) {
        key_monitor_.reset();
        pause_.resume();
        return;
    }
    if (!key_monitor_) {
        key_monitor_ = PhysicalKeyMonitor::create([this](const std::string& device) { on_physical_key(device); });
        if (key_monitor_)
            OB_INFO(LOG, "hiding on key presses of physical keyboards (", key_monitor_->backend(), ")");
    }
    // a keyboard working as scanning switch isn't typing
    if (key_monitor_)
        key_monitor_->set_ignored_devices(s.scanner_enabled && s.scanner_device_name != "Default"
                                              ? std::vector<std::string>{s.scanner_device_name}
                                              : std::vector<std::string>{});
}

void AutoShow::on_physical_key(const std::string& device)
{
    const double pause = app_.settings().auto_show_hide_on_key_press_pause;
    if (!pause_.on_physical_key(pause))
        return;  // paused already: the pause got longer
    OB_INFO(LOG, "key pressed on '", device, "': ",
            pause < 0 ? std::string("auto-show paused until the keyboard is shown")
            : pause > 0 ? "auto-show paused for " + std::to_string(static_cast<long>(pause)) + " s"
                        : std::string("hiding"));
    timer_.stop();  // no pending show
    if (!locked_visible_)  // shown by hand: stays (as Onboard)
        app_.hide_keyboard_auto();
}

void AutoShow::update_keyboard_detection()
{
    const Settings& s = app_.settings();
    const auto& exceptions = s.auto_show_keyboard_device_detection_exceptions;
    const bool scanning_switch = s.scanner_enabled && s.scanner_device_name != "Default";
    std::string found;
    for (const InputDeviceInfo& k : connected_keyboards()) {
        if (std::find(exceptions.begin(), exceptions.end(), k.hardware_id) != exceptions.end())
            continue;  // ignored in the preferences
        if (scanning_switch && device_id_matches(s.scanner_device_name, k.name))
            continue;  // a keyboard working as scanning switch
        found = k.name;
        break;
    }
    const bool detected = !found.empty();
    if (detected == keyboard_detected_)
        return;
    keyboard_detected_ = detected;
    if (detected) {
        // As Onboard: away even if it was shown by hand.
        OB_INFO(LOG, "keyboard '", found, "' plugged in: no auto-show while it's there");
        timer_.stop();
        locked_visible_ = false;
        app_.hide_keyboard_auto();
    }
    else {
        OB_INFO(LOG, "no keyboard plugged in: auto-show again");
        if (focused_editable_ && !pause_.is_paused())
            timer_.start_once(SHOW_DELAY, [this] { app_.show_keyboard_auto(); });
    }
}

void AutoShow::on_focus_changed(bool editable_focused)
{
    if (!editable_focused)
        set_focused_editable(nullptr);
    if (editable_focused && pause_.is_paused()) {
        OB_DEBUG(LOG, "text entry focused; auto-show paused after typing on a physical keyboard");
        return;
    }
    if (editable_focused && keyboard_detected_) {
        OB_DEBUG(LOG, "text entry focused; no auto-show while a keyboard is plugged in");
        return;
    }
    if (editable_focused) {
        timer_.start_once(SHOW_DELAY, [this] { app_.show_keyboard_auto(); });
    }
    else if (!locked_visible_) {
        timer_.start_once(HIDE_DELAY, [this] { app_.hide_keyboard_auto(); });
    }
}

}  // namespace onboard
