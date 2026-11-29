// Copyright © 2008-2017 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Central keyboard model: modifiers, sticky keys, layers and button
// controllers. Port of Onboard/Keyboard.py without word suggestions,
// scanning and click simulation.

#pragma once

#include "config.hpp"
#include "layout.hpp"
#include "scanner.hpp"
#include "word_suggestions.hpp"
#include "timer.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace onboard {

enum class EventType { Click, DoubleClick, Dwell };

namespace UIMask {
inline constexpr unsigned CONTROLLERS = 1 << 0;
inline constexpr unsigned SUGGESTIONS = 1 << 1;
inline constexpr unsigned LAYERS = 1 << 2;
inline constexpr unsigned LAYOUT = 1 << 3;
inline constexpr unsigned SIZE = 1 << 4;
inline constexpr unsigned REDRAW = 1 << 5;
inline constexpr unsigned ALL = (1 << 6) - 1;
}  // namespace UIMask

/// Low level key synthesis backend (XTest, uinput, ...).
/// Port of the osk.Virtkey C extension interface.
class VirtKey {
public:
    virtual ~VirtKey() = default;
    virtual const char* name() const = 0;
    virtual void press_keycode(int keycode) = 0;
    virtual void release_keycode(int keycode) = 0;
    /// Keycode and the modifier mask needed to produce keysym in the active
    /// group. May remap a spare keycode. Returns keycode 0 on failure.
    virtual std::pair<int, uint32_t> keycode_from_keysym(uint32_t keysym) = 0;
    virtual uint32_t keysym_from_unicode(char32_t ch) const = 0;
    virtual void lock_mod(uint32_t mod_mask) = 0;
    virtual void unlock_mod(uint32_t mod_mask) = 0;
    /// The system keyboard layout changed: refresh cached keymaps.
    virtual void reload_keymap() {}
    /// A keymap of the backend's own is temporarily in effect (Wayland
    /// virtual keyboard); keymap changes seen now aren't the user's.
    virtual bool keymap_is_temporary() const { return false; }
};

/// Converts the next primary click elsewhere on screen into a secondary,
/// middle, double or drag click (Onboard's click helpers).
enum class ClickType { Single, Double, Drag };

class ClickSimulator {
public:
    static constexpr int PRIMARY_BUTTON = 1;
    static constexpr int MIDDLE_BUTTON = 2;
    static constexpr int SECONDARY_BUTTON = 3;

    virtual ~ClickSimulator() = default;
    virtual const char* name() const = 0;
    virtual bool supports(int button, ClickType type) const = 0;
    /// Map the next primary click; PRIMARY_BUTTON/Single cancels.
    virtual void map_primary_click(int button, ClickType type) = 0;
    virtual int button() const = 0;
    virtual ClickType click_type() const = 0;
    /// The keyboard modifier state changed (e.g. a modifier was latched for
    /// the mapped click).
    virtual void modifiers_changed() {}
    /// A primary click at the pointer, subject to the mapping (hover click).
    /// False if the backend can't click wherever the pointer is.
    virtual bool click_primary() { return false; }

    /// Called when a mapped click was performed or the mapping timed out.
    std::function<void()> on_done;
};

/// Input event details passed along with key presses.
struct KeyEvent {
    int button = 1;
    EventType type = EventType::Click;
    bool is_touch = false;
};

class Keyboard;

/// Callbacks into a view of the keyboard (the main window, popups).
class KeyboardView {
public:
    virtual ~KeyboardView() = default;

    virtual void redraw(const std::vector<Key*>& keys, bool invalidate = true) = 0;
    virtual void redraw_all() = 0;
    /// Redraw the area of a layout item (e.g. a scrolled panel).
    virtual void redraw_item(LayoutItem& /*item*/) { redraw_all(); }
    /// These keys are about to be destroyed: drop all references.
    virtual void forget_keys(const std::vector<Key*>& /*keys*/) {}
    /// Reconfigure labels for the current modifiers and redraw changes.
    virtual void redraw_labels(bool invalidate) = 0;
    virtual std::optional<bool> is_visible() const { return std::nullopt; }
    virtual void set_visible(bool /*visible*/) {}
    virtual void update_layout() {}
    virtual void apply_ui_updates(unsigned /*mask*/) {}
    virtual void on_layout_loaded() {}
    virtual bool has_input_sequences() const { return false; }

