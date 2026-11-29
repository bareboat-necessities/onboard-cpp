// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "keyboard.hpp"

#include "character_palette.hpp"

#include "canonical_equivalents.hpp"
#include "log.hpp"
#include "util.hpp"

#include <glib.h>

#include <algorithm>

namespace onboard {

namespace {

constexpr std::string_view LOG = "Keyboard";

double now_seconds() { return static_cast<double>(g_get_monotonic_time()) / 1e6; }

template <typename T>
bool contains(const std::vector<T>& v, const T& x)
{
    return std::find(v.begin(), v.end(), x) != v.end();
}

template <typename T>
void remove(std::vector<T>& v, const T& x)
{
    v.erase(std::remove(v.begin(), v.end(), x), v.end());
}

// Port of utils.keysyms, used by keypress_name keys.
uint32_t keysym_from_name(std::string_view name)
{
    static const std::map<std::string_view, uint32_t> keysyms{
        {"space", 0x0020},   {"kp_space", 65408}, {"insert", 0xff63}, {"home", 0xff50},
        {"page_up", 0xff55}, {"page_down", 0xff56}, {"end", 0xff57},  {"delete", 0xffff},
        {"return", 65293},   {"backspace", 65288}, {"left", 0xff51},  {"up", 0xff52},
        {"right", 0xff53},   {"down", 0xff54},
    };
    const auto it = keysyms.find(name);
    return it != keysyms.end() ? it->second : 0;
}

constexpr uint32_t KEYSYM_BACKSPACE = 0xff08;
constexpr uint32_t KEYSYM_RETURN = 0xff0d;

}  // namespace

// ===========================================================================
// Button controllers
// ===========================================================================

void ButtonController::set_visible(bool visible)
{
    if (key_.visible != visible) {
        if (LayoutRoot* layout = keyboard_.layout())
            layout->set_item_visible(key_, visible);
        keyboard_.invalidate_layout();
        keyboard_.redraw({&key_});
    }
}

void ButtonController::set_sensitive(bool sensitive)
{
    if (key_.sensitive != sensitive) {
        key_.sensitive = sensitive;
        keyboard_.redraw({&key_});
    }
}

void ButtonController::set_active(std::optional<bool> active)
{
    if (active && key_.active != *active) {
        key_.active = *active;
        keyboard_.redraw({&key_});
    }
}

void ButtonController::set_locked(std::optional<bool> locked)
{
    if (locked && key_.locked != *locked) {
        key_.active = *locked;
        key_.locked = *locked;
        keyboard_.redraw({&key_});
    }
}

/// Layer switch button, switches to its target layer when released.
class BCLayer final : public ButtonController {
public:
    BCLayer(Keyboard& kb, Key& key)
        : ButtonController(kb, key), layer_id_(key.target_layer_id), parent_layer_id_(key.target_layer_parent_id())
    {
    }

    void release(KeyboardView*, const KeyEvent& ev) override
    {
        Keyboard& kb = keyboard_;
        const bool active_before = kb.active_layer_id(parent_layer_id_) == layer_id_;
        const bool locked_before = active_before && kb.layer_locked();

        auto [active, locked] = kb.step_sticky_key_state(key_, active_before, locked_before, ev);

        // push buttons switch layers even though they don't activate the key
        if (!kb.can_activate_key(key_))
            active = true;

        kb.set_active_layer_id(active ? layer_id_ : LayerId{}, parent_layer_id_);

        // sublayers don't lock at all for now
        if (!parent_layer_id_)
            kb.set_layer_locked(kb.is_first_layer_id(layer_id_) ? false : locked);

        if (active_before != active) {
            kb.invalidate_visible_layers();
            kb.invalidate_canvas();
        }
    }

    void update() override
    {
        // don't show active state for layer 0, it'd be visible all the time
        bool active = key_.show_active && layer_id_ == keyboard_.active_layer_id(parent_layer_id_);
        if (active)
            active = keyboard_.can_activate_key(key_);
        set_active(active);
        set_locked(active && !parent_layer_id_ && keyboard_.layer_locked());
    }

private:
    LayerId layer_id_;
    LayerId parent_layer_id_;
};

class BCHide final : public ButtonController {
public:
    using ButtonController::ButtonController;
    // No request_visibility() here, so hide can unlock stuck keys.
    void release(KeyboardView*, const KeyEvent&) override { keyboard_.set_visible(false); }
};

class BCMove final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void press(KeyboardView* view, const KeyEvent&) override
    {
        if (view)
            view->start_move_window();
    }
    void long_press(KeyboardView* view, int) override
    {
        if (view)
            view->show_touch_handles(true);
    }
    void release(KeyboardView* view, const KeyEvent&) override
    {
        if (view)
            view->stop_move_window();
    }
    void update() override { set_visible(!keyboard_.settings().window_decoration); }
    bool is_activated_on_press() const override { return true; }  // dragging already started
};

class BCPreferences final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView* view, const KeyEvent&) override
    {
        if (view)
            view->show_settings();
        else if (KeyboardView* v = keyboard_.main_view())
            v->show_settings();
    }
};

class BCQuit final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView* view, const KeyEvent&) override
    {
        if (KeyboardView* v = view ? view : keyboard_.main_view())
            v->quit();
    }
};

/// Toggles the column of click helpers. Hidden when no click simulator is
/// available for the session.
class BCShowClick final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent&) override
    {
        Settings& s = keyboard_.settings();
        s.show_click_buttons = !s.show_click_buttons;
        // Hiding the column cancels a pending click mapping.
        if (!s.show_click_buttons)
            if (ClickSimulator* cs = keyboard_.click_simulator())
                cs->map_primary_click(ClickSimulator::PRIMARY_BUTTON, ClickType::Single);
        keyboard_.invalidate_context_ui();
        if (keyboard_.on_settings_changed)
            keyboard_.on_settings_changed();
    }
    bool can_dwell() const override { return !keyboard_.settings().hover_click_enabled; }
    void update() override
    {
        const bool allowed = keyboard_.click_simulator() != nullptr;
        set_visible(allowed);
        const bool show = allowed && keyboard_.settings().show_click_buttons;
        if (LayoutRoot* layout = keyboard_.layout()) {
            layout->item().for_each([&](LayoutItem& item) {
                if (item.group == "click")
                    layout->set_item_visible(item, show);
                else if (item.group == "noclick")
                    layout->set_item_visible(item, !show);
            });
        }
    }
};

/// Click type buttons: the next click elsewhere becomes a secondary,
/// middle, double or drag click.
class BCClick final : public ButtonController {
public:
    BCClick(Keyboard& kb, Key& key, int button, ClickType type)
        : ButtonController(kb, key), button_(button), type_(type)
    {
    }
    void release(KeyboardView*, const KeyEvent&) override
    {
        ClickSimulator* cs = keyboard_.click_simulator();
        if (!cs)
            return;
        if (is_active())  // stop mapping, back to single primary clicks
            cs->map_primary_click(ClickSimulator::PRIMARY_BUTTON, ClickType::Single);
        else
            cs->map_primary_click(button_, type_);
        keyboard_.invalidate_context_ui();
    }
    void update() override
    {
        ClickSimulator* cs = keyboard_.click_simulator();
        set_active(is_active());
        set_sensitive(cs && cs->supports(button_, type_));
    }

private:
    bool is_active() const
    {
        const ClickSimulator* cs = keyboard_.click_simulator();
        return cs && cs->button() == button_ && cs->click_type() == type_;
    }
    int button_;
    ClickType type_;
};

