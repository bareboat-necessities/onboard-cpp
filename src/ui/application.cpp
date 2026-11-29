// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.hpp"

#include "auto_show.hpp"
#include "click_sim_overlay.hpp"
#include "core/layout_loader.hpp"
#include "core/log.hpp"
#include "core/util.hpp"
#include "dbus_service.hpp"
#include "hover_click.hpp"
#include "icon_palette.hpp"
#include "keyboard_window.hpp"
#include "platform/click_sim.hpp"
#include "platform/key_synth.hpp"
#include "platform/switch_device.hpp"
#include "settings_dialog.hpp"
#include "sound.hpp"
#include "spell_checker.hpp"
#include "status_icon.hpp"
#include "text_context_atspi.hpp"

namespace onboard {

namespace {
constexpr std::string_view LOG = "Application";
constexpr const char* FALLBACK_THEME = "Classic Onboard";
constexpr const char* FALLBACK_LAYOUT = "Compact";
}  // namespace

Application::Application(Config& config, CommandLineOptions options) : config_(config), options_(std::move(options))
{
    Settings& s = config_.settings();
    if (!options_.layout.empty())
        s.layout = options_.layout;
    if (!options_.theme.empty())
        s.theme = options_.theme;
    if (options_.dock)
        s.docking_enabled = *options_.dock;
}

Application::~Application()
{
    save_timer_.stop();
    reload_timer_.stop();
    if (keymap_) {
        GdkKeymap* km = keymap_->gdk_keymap();
        if (keys_changed_id_)
            g_signal_handler_disconnect(km, keys_changed_id_);
        if (state_changed_id_)
            g_signal_handler_disconnect(km, state_changed_id_);
    }
    // release latched modifiers and pressed keys before the backend goes away
    if (keyboard_) {
        keyboard_->set_click_simulator(nullptr);
        keyboard_->reset();
        keyboard_->word_suggestions().set_text_context(nullptr);
        keyboard_->word_suggestions().set_spell_checker(nullptr);
    }
    text_context_.reset();
    spell_checker_.reset();
    switch_device_.reset();
    hover_click_.reset();
    status_icon_.reset();
    click_sim_.reset();
    settings_dialog_.reset();
    auto_show_.reset();
    dbus_.reset();
    icon_palette_.reset();
    window_.reset();
    keyboard_.reset();
    renderer_.reset();
    virtkey_.reset();
}

bool Application::init()
{
    GdkDisplay* display = gdk_display_get_default();
    keymap_ = std::make_unique<GdkKeymapAdapter>(display);
    virtkey_ = create_virtkey(display, settings().key_synth);

    if (!load_theme())
        return false;

    PangoContext* pctx = gdk_pango_context_get_for_screen(gdk_display_get_default_screen(display));
    renderer_ = std::make_unique<Renderer>(pctx);
    g_object_unref(pctx);
    renderer_->set_image_dirs(config_.image_dirs());
    renderer_->set_theme(theme());
    renderer_->set_color_scheme(color_scheme());

    keyboard_ = std::make_unique<Keyboard>(settings());
    keyboard_->set_virtkey(virtkey_.get());
    keyboard_->emoji_image_dir = config_.emoji_image_dir();
    WordSuggestions& ws = keyboard_->word_suggestions();
    ws.set_model_dirs(config_.data_dir() / "models", config_.user_dir() / "models",
                      std::filesystem::path(g_get_user_data_dir()) / "onboard" / "models");
    ws.text_extents = [this](const std::string& text) { return renderer_->text_base_extents(text); };
    update_typing_assistance();
    update_scanner();

    window_ = std::make_unique<KeyboardWindow>(*this);
    if (!load_layout())
        return false;

    GdkKeymap* km = keymap_->gdk_keymap();
    keys_changed_id_ = g_signal_connect(km, "keys-changed", G_CALLBACK(on_keys_changed), this);
    state_changed_id_ = g_signal_connect(km, "state-changed", G_CALLBACK(on_state_changed), this);
    sync_modifiers();

    init_click_simulator();
    keyboard_->hover_click_global = HoverClick::is_global_available(*this);
    keyboard_->on_hover_click_toggled = [this] { update_hover_click(); };
    update_hover_click();
    keyboard_->on_settings_changed = [this] { save_config_delayed(); };
    sound_ = std::make_unique<Sound>(config_.data_dir() / "sounds" / "onboard-key-feedback.oga");
    keyboard_->on_key_sound = [this] { sound_->play_key_feedback(); };

    icon_palette_ = std::make_unique<IconPalette>(*this);
    dbus_ = std::make_unique<DBusService>(*this);
    update_status_icon();
    if (settings().auto_show_enabled) {
        auto_show_ = std::make_unique<AutoShow>(*this);
        auto_show_->apply_settings();
    }

    const bool hidden = options_.start_hidden || settings().start_hidden || settings().auto_show_enabled;
    keyboard_->set_visible(!hidden);
    if (hidden)
        on_keyboard_visibility_changed(false);
    return true;
}

void Application::init_click_simulator()
{
    if (use_layer_shell()) {
        click_sim_ = create_click_simulator_overlay(*this);
    }
#ifdef ONBOARD_HAVE_X11
    // Under XWayland the grab would only reach X11 clients: skip it there.
    else if (!is_wayland_session()) {
        click_sim_ = create_click_simulator_x11(gdk_display_get_default(), [this] {
            // Clicks on the keyboard itself stay regular clicks, e.g. to
            // latch a modifier for the mapped click or to cancel it.
            std::vector<Rect> rects;
            if (window_)
                if (auto r = window_->visible_root_rect())
                    rects.push_back(Rect{static_cast<double>(r->x), static_cast<double>(r->y),
                                         static_cast<double>(r->width), static_cast<double>(r->height)});
            return rects;
        });
    }
#endif
    if (click_sim_)
        OB_INFO(LOG, "click simulator: ", click_sim_->name());
    else
        OB_INFO(LOG, "no click simulator for this session, click helpers hidden");
    keyboard_->set_click_simulator(click_sim_.get());
}

void Application::quit()
{
    if (save_timer_.is_running()) {
        save_timer_.stop();
        config_.save();
    }
    gtk_main_quit();
}

bool Application::load_theme()
{
    std::optional<std::filesystem::path> file = config_.find_theme(settings().theme);
    if (!file) {
        OB_WARN(LOG, "theme '", settings().theme, "' not found, falling back to '", FALLBACK_THEME, "'");
        file = config_.find_theme(FALLBACK_THEME);
    }
    std::optional<Theme> theme = file ? Theme::load(*file) : std::nullopt;
    if (!theme) {
        OB_ERROR(LOG, "no usable theme found in ", config_.data_dir().string());
        return false;
    }
    std::optional<ColorScheme> scheme;
    if (auto cs = config_.find_color_scheme(theme->color_scheme_basename))
        scheme = ColorScheme::load(*cs);
    if (!scheme)
        OB_WARN(LOG, "color scheme '", theme->color_scheme_basename, "' not found");

    // The keyboard model points into theme_ and color_scheme_; replace them
    // only together with the layout.
    theme_ = std::move(theme);
    color_scheme_ = std::move(scheme);
    return true;
}

bool Application::load_layout()
{
    std::optional<std::filesystem::path> file = config_.find_layout(settings().layout);
    if (!file) {
        OB_WARN(LOG, "layout '", settings().layout, "' not found, falling back to '", FALLBACK_LAYOUT, "'");
        file = config_.find_layout(FALLBACK_LAYOUT);
    }
    if (!file) {
        OB_ERROR(LOG, "no usable layout found in ", config_.data_dir().string());
        return false;
    }

    LayoutLoadOptions opt;
    opt.keymap = keymap_.get();
    opt.theme = theme();
    opt.color_scheme = color_scheme();
    opt.layout_dirs = config_.layout_dirs();
    opt.physical_layout = settings().physical_layout;
    opt.snippet_label = [this](int n) -> std::string {
        const auto it = settings().snippets.find(n);
        return it != settings().snippets.end() ? it->second.label : std::string();
    };
    try {
        keymap_signature_ = keymap_->signature();
        auto layout = ::onboard::load_layout(*file, opt);
        loaded_layout_file_ = file->string();
        keyboard_->set_layout(std::move(layout), color_scheme());
    }
    catch (const std::exception& ex) {
        OB_ERROR(LOG, "loading layout '", file->string(), "' failed: ", ex.what());
        return keyboard_->layout() != nullptr;
    }
    if (window_)
        window_->apply_window_settings();  // layout aspect affects the default size
    trim_memory();  // the XML documents and the previous layout are gone
    return true;
}

void Application::reload_layout()
{
    // Don't reload while typing; X11 keysym remapping triggers keys-changed.
    if (keyboard_->is_typing() || keyboard_->has_input_sequences()) {
        reload_timer_.start_once(1.0, [this] { reload_layout(); });
        return;
    }
    if (virtkey_ && virtkey_->keymap_is_temporary()) {  // our virtual keymap, wait until it's handed back
        reload_timer_.start_once(1.0, [this] { reload_layout(); });
        return;
    }
    const std::string sig = keymap_->signature();
    if (sig == keymap_signature_) {
        OB_DEBUG(LOG, "keymap unchanged, not reloading layout");
        sync_modifiers();
        return;
    }
    OB_INFO(LOG, "keyboard layout changed, reloading layout");
    if (virtkey_)
        virtkey_->reload_keymap();  // explicit characters must resolve against the new map
    load_layout();
    sync_modifiers();
}

void Application::sync_modifiers()
{
    if (keyboard_ && keymap_)
        keyboard_->set_modifiers(keymap_->modifier_state());
}

void Application::on_keys_changed(GdkKeymap*, gpointer data)
{
    auto* self = static_cast<Application*>(data);
    self->reload_timer_.start_once(0.5, [self] { self->reload_layout(); });
}

void Application::on_state_changed(GdkKeymap*, gpointer data)
{
    auto* self = static_cast<Application*>(data);
    self->sync_modifiers();
    if (self->click_sim_)
        self->click_sim_->modifiers_changed();
}

void Application::apply_settings()
{
    Settings& s = settings();

    // key synthesis backend
    const char* current = virtkey_ ? virtkey_->name() : "";
    const bool want_x = s.key_synth == KeySynthKind::XTest, want_u = s.key_synth == KeySynthKind::UInput;
    if ((want_x && std::string_view(current) != "XTest") || (want_u && std::string_view(current) != "uinput")) {
        keyboard_->reset();
        keyboard_->set_virtkey(nullptr);
        virtkey_ = create_virtkey(gdk_display_get_default(), s.key_synth);
        keyboard_->set_virtkey(virtkey_.get());
    }

    // theme and layout; load_theme() keeps the old theme on failure
    if (!load_theme())
        OB_WARN(LOG, "keeping the previous theme");
    renderer_->set_theme(theme());
    renderer_->set_color_scheme(color_scheme());
    renderer_->invalidate_shadow_quality();
    load_layout();
    sync_modifiers();

    if (window_)
        window_->apply_window_settings();
    if (icon_palette_)
        icon_palette_->set_visible(s.icon_palette_enabled && !is_keyboard_visible());

    if (s.auto_show_enabled && !auto_show_)
        auto_show_ = std::make_unique<AutoShow>(*this);
    else if (!s.auto_show_enabled)
        auto_show_.reset();
    if (auto_show_)
        auto_show_->apply_settings();

    update_typing_assistance();
    update_scanner();
    update_hover_click();
    update_status_icon();
    save_config_delayed();
}

void Application::update_status_icon()
{
    const Settings& s = settings();
    if (!s.show_status_icon) {
        status_icon_.reset();
        status_icon_provider_.clear();
        return;
    }
    if (status_icon_ && status_icon_provider_ == s.status_icon_provider)
        return;
    status_icon_.reset();
    status_icon_ = create_status_icon(*this, s.status_icon_provider);
    status_icon_provider_ = s.status_icon_provider;
}

void Application::update_hover_click()
{
    const bool on = settings().hover_click_enabled && keyboard_->hover_click_global;
    if (on && !hover_click_)
        hover_click_ = std::make_unique<HoverClick>(*this);
    else if (!on)
        hover_click_.reset();
}

void Application::update_scanner()
{
    keyboard_->apply_scanner_settings();
    update_switch_device();
}

void Application::update_switch_device()
{
    const Settings& s = settings();
    const bool want_device = s.scanner_enabled && s.scanner_device_name != "Default";
    const std::string key = want_device ? s.scanner_device_name + (s.scanner_device_detach ? ":detach" : "") : "";
    if (key == switch_device_key_ && (!want_device || (switch_device_ && switch_device_->is_connected())))
        return;
    switch_device_.reset();
    switch_device_key_ = key;
    if (!want_device) {
        switch_retry_timer_.stop();
        return;
    }
    const bool retrying = switch_retry_timer_.is_running();
    switch_device_ = SwitchDevice::open(s.scanner_device_name, s.scanner_device_detach,
                                        [this](int detail, bool pressed, bool is_button) {
                                            if (switch_capture) {
                                                if (pressed)
                                                    switch_capture(detail, is_button);
                                                return;
                                            }
                                            if (Scanner* sc = keyboard_->scanner()) {
                                                if (is_button)
                                                    sc->handle_button(detail, pressed);
                                                else
                                                    sc->handle_key(detail, pressed);
                                            }
                                        },
                                        retrying);
    if (switch_device_)
        switch_device_->on_gone = [this] { update_switch_device(); };  // unplugged: wait for it
    // Not plugged in (yet), unplugged, or another program grabbed it: look
    // again now and then.
    if (!switch_device_ && !switch_retry_timer_.is_running())
        switch_retry_timer_.start(3.0, [this] {
            update_switch_device();
            return !switch_device_ && !switch_device_key_.empty();
        });
}

void Application::update_typing_assistance()
{
    const Settings& s = settings();
    WordSuggestions& ws = keyboard_->word_suggestions();
    const bool enabled = s.word_suggestions_enabled;

    // AT-SPI text context: listening to all text changes costs, only on demand
    if (enabled && !text_context_) {
        text_context_ = create_atspi_text_context();
        if (!text_context_)
            OB_INFO(LOG, "AT-SPI unavailable: word suggestions follow what is typed with the keyboard");
    }
    else if (!enabled && text_context_) {
        ws.set_text_context(nullptr);
        text_context_.reset();
    }
    ws.set_text_context(text_context_.get());

    const bool spelling = enabled && (s.spelling_suggestions_enabled || s.auto_correction || s.auto_capitalization);
    if (spelling && (!spell_checker_ || spell_checker_->backend() != s.spell_check_backend)) {
        ws.set_spell_checker(nullptr);
        spell_checker_ = std::make_unique<PipeSpellChecker>(s.spell_check_backend);
    }
    else if (!spelling && spell_checker_) {
        ws.set_spell_checker(nullptr);
        spell_checker_.reset();
    }
    ws.set_spell_checker(spell_checker_.get());
    ws.apply_settings();
}

void Application::save_config_delayed()
{
    save_timer_.start_once(2.0, [this] { config_.save(); });
}

// --- visibility --------------------------------------------------------------------

void Application::show_keyboard()
{
    if (auto_show_) {
        // Shown while auto-show pauses after typing on a real keyboard: that
        // ends the pause, and auto-show handles the keyboard again (as
        // Onboard). Otherwise it stays until hidden by hand.
        const bool paused = auto_show_->is_paused();
        auto_show_->resume();
        auto_show_->lock_visible(!paused);
    }
    keyboard_->set_visible(true);
}

void Application::hide_keyboard()
{
    if (auto_show_)
        auto_show_->lock_visible(false);
    keyboard_->set_visible(false);
}

void Application::toggle_keyboard()
{
    if (is_keyboard_visible())
        hide_keyboard();
    else
        show_keyboard();
}

void Application::show_keyboard_auto()
{
    if (dbus_ && dbus_->auto_show_paused())
        return;
    keyboard_->request_visibility(true);
}

void Application::hide_keyboard_auto()
{
    if (dbus_ && dbus_->auto_show_paused())
        return;
    keyboard_->request_visibility(false);
}

bool Application::is_keyboard_visible() const { return keyboard_ && keyboard_->is_visible().value_or(false); }

void Application::on_keyboard_visibility_changed(bool visible)
{
    if (!visible && auto_show_)
        auto_show_->lock_visible(false);
    if (icon_palette_)
        icon_palette_->set_visible(!visible && settings().icon_palette_enabled);
    if (dbus_)
        dbus_->emit_visible_changed(visible);
    if (status_icon_)
        status_icon_->update();
}

void Application::show_settings()
{
    if (!settings_dialog_)
        settings_dialog_ = std::make_unique<SettingsDialog>(*this);
    settings_dialog_->present();
}

}  // namespace onboard
