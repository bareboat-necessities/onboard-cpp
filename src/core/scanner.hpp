// Copyright © 2012-2014 Onboard developers (Gerd Kohlberger)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Switch access: the keyboard highlights groups of keys one after another
// and a switch selects. Port of Onboard/Scanner.py; methods and terms after
// Colven, Judge 2006: "Switch access to technology", and GOK.

#pragma once

#include "geometry.hpp"
#include "timer.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace onboard {

class Key;
class Keyboard;

enum class ScanAction { Step = 0, Left, Right, Up, Down, Activate, StepStart, StepStop, Unhandled };
enum class ScanMode { Autoscan = 0, Overscan, Stepscan, Directed };

ScanMode scan_mode_from_string(const std::string& s);
const char* to_string(ScanMode mode);
/// Actions a mode understands, for the device mapping.
std::vector<ScanAction> supported_scan_actions(ScanMode mode);

/// Organizes keys into a hierarchy of chunks and moves through them.
class Chunker {
public:
    enum class Kind { Flat, Group, Grid };
    struct Node {
        Key* key = nullptr;  // leaf
        std::vector<Node> children;
        bool is_list() const { return key == nullptr; }
    };

    explicit Chunker(Kind kind) : kind_(kind) {}
    /// keys: visible, scannable keys of the active layer
    void chunk(std::vector<Key*> keys);

    const Node& current() const;
    std::vector<Key*> highlight(bool hl);
    std::vector<Key*> highlight_all(bool hl);
    void next();
    void previous();
    bool can_ascend() const { return !path_.empty(); }
    bool ascend();
    bool can_descend() const { return current().is_list(); }
    bool descend();  // skips levels with only one element
    void up();       // grid: neighbor above
    void down();
    Key* key() const;
    void reset();
    bool is_reset() const { return index_ == 0 && cycles == 0 && path_.empty(); }
    bool empty() const { return root_.children.empty(); }

    int cycles = 0;  // times the current level has been scanned

private:
    const Node& level() const;
    void select_neighbor(bool above);

    Kind kind_;
    Node root_;
    int index_ = 0;
    int length_ = 0;
    std::vector<std::pair<int, int>> path_;  // (index, length) of the levels above
};

class Scanner {
public:
    explicit Scanner(Keyboard& keyboard);
    ~Scanner();
    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    /// Mode or settings changed.
    void apply_settings();
    /// The visible keys changed (layer switch, layout, suggestions).
    void update_layer();
    /// The layout is going away: drop all references to its keys.
    void forget_keys();

    /// Switch events: buttons of the pointer (device "Default") or of a
    /// switch device, keys of a switch device (X keycodes).
    void handle_button(int button, bool pressed);
    void handle_key(int keycode, bool pressed);
    void handle_action(ScanAction action);

    ScanMode mode() const { return mode_; }
    bool user_scan() const { return user_scan_; }
    Chunker* chunker() { return chunker_.get(); }

    static constexpr double ACTIVATION_FLASH_INTERVAL = 0.1;
    static constexpr int ACTIVATION_FLASH_COUNT = 4;

private:
    ScanAction map_action(int detail, bool pressed, bool is_key) const;
    void do_action(ScanAction action);
    bool scan();
    void start(double interval);
    void stop() { timer_.stop(); }
    bool running() const { return timer_.is_running(); }
    void init_position();
    /// Sends the key; the chunker may be replaced afterwards, so callers
    /// finish with the old one first.
    void activate(Key* key);
    void restore_highlight();
    void reset();
    void redraw(const std::vector<Key*>& keys);
    int max_cycles() const;
    ScanAction alternate(ScanAction action) const;

    Keyboard& keyboard_;
    ScanMode mode_ = ScanMode::Autoscan;
    bool user_scan_ = false;
    std::unique_ptr<Chunker> chunker_;
    std::vector<std::pair<Key*, Rect>> keys_;  // what was chunked, where
    Timer timer_;
    Timer activation_timer_;
    int flash_ = 0;
    // user scan: released on a group, the next press enters it
    bool paused_ = false;
    // overscan
    int step_ = -1;
    bool fast_ = true;
    // stepscan
    bool swapped_ = false;
};

}  // namespace onboard