/// Category keys of the emoji and symbol palettes.
class BCPaletteHeader final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent&) override
    {
        if (CharacterPalette* p = keyboard_.palette_for_header_key(&key_))
            p->scroll_to_category(static_cast<int>(std::get<long long>(key_.code)));
    }
};

class BCPreviousPredictions final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent&) override
    {
        keyboard_.word_suggestions().goto_previous_predictions();
        keyboard_.invalidate_context_ui();
    }
    void update() override { set_sensitive(keyboard_.word_suggestions().can_goto_previous_predictions()); }
};

class BCNextPredictions final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent&) override
    {
        keyboard_.word_suggestions().goto_next_predictions();
        keyboard_.invalidate_context_ui();
    }
    void update() override { set_sensitive(keyboard_.word_suggestions().can_goto_next_predictions()); }
};

class BCExpandCorrections final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent&) override
    {
        WordSuggestions& ws = keyboard_.word_suggestions();
        ws.expand_corrections(!ws.corrections_expanded());
        keyboard_.invalidate_context_ui();
    }
};

class BCPauseLearning final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent& ev) override
    {
        const auto [active, locked] = keyboard_.step_sticky_key_state(key_, key_.active, key_.locked, ev);
        keyboard_.word_suggestions().set_pause_learning(active ? (locked ? 2 : 1) : 0);
        update();
    }
    void update() override
    {
        const int v = keyboard_.word_suggestions().pause_learning();
        set_active(v >= 1);
        set_locked(v == 2);
    }
};

class BCLanguage final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView* view, const KeyEvent&) override
    {
        KeyboardView* v = view ? view : keyboard_.main_view();
        if (!v || now_seconds() - menu_closed_ < 0.5)
            return;  // the click that closed the menu
        set_active(true);
        WordSuggestions& ws = keyboard_.word_suggestions();
        // The menu may outlive this controller (layout reloaded meanwhile).
        Keyboard* kb = &keyboard_;
        std::weak_ptr<int> alive = alive_;
        v->show_language_menu(
            key_, ws.languages(), keyboard_.settings().recent_languages, keyboard_.settings().active_language,
            [kb](const std::string& lang) { kb->word_suggestions().set_language(lang); },
            [this, alive] {
                if (alive.expired())
                    return;
                set_active(false);
                menu_closed_ = now_seconds();
            });
    }
    void update() override
    {
        const std::string lang = keyboard_.word_suggestions().language();
        std::string label = language_code(lang);
        if (!label.empty())
            label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
        if (key_.label != label) {
            key_.set_labels({{0u, label}});
            key_.configure_label(0);
            key_.invalidate_label_extents();
            key_.invalidate_key();
            key_.tooltip = language_display_name(lang);
            keyboard_.invalidate_canvas();
        }
    }

private:
    double menu_closed_ = 0.0;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);  // expires with the controller
};

/// Hover click: clicks by resting the pointer (Onboard used mousetweaks).
class BCHoverClick final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void release(KeyboardView*, const KeyEvent&) override
    {
        Settings& s = keyboard_.settings();
        s.hover_click_enabled = !s.hover_click_enabled;
        if (keyboard_.on_hover_click_toggled)
            keyboard_.on_hover_click_toggled();
        if (keyboard_.on_settings_changed)
            keyboard_.on_settings_changed();
        keyboard_.invalidate_context_ui();
    }
    void update() override
    {
        set_sensitive(true);
        set_locked(keyboard_.settings().hover_click_enabled);  // locked color: better visible
    }
    bool can_dwell() const override { return !keyboard_.settings().hover_click_enabled; }
};

class BCInsensitive final : public ButtonController {
public:
    using ButtonController::ButtonController;
    void update() override { set_sensitive(false); }
};

// ===========================================================================
// Keyboard
// ===========================================================================

Keyboard::Keyboard(Settings& settings)
    : settings_(settings), word_suggestions_(std::make_unique<WordSuggestions>(*this))
{
}

Keyboard::~Keyboard()
{
    reset();
    palettes_.clear();  // before the rest of the keyboard state goes away
}

int Keyboard::mod_index(uint32_t bit)
{
    for (int i = 0; i < 8; ++i)
        if (bit == (1u << i))
            return i;
    return 0;
}

void Keyboard::register_view(KeyboardView* view)
{
    if (!contains(views_, view))
        views_.push_back(view);
}

void Keyboard::deregister_view(KeyboardView* view) { remove(views_, view); }

template <class F>
void Keyboard::for_each_view(F&& f)
{
    // Views may come and go while being notified (e.g. hiding the window
    // closes a key popup, which deregisters it); iterate over a snapshot.
    const std::vector<KeyboardView*> snapshot = views_;
    for (KeyboardView* v : snapshot)
        if (contains(views_, v))
            f(*v);
}

void Keyboard::reset()
{
    // Keep caps-lock state on layout changes to prevent LP #1313176.
    ignore_capslock();
    release_latched_sticky_keys();
    // NumLock is special, keep its state on exit, except in kiosk setups
    // with sticky_key_release_delay.
    release_locked_sticky_keys(settings_.sticky_key_release_delay != 0.0);
    release_pressed_keys();

    pressed_keys_.clear();
    latched_sticky_keys_.clear();
    locked_sticky_keys_.clear();
    non_modifier_released_ = false;
    pressed_key_ = nullptr;
    pending_modifier_redraws_timer_.stop();
    pending_modifier_redraws_.clear();
    unpress_timers_.clear();
    popup_hide_timer_.stop();
    popup_key_ = nullptr;
    controllers_.clear();
    unlock_visibility();
}

void Keyboard::set_layout(std::unique_ptr<LayoutRoot> layout, const ColorScheme* color_scheme)
{
    reset();
    if (scanner_)
        scanner_->forget_keys();
    palettes_.clear();  // they refer to the old layout
    if (layout_)        // views drop their references before the keys go
        forget_keys(layout_->item().keys());
    layout_.reset();
    layout_ = std::move(layout);
    color_scheme_ = color_scheme;
    on_layout_loaded();
}