    virtual void start_move_window() {}
    virtual void stop_move_window() {}
    virtual void show_touch_handles(bool /*show*/) {}
    virtual void show_popup_layout(Key& /*key*/, LayoutItem& /*layout*/) {}
    virtual void show_popup_alternative_chars(Key& /*key*/, const std::vector<std::string>& /*chars*/) {}
    virtual void show_touch_feedback(Key& /*key*/) {}
    virtual void hide_touch_feedback(Key* /*key*/) {}
    virtual void show_settings() {}
    /// Menu of word prediction languages at the language key; on_select
    /// gets "" for the system default language.
    virtual void show_language_menu(Key& /*key*/, const std::vector<std::string>& /*languages*/,
                                    const std::vector<std::string>& /*recent*/, const std::string& /*active*/,
                                    std::function<void(const std::string&)> /*on_select*/,
                                    std::function<void()> /*on_closed*/)
    {
    }
    virtual void edit_snippet(int /*snippet_id*/) {}
    virtual void quit() {}
};

class ButtonController;
class CharacterPalette;

class Keyboard {
public:
    explicit Keyboard(Settings& settings);
    ~Keyboard();
    Keyboard(const Keyboard&) = delete;
    Keyboard& operator=(const Keyboard&) = delete;

    Settings& settings() { return settings_; }

    // --- setup ----------------------------------------------------------------
    void set_virtkey(VirtKey* vk) { vk_ = vk; }
    VirtKey* virtkey() const { return vk_; }
    /// Settings changed from the keyboard itself (e.g. the click column
    /// toggle); lets the application persist them.
    std::function<void()> on_settings_changed;
    /// Play the key press sound (audio feedback).
    std::function<void()> on_key_sound;
    /// Hover click was turned on or off with its key.
    std::function<void()> on_hover_click_toggled;
    /// Hover click works everywhere (X11), not only on the keyboard.
    bool hover_click_global = false;
    void set_click_simulator(ClickSimulator* cs);
    ClickSimulator* click_simulator() const { return click_sim_; }
    void register_view(KeyboardView* view);
    void deregister_view(KeyboardView* view);
    KeyboardView* main_view() const { return views_.empty() ? nullptr : views_.front(); }

    /// Set or replace the current layout.
    void set_layout(std::unique_ptr<LayoutRoot> layout, const ColorScheme* color_scheme);
    LayoutRoot* layout() const { return layout_.get(); }
    const ColorScheme* color_scheme() const { return color_scheme_; }
    /// Release everything before exit or a layout change.
    void reset();

    // --- visibility -------------------------------------------------------------
    std::optional<bool> is_visible() const;
    void set_visible(bool visible);
    void toggle_visible();
    void request_visibility(bool visible);

    // --- key input (from views) ---------------------------------------------------
    void key_down(Key* key, KeyboardView* view, const KeyEvent& ev, bool action = true);
    void key_up(Key* key, KeyboardView* view, const KeyEvent& ev, bool action = true);
    bool key_long_press(Key* key, KeyboardView* view, int button);
    KeyAction get_key_action(const Key& key) const;
    bool can_activate_key(const Key& key) const;
    StickyBehavior sticky_key_behavior(const Key& key) const;
    std::pair<bool, bool> step_sticky_key_state(const Key& key, bool active, bool locked, const KeyEvent& ev) const;

    /// Type a string, e.g. a snippet or a character from a popup.
    void insert_string(const std::string& text);
    /// Type a string without telling the word suggestions (their own text).
    void type_string(const std::string& text);
    /// Press and release a keysym, e.g. BackSpace.
    void send_keysym(uint32_t keysym);
    /// Run f with the modifiers of the keyboard released, so text comes out
    /// as is (Onboard's suppress_modifiers()).
    void suppress_modifiers(const std::function<void()>& f);
    /// Latch Shift for the next character (auto-capitalization).
    void request_capitalization();
    WordSuggestions& word_suggestions() { return *word_suggestions_; }
    /// The scanner, if scanning is enabled.
    Scanner* scanner() const { return scanner_.get(); }
    /// Enable/disable scanning and apply its settings.
    void apply_scanner_settings();
    void insert_snippet_or_edit(int snippet_id, KeyboardView* view);

