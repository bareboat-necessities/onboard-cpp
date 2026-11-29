// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "text_context_atspi.hpp"

#include "core/log.hpp"

#ifdef ONBOARD_HAVE_ATSPI
#include <atspi/atspi.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <memory>

namespace onboard {

#ifdef ONBOARD_HAVE_ATSPI

namespace {

constexpr std::string_view LOG = "AtspiTextContext";
constexpr int CONTEXT_CHARS = 256;
constexpr int AFTER_CHARS = 100;
constexpr const char* EVENTS[] = {"object:state-changed:focused", "object:text-changed:insert",
                                  "object:text-changed:delete", "object:text-caret-moved"};

void clear_error(GError*& e)
{
    if (e)
        g_error_free(e);
    e = nullptr;
}

class AtspiTextContext final : public TextContext {
public:
    AtspiTextContext() = default;
    ~AtspiTextContext() override
    {
        if (listener_) {
            for (const char* ev : EVENTS)
                atspi_event_listener_deregister(listener_, ev, nullptr);
            g_object_unref(listener_);
        }
        set_focused(nullptr);
    }

    bool init()
    {
        const int r = atspi_init();
        if (r > 1)  // 0: ok, 1: already initialized
            return false;
        // a hanging application mustn't freeze the keyboard for long
        atspi_set_timeout(300, 2000);
        listener_ = atspi_event_listener_new(&AtspiTextContext::on_event, this, nullptr);
        GError* error = nullptr;
        for (const char* ev : EVENTS) {
            if (!atspi_event_listener_register(listener_, ev, &error)) {
                OB_WARN(LOG, "can't listen to ", ev, ": ", error ? error->message : "?");
                clear_error(error);
                return false;
            }
        }
        // start with whatever has the focus already
        return true;
    }

    std::optional<State> read() override
    {
        if (!text_ || password_)
            return std::nullopt;
        GError* error = nullptr;
        const int count = atspi_text_get_character_count(text_, &error);
        if (error) {
            clear_error(error);
            return std::nullopt;
        }
        int caret = atspi_text_get_caret_offset(text_, &error);
        clear_error(error);
        if (caret < 0 || caret > count)
            caret = count;  // firefox' url bar may report -1
        int sel_begin = caret, sel_end = caret;
        if (atspi_text_get_n_selections(text_, nullptr) > 0) {
            if (AtspiRange* r = atspi_text_get_selection(text_, 0, &error)) {
                if (r->start_offset >= 0 && r->end_offset >= r->start_offset) {
                    sel_begin = r->start_offset;
                    sel_end = r->end_offset;
                }
                g_free(r);
            }
            clear_error(error);
        }
        const int begin = std::max(sel_begin - CONTEXT_CHARS, 0);
        const int end = std::min(sel_end + AFTER_CHARS, count);
        gchar* text = atspi_text_get_text(text_, begin, end, &error);
        if (error || !text) {
            clear_error(error);
            g_free(text);
            return std::nullopt;
        }
        State st;
        const glong n = g_utf8_strlen(text, -1);
        auto at = [&](int offset) {
            return g_utf8_offset_to_pointer(text, std::clamp<glong>(offset, 0, n));
        };
        const char* p_sel = at(sel_begin - begin);
        const char* p_sel_end = at(sel_end - begin);
        st.before.assign(static_cast<const char*>(text), p_sel);
        st.selection.assign(p_sel, p_sel_end);
        st.after.assign(p_sel_end);
        st.begin_of_text = begin == 0;
        g_free(text);
        return st;
    }

    std::string read_document(std::size_t max_bytes) override
    {
        if (!text_ || password_)
            return {};
        GError* error = nullptr;
        const int count = atspi_text_get_character_count(text_, &error);
        clear_error(error);
        int caret = atspi_text_get_caret_offset(text_, &error);
        clear_error(error);
        if (caret < 0 || caret > count)
            caret = count;
        const int half = static_cast<int>(max_bytes / 2);
        const int begin = std::max(0, caret - half);
        const int end = std::min(count, caret + half);
        gchar* text = atspi_text_get_text(text_, begin, end, &error);
        clear_error(error);
        std::string out = text ? text : "";
        g_free(text);
        return out;
    }

    bool is_password() const override { return password_; }

private:
    static void on_event(AtspiEvent* event, void* data)
    {
        // The callback owns the event (transfer full).
        const std::unique_ptr<AtspiEvent, void (*)(AtspiEvent*)> guard(
            event, [](AtspiEvent* e) { g_boxed_free(ATSPI_TYPE_EVENT, e); });
        auto* self = static_cast<AtspiTextContext*>(data);
        if (!event || !event->source)
            return;
        const std::string_view type = event->type ? event->type : "";
        if (type.starts_with("object:state-changed:focused")) {
            GError* error = nullptr;
            const guint pid = atspi_accessible_get_process_id(event->source, &error);
            clear_error(error);
            if (pid == static_cast<guint>(getpid()))
                return;  // our own windows
            if (event->detail1)
                self->focus_gained(event->source);
            else if (self->focused_ == event->source)
                self->focus_lost();
            return;
        }
        if (event->source != self->focused_)
            return;
        if (self->on_text_changed)
            self->on_text_changed();
    }

    void focus_gained(AtspiAccessible* acc)
    {
        GError* error = nullptr;
        AtspiText* text = atspi_accessible_get_text_iface(acc);
        if (!text) {
            focus_lost();
            return;
        }
        g_object_unref(text);
        AtspiStateSet* states = atspi_accessible_get_state_set(acc);
        const AtspiRole role = atspi_accessible_get_role(acc, &error);
        clear_error(error);
        const bool editable = states && atspi_state_set_contains(states, ATSPI_STATE_EDITABLE) &&
                              !atspi_state_set_contains(states, ATSPI_STATE_READ_ONLY);
        if (states)
            g_object_unref(states);
        if (!editable && role != ATSPI_ROLE_TERMINAL) {
            focus_lost();
            return;
        }
        set_focused(acc);
        password_ = role == ATSPI_ROLE_PASSWORD_TEXT;
        OB_DEBUG(LOG, "text entry focused", password_ ? " (password)" : "");
        if (on_focus_changed)
            on_focus_changed();
    }

    void focus_lost()
    {
        if (!focused_)
            return;
        set_focused(nullptr);
        password_ = false;
        if (on_focus_changed)
            on_focus_changed();
    }

    void set_focused(AtspiAccessible* acc)
    {
        if (text_) {
            g_object_unref(text_);
            text_ = nullptr;
        }
        if (focused_)
            g_object_unref(focused_);
        focused_ = acc ? static_cast<AtspiAccessible*>(g_object_ref(acc)) : nullptr;
        if (focused_)
            text_ = atspi_accessible_get_text_iface(focused_);
    }

    AtspiEventListener* listener_ = nullptr;
    AtspiAccessible* focused_ = nullptr;
    AtspiText* text_ = nullptr;
    bool password_ = false;
};

}  // namespace

std::unique_ptr<TextContext> create_atspi_text_context()
{
    // A failed atspi_init() leaves libatspi marked as initialized without a
    // bus: trying again would abort in the listener registration.
    static bool failed = false;
    if (failed)
        return nullptr;
    auto ctx = std::make_unique<AtspiTextContext>();
    if (!ctx->init()) {
        failed = true;
        return nullptr;
    }
    return ctx;
}

#else

std::unique_ptr<TextContext> create_atspi_text_context() { return nullptr; }

#endif

}  // namespace onboard