void Keyboard::on_layout_loaded()
{
    palettes_.clear();
    word_suggestions_->on_layout_loaded();  // shows/hides the word list items
    layout_->item().for_each([&](LayoutItem& item) {
        if (item.kind() != LayoutItem::Kind::Panel)
            return;
        auto& panel = static_cast<LayoutPanel&>(item);
        if (panel.panel_class != PanelClass::EmojiPalette && panel.panel_class != PanelClass::SymbolPalette)
            return;
        if (!panel.items().empty() && panel.find_id("_character_grid"))
            return;  // already built (shared panel)
        auto palette = std::make_unique<CharacterPalette>(*this, panel, emoji_image_dir);
        if (palette->build())
            palettes_.push_back(std::move(palette));
    });
    layout_->invalidate_caches();

    // Labels decide key actions (e.g. delayed strokes for letters), so
    // configure them now rather than waiting for the first draw.
    for (Key* key : layout_->item().global_keys())
        key->configure_label(mod_mask());
    init_button_controllers();
    init_active_layers();
    // Button controllers may hide items; settle the logical geometry so views
    // can derive the layout's aspect ratio before the first allocation.
    layout_->item().update_log_rects();
    for_each_view([&](KeyboardView& v) { v.on_layout_loaded(); });
    invalidate_ui();
    commit_ui_updates();
}

void Keyboard::init_button_controllers()
{
    controllers_.clear();
    if (!layout_)
        return;
    for (Key* key : layout_->item().global_keys()) {
        std::unique_ptr<ButtonController> bc;
        const std::string& id = key->id;
        if (key->is_layer_button())
            bc = std::make_unique<BCLayer>(*this, *key);
        else if (id == "hide")
            bc = std::make_unique<BCHide>(*this, *key);
        else if (id == "move")
            bc = std::make_unique<BCMove>(*this, *key);
        else if (id == "settings")
            bc = std::make_unique<BCPreferences>(*this, *key);
        else if (id == "quit")
            bc = std::make_unique<BCQuit>(*this, *key);
        else if (id == "showclick")
            bc = std::make_unique<BCShowClick>(*this, *key);
        else if (id == "previous-predictions")
            bc = std::make_unique<BCPreviousPredictions>(*this, *key);
        else if (id == "next-predictions")
            bc = std::make_unique<BCNextPredictions>(*this, *key);
        else if (id == "expand-corrections")
            bc = std::make_unique<BCExpandCorrections>(*this, *key);
        else if (id == "pause-learning")
            bc = std::make_unique<BCPauseLearning>(*this, *key);
        else if (id == "language")
            bc = std::make_unique<BCLanguage>(*this, *key);
        else if (id.starts_with("_palette_header"))
            bc = std::make_unique<BCPaletteHeader>(*this, *key);
        else if (id == "singleclick")
            bc = std::make_unique<BCClick>(*this, *key, ClickSimulator::PRIMARY_BUTTON, ClickType::Single);
        else if (id == "middleclick")
            bc = std::make_unique<BCClick>(*this, *key, ClickSimulator::MIDDLE_BUTTON, ClickType::Single);
        else if (id == "secondaryclick")
            bc = std::make_unique<BCClick>(*this, *key, ClickSimulator::SECONDARY_BUTTON, ClickType::Single);
        else if (id == "doubleclick")
            bc = std::make_unique<BCClick>(*this, *key, ClickSimulator::PRIMARY_BUTTON, ClickType::Double);
        else if (id == "dragclick")
            bc = std::make_unique<BCClick>(*this, *key, ClickSimulator::PRIMARY_BUTTON, ClickType::Drag);
        else if (id == "hoverclick")
            bc = std::make_unique<BCHoverClick>(*this, *key);
        else if (key->is_click_type_key())
            bc = std::make_unique<BCInsensitive>(*this, *key);
        if (bc)
            controllers_[key] = std::move(bc);
    }
}

ButtonController* Keyboard::button_controller(const Key* key) const
{
    const auto it = controllers_.find(key);
    return it != controllers_.end() ? it->second.get() : nullptr;
}

Key* Keyboard::find_key(std::string_view id) const
{
    if (!layout_)
        return nullptr;
    for (Key* key : layout_->item().keys())
        if (key->theme_id == id || key->id == id)
            return key;
    return nullptr;
}

bool Keyboard::has_input_sequences() const
{
    return std::any_of(views_.begin(), views_.end(), [](KeyboardView* v) { return v->has_input_sequences(); });
}

// --- visibility ----------------------------------------------------------------

std::optional<bool> Keyboard::is_visible() const
{
    for (KeyboardView* v : views_)
        if (auto vis = v->is_visible())
            return vis;
    return std::nullopt;
}

void Keyboard::set_visible(bool visible)
{
    unlock_visibility();  // unlock frequently in case of stuck keys
    if (!visible)
        for_each_view([&](KeyboardView& v) { v.hide_touch_feedback(nullptr); });
    for_each_view([&](KeyboardView& v) { v.set_visible(visible); });
}

void Keyboard::toggle_visible() { set_visible(!is_visible().value_or(false)); }

void Keyboard::request_visibility(bool visible)
{
    if (visibility_locked_)
        visibility_requested_ = visible;
    else
        set_visible(visible);
}

void Keyboard::lock_visibility() { visibility_locked_ = true; }

void Keyboard::unlock_visibility()
{
    visibility_locked_ = false;
    visibility_requested_.reset();
}

void Keyboard::unlock_and_apply_visibility()
{
    if (visibility_locked_) {
        const auto visible = visibility_requested_;
        unlock_visibility();
        if (visible)
            set_visible(*visible);
    }
}

// --- drawing ----------------------------------------------------------------------

void Keyboard::redraw(const std::vector<Key*>& keys, bool invalidate)
{
    for_each_view([&](KeyboardView& v) { v.redraw(keys, invalidate); });
}

void Keyboard::redraw_all()
{
    for_each_view([&](KeyboardView& v) { v.redraw_all(); });
}

void Keyboard::redraw_item(LayoutItem& item)
{
    for_each_view([&](KeyboardView& v) { v.redraw_item(item); });
}

CharacterPalette* Keyboard::palette_at(Point p) const
{
    for (const auto& palette : palettes_)
        if (palette->grid_contains(p))
            return palette.get();
    return nullptr;
}

CharacterPalette* Keyboard::palette_for_header_key(const Key* key) const
{
    for (const auto& palette : palettes_)
        if (palette->owns_header_key(key))
            return palette.get();
    return nullptr;
}

void Keyboard::on_layout_fitted()
{
    for (const auto& palette : palettes_)
        palette->on_layout_fitted();
    word_suggestions_->on_layout_fitted();
    if (scanner_)
        scanner_->update_layer();  // the keys moved: chunk them again
}

void Keyboard::redraw_labels(bool invalidate)
{
    for_each_view([&](KeyboardView& v) { v.redraw_labels(invalidate); });
}

void Keyboard::commit_ui_updates()
{
    unsigned mask = invalidated_ui_;
    if (mask & UIMask::SUGGESTIONS)
        word_suggestions_->update_suggestions_ui();  // before the controllers: scroll buttons
    if (mask & UIMask::CONTROLLERS) {
        for (auto& [key, controller] : controllers_)
            controller->update();
        mask = invalidated_ui_;  // controllers may have added more
    }
    if (mask & UIMask::LAYERS)
        update_visible_layers();
    if (mask & UIMask::LAYOUT)
        for_each_view([&](KeyboardView& v) { v.update_layout(); });
    for_each_view([&](KeyboardView& v) { v.apply_ui_updates(mask); });
    if (scanner_ && (mask & (UIMask::LAYERS | UIMask::LAYOUT | UIMask::SIZE)))
        scanner_->update_layer();
    if (mask & UIMask::REDRAW)
        redraw_all();
    invalidated_ui_ = 0;
}