    // --- modifiers --------------------------------------------------------------------
    uint32_t mod_mask() const;
    /// Sync with modifiers changed from the outside (physical keyboard).
    void set_modifiers(uint32_t mod_mask);
    void release_latched_sticky_keys(const std::vector<Key*>& except_keys = {}, bool only_unpressed = false,
                                     bool skip_externally_set_modifiers = true);
    void release_locked_sticky_keys(bool release_all = false);
    void release_pressed_keys();
    /// Called on clicks outside the keyboard.
    void on_outside_click();

    // --- layers -----------------------------------------------------------------------
    std::vector<std::string> layer_ids(const LayerId& parent_layer_id = std::nullopt) const;
    LayerId active_layer_id(const LayerId& parent_layer_id = std::nullopt) const;
    std::vector<LayerId> active_layer_ids() const;
    void set_active_layer_id(const LayerId& layer_id, const LayerId& parent_layer_id = std::nullopt);
    bool is_first_layer_id(const LayerId& layer_id, const LayerId& parent_layer_id = std::nullopt) const;
    bool layer_locked() const { return layer_locked_; }
    void set_layer_locked(bool locked) { layer_locked_ = locked; }

    // --- ui updates -------------------------------------------------------------------
    void invalidate_ui() { invalidated_ui_ |= UIMask::ALL; }
    void invalidate_context_ui() { invalidated_ui_ |= UIMask::CONTROLLERS | UIMask::SUGGESTIONS | UIMask::LAYOUT; }
    void invalidate_layout() { invalidated_ui_ |= UIMask::LAYOUT; }
    void invalidate_visible_layers() { invalidated_ui_ |= UIMask::LAYERS; }
    void invalidate_canvas() { invalidated_ui_ |= UIMask::REDRAW; }
    void commit_ui_updates();
    void redraw(const std::vector<Key*>& keys, bool invalidate = true);
    void redraw_all();
    void redraw_item(LayoutItem& item);
    void redraw_labels(bool invalidate = true);

    // --- character palettes ---------------------------------------------------
    /// Where the emojione images are; emoji fall back to fonts without them.
    std::filesystem::path emoji_image_dir;
    /// The palette whose scrolled grid is at canvas point p, if any.
    CharacterPalette* palette_at(Point p) const;
    CharacterPalette* palette_for_header_key(const Key* key) const;
    /// The views refit the layout: palettes reposition their keys.
    void on_layout_fitted();

    /// Is Onboard currently or was it just recently sending text?
    bool is_typing() const;

    ButtonController* button_controller(const Key* key) const;
    Key* find_key(std::string_view id) const;
    bool has_input_sequences() const;
    /// Drop all references to keys that are about to be destroyed (popup
    /// keys), releasing keystrokes still held for them.
    void forget_keys(const std::vector<Key*>& keys);

private:
    template <class F>
    void for_each_view(F&& f);
    enum class ModSource { Keyboard, KeySynth };

    void on_layout_loaded();
    void init_button_controllers();
    void init_active_layers();
    void update_visible_layers();

    void do_key_down_action(Key& key, KeyboardView* view, const KeyEvent& ev);
    void do_key_up_action(Key& key, KeyboardView* view, const KeyEvent& ev);
    void send_key_down(Key& key, KeyboardView* view, const KeyEvent& ev);
    void send_key_up(Key& key, KeyboardView* view = nullptr, const KeyEvent& ev = {});
    void send_key_press(Key& key, KeyboardView* view, const KeyEvent& ev);
    void send_key_release(Key& key, KeyboardView* view, const KeyEvent& ev);
    void release_non_sticky_key(Key& key, KeyboardView* view, const KeyEvent& ev);
    bool step_sticky_key(Key& key, const KeyEvent& ev);
    bool maybe_switch_to_first_layer(const Key& key);
    bool can_cycle_modifiers() const;

    void set_temporary_modifiers(uint32_t mod_mask);
    void update_temporary_key_label(Key& key, uint32_t temp_mod_mask);
    void maybe_lock_temporary_modifiers_for_key(const Key& key);
    void lock_temporary_modifiers(ModSource source, uint32_t mod_mask);
    void unlock_temporary_modifiers(ModSource source);
    void unlock_all_temporary_modifiers();
    void do_lock_modifiers(uint32_t mod_mask);
    void do_unlock_modifiers(uint32_t mod_mask);
    void do_unlock_modifier_counts(const std::map<uint32_t, int>& mod_counts);
    bool is_alt_special() const;
    void maybe_send_alt_press_for_key(const Key& key, KeyboardView* view, const KeyEvent& ev);
    void maybe_send_alt_release_for_key(KeyboardView* view, const KeyEvent& ev);
    void maybe_send_alt_press(KeyboardView* view, const KeyEvent& ev);
    void maybe_send_alt_release(KeyboardView* view, const KeyEvent& ev);
    void set_modifier(uint32_t mod_bit, bool active, double draw_delay);
    void queue_pending_modifier_redraw(uint32_t mod_bit, bool active, std::vector<Key*> keys, double delay);
    void ignore_capslock();