// --- layers -----------------------------------------------------------------------

std::vector<std::string> Keyboard::layer_ids(const LayerId& parent) const
{
    if (!layout_)
        return {};
    if (parent)
        return layout_->layer_ids(*parent);
    return layout_->layer_ids();
}

bool Keyboard::is_first_layer_id(const LayerId& layer_id, const LayerId& parent) const
{
    const auto layers = layer_ids(parent);
    return !layers.empty() && layer_id && layers.front() == *layer_id;
}

LayerId Keyboard::active_layer_id(const LayerId& parent) const
{
    const auto layers = layer_ids(parent);
    if (layers.empty())
        return std::nullopt;
    for (const auto& [p, active] : active_layer_ids_) {
        if (p == parent) {
            if (active && contains(layers, *active))
                return active;
            break;
        }
    }
    return layers.front();
}

std::vector<LayerId> Keyboard::active_layer_ids() const
{
    std::vector<LayerId> ids;
    for (const auto& [p, active] : active_layer_ids_)
        ids.push_back(active);
    return ids;
}

void Keyboard::set_active_layer_id(const LayerId& layer_id, const LayerId& parent)
{
    const auto layers = layer_ids(parent);
    if (layers.empty())
        return;
    const LayerId value = (!layer_id || !contains(layers, *layer_id)) ? LayerId{layers.front()} : layer_id;
    for (auto& [p, active] : active_layer_ids_) {
        if (p == parent) {
            active = value;
            return;
        }
    }
    active_layer_ids_.emplace_back(parent, value);
}

void Keyboard::init_active_layers()
{
    // Drop entries that don't exist in the current layout.
    const auto all = layer_ids();
    std::erase_if(active_layer_ids_, [&](const auto& e) { return e.first && !contains(all, *e.first); });

    // Valid layer ids for all parent layers.
    for (const auto& lid : all) {
        const LayerId parent = LayoutItem::layer_to_parent_id(lid);
        const auto ids = layer_ids(parent);
        auto it = std::find_if(active_layer_ids_.begin(), active_layer_ids_.end(),
                               [&](const auto& e) { return e.first == parent; });
        if (!ids.empty()) {
            if (it == active_layer_ids_.end())
                active_layer_ids_.emplace_back(parent, ids.front());
            else if (!it->second || !contains(ids, *it->second))
                it->second = ids.front();
        }
        else if (it == active_layer_ids_.end()) {
            active_layer_ids_.emplace_back(parent, std::nullopt);
        }
    }
}

void Keyboard::update_visible_layers()
{
    if (!layout_)
        return;
    const auto layers = layer_ids();
    if (layers.empty())
        return;
    std::vector<LayerId> visible{std::nullopt, layers.front()};
    for (const auto& id : active_layer_ids())
        visible.push_back(id);
    layout_->set_visible_layers(visible);
    invalidated_ui_ |= UIMask::LAYOUT;
}

bool Keyboard::maybe_switch_to_first_layer(const Key& key)
{
    if (layer_locked_)
        return false;
    std::optional<bool> unlatch = key.can_unlatch_layer();
    if (!unlatch)  // backwards compatibility with Onboard < 0.99
        unlatch = !key.is_layer_button() && key.id != "move" && key.id != "showclick";
    if (*unlatch) {
        set_active_layer_id(std::nullopt);
        invalidate_visible_layers();
        invalidate_canvas();
        invalidate_context_ui();  // update layer button state
    }
    return *unlatch;
}

// --- typing state -------------------------------------------------------------------

bool Keyboard::is_typing() const
{
    if (pressed_key_ && pressed_key_->is_text_changing())
        return true;
    return now_seconds() - last_typing_time_ <= 0.5;
}

// --- key input ----------------------------------------------------------------------

void Keyboard::key_down(Key* key, KeyboardView* view, const KeyEvent& ev, bool action)
{
    if (!key || !key->sensitive)
        return;

    // Stop hiding the keyboard until all keys have been released.
    lock_visibility();

    // stop timed redrawing for this key
    unpress_timers_.erase(key);

    set_temporary_modifiers(0);
    update_temporary_key_label(*key, 0);

    key->pressed = true;
    pressed_key_ = key;
    on_key_pressed(*key, view, action);

    // Get drawing behind us now, so it can't delay key_up().
    redraw({key});

    if (action) {
        do_key_down_action(*key, view, ev);
        if (key->is_text_changing())
            last_typing_time_ = now_seconds();
    }

    if (!contains(pressed_keys_, key))
        pressed_keys_.push_back(key);
}

void Keyboard::key_up(Key* key, KeyboardView* view, const KeyEvent& ev, bool action)
{
    if (key && key->sensitive) {
        // Was the key nothing but pressed before?
        bool extend_pressed_state = key->is_pressed_only();

        if (action) {
            // If there was no down action yet (dragging), catch up now.
            if (!key->activated)
                do_key_down_action(*key, view, ev);
            do_key_up_action(*key, view, ev);
            word_suggestions_->on_after_key_release(*key);
            if (key->type == KeyType::Button)
                invalidate_context_ui();
        }
        else if (key->activated) {
            // No action: the press was cancelled (long press, touch cancel,
            // dragged away). Keys already sent on press, like BackSpace,
            // still need their release, or they keep auto-repeating.
            if (key->synth_pressed)
                send_key_release(*key, view, ev);
            // long press: switch to layer 0 after long pressing snippets
            if (key->type == KeyType::Macro)
                maybe_switch_to_first_layer(*key);
        }

        extend_pressed_state = extend_pressed_state && key->is_pressed_only() && action;

        if (extend_pressed_state && ev.is_touch) {
            // Keep the key pressed a little longer for clear touch feedback.
            auto timer = std::make_unique<Timer>();
            timer->start_once(UNPRESS_DELAY, [this, key] {
                key->pressed = false;
                on_key_unpressed(*key);
                unpress_timers_.erase(key);  // destroys this timer; safe from its callback
            });
            unpress_timers_[key] = std::move(timer);
        }
        else {
            key->pressed = false;
            on_key_unpressed(*key);
        }

        key->activated = false;
        remove(pressed_keys_, key);
        if (key->is_text_changing())
            last_typing_time_ = now_seconds();
    }

    // Was this the final touch sequence?
    if (!has_input_sequences()) {
        non_modifier_released_ = false;
        pressed_keys_.clear();
        pressed_key_ = nullptr;
        unlock_and_apply_visibility();
    }

    commit_ui_updates();
}

bool Keyboard::key_long_press(Key* key, KeyboardView* view, int button)
{
    if (!key)
        return false;
    bool long_pressed = false;

    if (LayoutItem* sublayout = key->popup_layout()) {
        if (view)
            view->show_popup_layout(*key, *sublayout);
        long_pressed = true;
    }
    else if (key->type == KeyType::Button) {
        if (ButtonController* c = button_controller(key))
            c->long_press(view, button);
    }
    else if (key->type == KeyType::Macro) {
        const int id = static_cast<int>(parse_int(std::get<std::string>(key->code)).value_or(0));
        if (view)
            view->edit_snippet(id);
        long_pressed = true;
    }
    else if (get_key_action(*key) == KeyAction::DelayedStroke && !key->is_word_suggestion()) {
        if (const auto* alternatives = find_canonical_equivalents(key->label)) {
            if (view) {
                view->hide_touch_feedback(key);
                view->show_popup_alternative_chars(*key, *alternatives);
            }
            long_pressed = true;
        }
    }

    if (long_pressed)
        key->activated = true;  // no more drag selection
    return long_pressed;
}

void Keyboard::do_key_down_action(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    const KeyAction action = get_key_action(key);
    const bool can_send_key = (!key.sticky || !key.active) && action != KeyAction::DelayedStroke;
    if (can_send_key)
        send_key_down(key, view, ev);

    // Modifier keys may change the labels of many keys.
    if (can_send_key && key.is_modifier())
        redraw_labels(false);

    if (key.type == KeyType::Button) {
        if (ButtonController* c = button_controller(&key))
            key.activated = c->is_activated_on_press();
    }
}

void Keyboard::do_key_up_action(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    if (key.sticky) {
        bool can_send_key;
        if (key.is_modifier() && !can_cycle_modifiers()) {  // multi-touch release
            can_send_key = true;
        }
        else {  // single touch/click
            can_send_key = step_sticky_key(key, ev);
            redraw({&key});
        }
        if (can_send_key) {
            send_key_up(key, view);
            if (key.is_modifier())
                redraw_labels(false);
        }
    }
    else {
        release_non_sticky_key(key, view, ev);
    }

    // Multi-touch: stop cycling modifiers if a non-modifier was pressed.
    if (!key.is_modifier())
        non_modifier_released_ = true;
}

void Keyboard::send_key_down(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    const uint32_t modifier = key.modifier;
    if (modifier == Mod::ALT && is_alt_special()) {
        last_alt_key_ = &key;
    }
    else {
        const KeyAction action = get_key_action(key);
        if (action != KeyAction::DelayedStroke) {
            maybe_send_alt_press_for_key(key, view, ev);
            maybe_lock_temporary_modifiers_for_key(key);
            send_key_press(key, view, ev);
        }
        if (action == KeyAction::DoubleStroke)  // e.g. CAPS
            send_key_release(key, view, ev);
    }

    if (modifier) {
        do_lock_modifiers(modifier);
        invalidate_context_ui();
        key.activated = true;  // modifiers set -> can't undo press anymore
    }
}

void Keyboard::send_key_up(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    const uint32_t modifier = key.modifier;
    const KeyAction action = get_key_action(key);

    // Unlock most modifiers before the key release (LP: #1532254).
    if (modifier && action != KeyAction::DoubleStroke) {
        do_unlock_modifiers(modifier);
        invalidate_context_ui();
    }

    if (modifier == Mod::ALT && is_alt_special()) {
        // delayed Alt handling
    }
    else if (action == KeyAction::DoubleStroke || action == KeyAction::DelayedStroke) {
        maybe_send_alt_press_for_key(key, view, ev);
        maybe_lock_temporary_modifiers_for_key(key);
        if (key.type == KeyType::Char) {
            word_suggestions_->on_before_key_press(key);
            type_string(std::get<std::string>(key.code));
        }
        else {
            send_key_press(key, view, ev);
            send_key_release(key, view, ev);
        }
    }
    else {
        send_key_release(key, view, ev);
    }

    // Unlock NumLock, CAPS, etc. after the key events, else they toggle back.
    if (modifier && action == KeyAction::DoubleStroke) {
        do_unlock_modifiers(modifier);
        invalidate_context_ui();
    }

    unlock_all_temporary_modifiers();
    maybe_send_alt_release_for_key(view, ev);

    // plausibility check for modifier counts
    for (int i = 0; i < 8; ++i) {
        if (mods_[static_cast<size_t>(i)] < 0) {
            OB_WARN(LOG, "Negative count for modifier ", (1u << i), ", reset.");
            mods_[static_cast<size_t>(i)] = 0;
            external_mod_changes_[static_cast<size_t>(i)] = 0;
        }
    }
}

void Keyboard::send_key_press(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    bool activated = true;
    if (!key.type) {
        key.activated = false;
        return;
    }
    // Multi-character strings are typed on release; everything else of
    // these types is pressed now and needs a matching release.
    if (key.is_keystroke()) {
        key.synth_pressed = *key.type != KeyType::Char || utf8_length(std::get<std::string>(key.code)) == 1;
        if (key.synth_pressed)
            word_suggestions_->on_before_key_press(key);
    }
    switch (*key.type) {
    case KeyType::Keycode:
        press_keycode(static_cast<int>(std::get<long long>(key.code)));
        break;
    case KeyType::Keysym:
        press_keysym(static_cast<uint32_t>(std::get<long long>(key.code)));
        break;
    case KeyType::Char: {
        const auto& s = std::get<std::string>(key.code);
        if (utf8_length(s) == 1)
            press_unicode(utf8_first_codepoint(s));
        break;
    }
    case KeyType::KeypressName:
        press_keysym(keysym_from_name(std::get<std::string>(key.code)));
        break;
    case KeyType::Button:
        activated = false;
        if (ButtonController* c = button_controller(&key)) {
            activated = c->is_activated_on_press();
            c->press(view, ev);
        }
        break;
    default:
        activated = false;
        break;
    }
    key.activated = activated;
}

void Keyboard::send_key_release(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    if (!key.type)
        return;
    key.synth_pressed = false;
    switch (*key.type) {
    case KeyType::Char: {
        const auto& s = std::get<std::string>(key.code);
        if (utf8_length(s) == 1)
            release_unicode(utf8_first_codepoint(s));
        else
            insert_string(s);
        break;
    }
    case KeyType::Keysym:
        release_keysym(static_cast<uint32_t>(std::get<long long>(key.code)));
        break;
    case KeyType::KeypressName:
        release_keysym(keysym_from_name(std::get<std::string>(key.code)));
        break;
    case KeyType::Keycode:
        release_keycode(static_cast<int>(std::get<long long>(key.code)));
        break;
    case KeyType::Button:
        if (ButtonController* c = button_controller(&key))
            c->release(view, ev);
        break;
    case KeyType::Macro: {
        const int id = static_cast<int>(parse_int(std::get<std::string>(key.code)).value_or(0));
        insert_snippet_or_edit(id, view);
        break;
    }
    case KeyType::Script:
        OB_WARN(LOG, "script keys aren't supported: ", std::get<std::string>(key.code));
        break;
    case KeyType::Word:
    case KeyType::Correction:
        word_suggestions_->insert_choice(key);
        break;
    default:
        break;
    }
}