    void on_key_pressed(Key& key, KeyboardView* view, bool action);
    void on_key_unpressed(Key& key);
    void lock_visibility();
    void unlock_visibility();
    void unlock_and_apply_visibility();

    // key synthesis on top of VirtKey (TextChangerKeyStroke)
    void press_keycode(int keycode);
    void release_keycode(int keycode);
    void press_keysym(uint32_t keysym);
    void release_keysym(uint32_t keysym);
    void press_unicode(char32_t ch);
    void release_unicode(char32_t ch);
    void lock_mod(uint32_t mask);
    void unlock_mod(uint32_t mask);

    static int mod_index(uint32_t bit);

    Settings& settings_;
    VirtKey* vk_ = nullptr;
    std::map<uint32_t, int> pressed_keysyms_;  // keysym -> keycode sent at press
    std::vector<KeyboardView*> views_;
    std::unique_ptr<LayoutRoot> layout_;
    const ColorScheme* color_scheme_ = nullptr;

    std::array<int, 8> mods_{};                  // pressed keys per modifier bit
    std::array<int, 8> external_mod_changes_{};  // changes from the outside

    std::vector<std::pair<LayerId, LayerId>> active_layer_ids_;  // parent -> active, ordered
    bool layer_locked_ = false;
    Key* last_alt_key_ = nullptr;
    ClickSimulator* click_sim_ = nullptr;
    // after layout_: destroyed first, they refer to its panels
    std::vector<std::unique_ptr<CharacterPalette>> palettes_;
    bool alt_locked_ = false;

    std::vector<Key*> pressed_keys_;
    std::vector<Key*> latched_sticky_keys_;
    std::vector<Key*> locked_sticky_keys_;
    bool non_modifier_released_ = false;
    Key* pressed_key_ = nullptr;

    uint32_t temporary_modifiers_ = 0;
    std::map<ModSource, std::vector<uint32_t>> locked_temporary_modifiers_;
    double last_typing_time_ = 0.0;

    unsigned invalidated_ui_ = 0;
    std::map<uint32_t, std::pair<bool, std::vector<Key*>>> pending_modifier_redraws_;
    Timer pending_modifier_redraws_timer_;
    std::map<Key*, std::unique_ptr<Timer>> unpress_timers_;
    Timer popup_hide_timer_;
    Key* popup_key_ = nullptr;

    bool visibility_locked_ = false;
    std::optional<bool> visibility_requested_;

    std::map<const Key*, std::unique_ptr<ButtonController>> controllers_;
    std::unique_ptr<WordSuggestions> word_suggestions_;
    std::unique_ptr<Scanner> scanner_;  // last: refers to keys, goes first

    friend class ButtonController;
    friend class BCLayer;
};

/// MVC inspired controller for button keys (hide, move, layer switches...).
class ButtonController {
public:
    ButtonController(Keyboard& keyboard, Key& key) : keyboard_(keyboard), key_(key) {}
    virtual ~ButtonController() = default;

    virtual void press(KeyboardView* /*view*/, const KeyEvent& /*ev*/) {}
    virtual void long_press(KeyboardView* /*view*/, int /*button*/) {}
    virtual void release(KeyboardView* /*view*/, const KeyEvent& /*ev*/) {}
    virtual void update() {}
    /// Can't cancel an already started press without consequences?
    virtual bool is_activated_on_press() const { return false; }
    /// Activated by resting the pointer on it (to turn hover click on).
    virtual bool can_dwell() const { return false; }

    Key& key() { return key_; }

protected:
    void set_visible(bool visible);
    void set_sensitive(bool sensitive);
    void set_active(std::optional<bool> active);
    void set_locked(std::optional<bool> locked);

    Keyboard& keyboard_;
    Key& key_;
};

}  // namespace onboard