void Keyboard::insert_snippet_or_edit(int snippet_id, KeyboardView* view)
{
    const auto it = settings_.snippets.find(snippet_id);
    if (it != settings_.snippets.end() && !it->second.text.empty())
        insert_string(it->second.text);
    else if (KeyboardView* v = view ? view : main_view())
        v->edit_snippet(snippet_id);
}

void Keyboard::release_non_sticky_key(Key& key, KeyboardView* view, const KeyEvent& ev)
{
    send_key_up(key, view, ev);

    // Don't release latched modifiers for click buttons yet, allows clicks
    // with modifiers.
    if (!key.is_layer_button() && !(key.type == KeyType::Button && key.is_click_type_key()))
        release_latched_sticky_keys({}, true);

    // switch to layer 0 on (almost) any key release
    maybe_switch_to_first_layer(key);
}

bool Keyboard::step_sticky_key(Key& key, const KeyEvent& ev)
{
    const auto [active, locked] = step_sticky_key_state(key, key.active, key.locked, ev);
    const bool was_active = key.active;
    bool deactivated = false;
    key.active = active;
    key.locked = locked;
    Key* k = &key;
    if (active) {
        if (locked) {
            remove(latched_sticky_keys_, k);
            if (!contains(locked_sticky_keys_, k))
                locked_sticky_keys_.push_back(k);
        }
        else {
            if (!contains(latched_sticky_keys_, k))
                latched_sticky_keys_.push_back(k);
            remove(locked_sticky_keys_, k);
        }
    }
    else {
        remove(latched_sticky_keys_, k);
        remove(locked_sticky_keys_, k);
        deactivated = was_active || !can_activate_key(key);  // push-button
    }
    return deactivated;
}

bool Keyboard::can_activate_key(const Key& key) const
{
    const StickyBehavior b = sticky_key_behavior(key);
    return can_latch(b) || can_lock(b);
}

std::pair<bool, bool> Keyboard::step_sticky_key_state(const Key& key, bool active, bool locked,
                                                      const KeyEvent& ev) const
{
    const StickyBehavior b = sticky_key_behavior(key);
    if (ev.type == EventType::DoubleClick && can_lock_on_double_click(b)) {
        return {true, true};  // any state -> locked
    }
    if (!active) {  // off -> latched or locked
        if (can_latch(b))
            active = true;
        else if (can_lock_on_single_click(b)) {
            active = true;
            locked = true;
        }
    }
    else if (!key.locked && can_lock_on_single_click(b)) {  // latched -> locked
        locked = true;
    }
    else if (can_cycle(b)) {  // latched or locked -> off
        active = false;
        locked = false;
    }
    return {active, locked};
}

StickyBehavior Keyboard::sticky_key_behavior(const Key& key) const
{
    auto from_settings = [this](const std::string& group) -> std::optional<StickyBehavior> {
        const auto it = settings_.sticky_key_behavior.find(group);
        if (it == settings_.sticky_key_behavior.end() || it->second.empty())
            return std::nullopt;
        auto b = sticky_behavior_from_string(it->second);
        if (!b)
            OB_WARN(LOG, "Invalid sticky behavior '", it->second, "' for group '", group, "'");
        return b;
    };

    std::optional<StickyBehavior> b = from_settings(key.id);
    if (!b && key.sticky_behavior)
        b = key.sticky_behavior;
    if (!b) {
        if (key.is_modifier())
            b = from_settings("modifiers");
        if (key.is_layer_button())
            b = from_settings("layers");
    }
    if (!b)
        b = from_settings("all");
    return b.value_or(StickyBehavior::Cycle);
}

KeyAction Keyboard::get_key_action(const Key& key) const
{
    std::optional<KeyAction> action = key.action;
    if (!action) {
        if (key.type == KeyType::Button) {
            action = KeyAction::DelayedStroke;
            if (ButtonController* c = button_controller(&key); c && c->is_activated_on_press())
                action = KeyAction::SingleStroke;
        }
        else if (key.type != KeyType::Word && key.type != KeyType::Correction) {
            const std::string& label = key.label;
            const bool single_alnum = utf8_length(label) == 1 && g_unichar_isalnum(utf8_first_codepoint(label));
            if (single_alnum || key.id == "SPCE" || find_canonical_equivalents(label))
                action = settings_.default_key_action;
            else
                action = KeyAction::SingleStroke;
        }
        else {
            action = KeyAction::SingleStroke;
        }
    }
    // Keys with a popup must allow long presses.
    if (*action != KeyAction::DelayedStroke && key.popup_layout())
        action = KeyAction::DelayedStroke;
    return *action;
}

bool Keyboard::can_cycle_modifiers() const
{
    // Not for multi-touch with at least one pressed non-modifier key.
    for (Key* k : pressed_keys_)
        if (!k->is_modifier())
            return false;
    return !non_modifier_released_;
}

// --- modifiers ------------------------------------------------------------------------

uint32_t Keyboard::mod_mask() const
{
    uint32_t mask = 0;
    for (int i = 0; i < 8; ++i)
        if (mods_[static_cast<size_t>(i)])
            mask |= 1u << i;
    return mask;
}

void Keyboard::set_temporary_modifiers(uint32_t mod_mask)
{
    if (!mod_mask || mod_mask == Mod::SHIFT || mod_mask == Mod::CAPS || mod_mask == Mod::CTRL ||
        mod_mask == Mod::SUPER || mod_mask == Mod::ALTGR)
        temporary_modifiers_ = mod_mask;
}

void Keyboard::update_temporary_key_label(Key& key, uint32_t temp_mod_mask)
{
    temp_mod_mask |= mod_mask();
    if (key.mod_mask != temp_mod_mask)
        key.configure_label(temp_mod_mask);
}

void Keyboard::maybe_lock_temporary_modifiers_for_key(const Key& key)
{
    const uint32_t modifier = temporary_modifiers_;
    if (modifier && key.modifier != modifier && !key.is_button())
        lock_temporary_modifiers(ModSource::Keyboard, modifier);
}

void Keyboard::lock_temporary_modifiers(ModSource source, uint32_t mod_mask)
{
    locked_temporary_modifiers_[source].push_back(mod_mask);
    do_lock_modifiers(mod_mask);
}

void Keyboard::unlock_temporary_modifiers(ModSource source)
{
    auto it = locked_temporary_modifiers_.find(source);
    if (it != locked_temporary_modifiers_.end() && !it->second.empty()) {
        const uint32_t mask = it->second.back();
        it->second.pop_back();
        do_unlock_modifiers(mask);
    }
}

void Keyboard::unlock_all_temporary_modifiers()
{
    if (locked_temporary_modifiers_.empty())
        return;
    std::map<uint32_t, int> counts;
    for (const auto& [source, stack] : locked_temporary_modifiers_)
        for (uint32_t mask : stack)
            for (int bit = 0; bit < 8; ++bit)
                if (mask & (1u << bit))
                    counts[1u << bit]++;
    locked_temporary_modifiers_.clear();
    do_unlock_modifier_counts(counts);
}

void Keyboard::do_lock_modifiers(uint32_t mod_mask)
{
    uint32_t mods_to_lock = 0;
    for (int bit = 0; bit < 8; ++bit) {
        const uint32_t mod_bit = 1u << bit;
        if (!(mod_mask & mod_bit))
            continue;
        if (!mods_[static_cast<size_t>(bit)]) {
            // Alt activates the window manager's move mode -> delay it.
            if (mod_bit != Mod::ALT || !is_alt_special())
                mods_to_lock |= mod_bit;
        }
        mods_[static_cast<size_t>(bit)]++;
    }
    if (mods_to_lock)
        lock_mod(mods_to_lock);
}

void Keyboard::do_unlock_modifiers(uint32_t mod_mask)
{
    std::map<uint32_t, int> counts;
    for (int bit = 0; bit < 8; ++bit)
        if (mod_mask & (1u << bit))
            counts[1u << bit] = 1;
    if (!counts.empty())
        do_unlock_modifier_counts(counts);
}

void Keyboard::do_unlock_modifier_counts(const std::map<uint32_t, int>& mod_counts)
{
    uint32_t mods_to_unlock = 0;
    for (const auto& [mod_bit, count] : mod_counts) {
        int& n = mods_[static_cast<size_t>(mod_index(mod_bit))];
        n -= count;
        if (!n && (mod_bit != Mod::ALT || !is_alt_special()))
            mods_to_unlock |= mod_bit;
    }
    if (mods_to_unlock)
        unlock_mod(mods_to_unlock);
}

bool Keyboard::is_alt_special() const { return !settings_.force_to_top; }

void Keyboard::maybe_send_alt_press_for_key(const Key& key, KeyboardView* view, const KeyEvent& ev)
{
    if (mods_[mod_index(Mod::ALT)] && is_alt_special() && !key.active && key.type != KeyType::Button)
        maybe_send_alt_press(view, ev);
}

void Keyboard::maybe_send_alt_release_for_key(KeyboardView* view, const KeyEvent& ev)
{
    if (alt_locked_)
        maybe_send_alt_release(view, ev);
}

void Keyboard::maybe_send_alt_press(KeyboardView* view, const KeyEvent& ev)
{
    if (mods_[mod_index(Mod::ALT)] && !alt_locked_) {
        alt_locked_ = true;
        if (last_alt_key_)
            send_key_press(*last_alt_key_, view, ev);
        lock_mod(Mod::ALT);
    }
}

void Keyboard::maybe_send_alt_release(KeyboardView* view, const KeyEvent& ev)
{
    if (alt_locked_) {
        alt_locked_ = false;
        if (last_alt_key_)
            send_key_release(*last_alt_key_, view, ev);
        unlock_mod(Mod::ALT);
    }
}

void Keyboard::set_modifiers(uint32_t mask)
{
    // The special handling of ALT confuses the detection of outside changes.
    if (alt_locked_ || temporary_modifiers_ || is_typing() || !layout_)
        return;

    for (int bit = 0; bit < 8; ++bit) {
        const uint32_t mod_bit = 1u << bit;
        // Locking modifiers redraw directly, others after a delay to prevent
        // flashing keys while typing on a hardware keyboard.
        const double delay = (mod_bit & (Mod::CAPS | Mod::NUMLK)) ? 0.0 : settings_.modifier_update_delay;
        if (delay >= 0)
            set_modifier(mod_bit, (mask & mod_bit) != 0, delay);
    }
}

void Keyboard::set_modifier(uint32_t mod_bit, bool active, double draw_delay)
{
    std::vector<Key*> keys;
    for (Key* key : layout_->item().keys())
        if (key->modifier == mod_bit)
            keys.push_back(key);

    const size_t i = static_cast<size_t>(mod_index(mod_bit));
    const bool active_before = mods_[i] != 0;

    if (!active_before && active) {
        mods_[i] += 1;
        external_mod_changes_[i] = 1;
        for (Key* key : keys)
            if (key->sticky)
                step_sticky_key(*key, KeyEvent{});
    }
    else if (active_before && !active) {
        mods_[i] = 0;
        external_mod_changes_[i] = 0;
        for (Key* key : keys) {
            remove(latched_sticky_keys_, key);
            remove(locked_sticky_keys_, key);
            key->active = false;
            key->locked = false;
        }
    }

    if (active != active_before) {
        if (active && draw_delay > 0.0) {
            queue_pending_modifier_redraw(mod_bit, active, std::move(keys), draw_delay);
        }
        else {
            redraw(keys);
            redraw_labels(false);
        }
    }
}

void Keyboard::queue_pending_modifier_redraw(uint32_t mod_bit, bool active, std::vector<Key*> keys, double delay)
{
    const auto it = pending_modifier_redraws_.find(mod_bit);
    if (it == pending_modifier_redraws_.end())
        pending_modifier_redraws_[mod_bit] = {active, std::move(keys)};
    else if (it->second.first != active)
        pending_modifier_redraws_.erase(it);  // no lasting effect

    if (pending_modifier_redraws_.empty()) {
        pending_modifier_redraws_timer_.stop();
        return;
    }
    pending_modifier_redraws_timer_.start_once(delay, [this] {
        for (auto& [bit, entry] : pending_modifier_redraws_)
            redraw(entry.second);
        redraw_labels(false);
        pending_modifier_redraws_.clear();
    });
}

void Keyboard::release_latched_sticky_keys(const std::vector<Key*>& except_keys, bool only_unpressed,
                                           bool skip_externally_set_modifiers)
{
    if (latched_sticky_keys_.empty())
        return;
    for (Key* key : std::vector<Key*>(latched_sticky_keys_)) {
        if (contains(except_keys, key))
            continue;
        // Don't release still pressed modifiers (multi-touch combinations).
        if (only_unpressed && key->pressed)
            continue;
        // Don't release modifiers latched due to external action.
        if (skip_externally_set_modifiers && key->is_modifier() &&
            external_mod_changes_[static_cast<size_t>(mod_index(key->modifier))])
            continue;
        send_key_up(*key);
        remove(latched_sticky_keys_, key);
        key->active = false;
        redraw({key});
    }
    redraw_labels(false);
}

void Keyboard::release_locked_sticky_keys(bool release_all)
{
    if (locked_sticky_keys_.empty())
        return;
    for (Key* key : std::vector<Key*>(locked_sticky_keys_)) {
        // NumLock is special, keep its state on exit if not told otherwise.
        if (release_all || key->modifier != Mod::NUMLK) {
            send_key_up(*key);
            remove(locked_sticky_keys_, key);
            key->active = false;
            key->locked = false;
            key->pressed = false;
            redraw({key});
        }
    }
    redraw_labels(false);
}

void Keyboard::set_click_simulator(ClickSimulator* cs)
{
    if (click_sim_)
        click_sim_->on_done = nullptr;
    click_sim_ = cs;
    if (cs) {
        cs->on_done = [this] {
            // like CSFloatingSlave: latched modifiers applied to the click
            release_latched_sticky_keys();
            invalidate_context_ui();
            commit_ui_updates();
        };
    }
    invalidate_context_ui();
    commit_ui_updates();
}

void Keyboard::forget_keys(const std::vector<Key*>& keys)
{
    if (keys.empty())
        return;
    for_each_view([&](KeyboardView& v) { v.forget_keys(keys); });
    for (Key* key : keys) {
        if (key->synth_pressed)
            send_key_release(*key, nullptr, KeyEvent{});
        unpress_timers_.erase(key);
        remove(pressed_keys_, key);
        remove(latched_sticky_keys_, key);
        remove(locked_sticky_keys_, key);
        if (pressed_key_ == key)
            pressed_key_ = nullptr;
        if (last_alt_key_ == key)
            last_alt_key_ = nullptr;
        controllers_.erase(key);
    }
}

void Keyboard::release_pressed_keys()
{
    for_each_view([&](KeyboardView& v) { v.hide_touch_feedback(nullptr); });
    for (auto& [key, timer] : unpress_timers_)
        key->pressed = false;
    unpress_timers_.clear();
    if (!layout_)
        return;
    for (Key* key : layout_->item().keys()) {
        if (key->pressed && key->type &&
            (*key->type == KeyType::Char || *key->type == KeyType::Keysym || *key->type == KeyType::KeypressName ||
             *key->type == KeyType::Keycode)) {
            OB_WARN(LOG, "Releasing still pressed key '", key->id, "'");
            send_key_up(*key);
            key->pressed = false;
        }
    }
}

void Keyboard::ignore_capslock()
{
    if (!layout_)
        return;
    for (Key* key : layout_->item().keys()) {
        if (key->modifier == Mod::CAPS) {
            key->pressed = false;
            key->active = false;
            key->locked = false;
            remove(latched_sticky_keys_, key);
            remove(locked_sticky_keys_, key);
        }
    }
}

void Keyboard::on_outside_click()
{
    release_latched_sticky_keys();
    word_suggestions_->on_outside_click();
}

// --- feedback ---------------------------------------------------------------------------

void Keyboard::on_key_pressed(Key& key, KeyboardView* view, bool action)
{
    if (action && settings_.audio_feedback_enabled && view && on_key_sound)
        on_key_sound();
    if (!settings_.touch_feedback_enabled || !key.can_show_label_popup() || !view)
        return;
    if (popup_key_ && popup_key_ != &key)
        view->hide_touch_feedback(popup_key_);
    popup_hide_timer_.stop();
    popup_key_ = &key;
    view->show_touch_feedback(key);
}

void Keyboard::on_key_unpressed(Key& key)
{
    set_temporary_modifiers(0);
    update_temporary_key_label(key, 0);
    redraw({&key});

    if (!settings_.touch_feedback_enabled)
        return;
    Key* k = &key;
    popup_hide_timer_.start_once(settings_.popup_duration, [this, k] {
        for_each_view([&](KeyboardView& v) { v.hide_touch_feedback(k); });
        if (popup_key_ == k)
            popup_key_ = nullptr;
    });
}

// --- key synthesis (TextChangerKeyStroke) ------------------------------------------------

void Keyboard::press_keycode(int keycode)
{
    if (vk_ && keycode)
        vk_->press_keycode(keycode);
}

void Keyboard::release_keycode(int keycode)
{
    if (vk_ && keycode)
        vk_->release_keycode(keycode);
}

void Keyboard::press_keysym(uint32_t keysym)
{
    if (!vk_ || !keysym)
        return;
    const auto [keycode, mask] = vk_->keycode_from_keysym(keysym);
    if (mask)
        lock_temporary_modifiers(ModSource::KeySynth, mask);
    pressed_keysyms_[keysym] = keycode;  // the release must go the same way
    press_keycode(keycode);
}

void Keyboard::release_keysym(uint32_t keysym)
{
    if (!vk_ || !keysym)
        return;
    int keycode = 0;
    if (const auto it = pressed_keysyms_.find(keysym); it != pressed_keysyms_.end()) {
        keycode = it->second;
        pressed_keysyms_.erase(it);
    } else {
        keycode = vk_->keycode_from_keysym(keysym).first;
    }
    release_keycode(keycode);
    unlock_temporary_modifiers(ModSource::KeySynth);
}

void Keyboard::press_unicode(char32_t ch)
{
    if (vk_)
        press_keysym(vk_->keysym_from_unicode(ch));
}

void Keyboard::release_unicode(char32_t ch)
{
    if (vk_)
        release_keysym(vk_->keysym_from_unicode(ch));
}

void Keyboard::lock_mod(uint32_t mask)
{
    if (vk_)
        vk_->lock_mod(mask);
}

void Keyboard::unlock_mod(uint32_t mask)
{
    if (vk_)
        vk_->unlock_mod(mask);
}

void Keyboard::apply_scanner_settings()
{
    if (settings_.scanner_enabled) {
        if (!scanner_)
            scanner_ = std::make_unique<Scanner>(*this);
        else
            scanner_->apply_settings();
    }
    else {
        scanner_.reset();
    }
}

void Keyboard::insert_string(const std::string& text)
{
    word_suggestions_->on_text_inserted(text);
    type_string(text);
}

void Keyboard::send_keysym(uint32_t keysym)
{
    press_keysym(keysym);
    release_keysym(keysym);
}

void Keyboard::suppress_modifiers(const std::function<void()>& f)
{
    const uint32_t mask = mod_mask() & (Mod::SHIFT | Mod::CAPS | Mod::CTRL | Mod::ALT | Mod::SUPER | Mod::ALTGR);
    if (mask && vk_)
        vk_->unlock_mod(mask);
    f();
    if (mask && vk_)
        vk_->lock_mod(mask);
}

void Keyboard::request_capitalization()
{
    if (mod_mask() & Mod::SHIFT)
        return;
    for (const char* id : {"LFSH", "RTSH"})
        if (Key* shift = find_key(id)) {
            KeyEvent ev;
            key_down(shift, nullptr, ev);
            key_up(shift, nullptr, ev);
            return;
        }
}

void Keyboard::type_string(const std::string& text)
{
    std::string s = text;
    for (size_t p = 0; (p = s.find("\\n", p)) != std::string::npos;)
        s.replace(p, 2, "\n");  // new lines in snippets

    // Typed characters mustn't be affected by latched modifiers.
    for (char32_t ch : utf8_decode(s)) {
        if (ch == U'\b') {
            press_keysym(KEYSYM_BACKSPACE);
            release_keysym(KEYSYM_BACKSPACE);
        }
        else if (ch == U'\n') {
            // press_unicode("\n") fails in some apps, send Return instead
            press_keysym(KEYSYM_RETURN);
            release_keysym(KEYSYM_RETURN);
        }
        else {
            press_unicode(ch);
            release_unicode(ch);
        }
    }
    last_typing_time_ = now_seconds();
}

}  // namespace onboard
