// Copyright © 2012-2014 Onboard developers (Gerd Kohlberger)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scanner.hpp"

#include "config.hpp"
#include "keyboard.hpp"
#include "layout.hpp"
#include "log.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace onboard {

namespace {

constexpr std::string_view LOG = "Scanner";

int scan_priority(const LayoutItem& item)
{
    for (const LayoutItem* i = &item; i; i = i->parent())
        if (i->scan_priority)
            return *i->scan_priority;
    return 0;
}

bool path_scannable(const LayoutItem& item)
{
    for (const LayoutItem* i = &item; i; i = i->parent())
        if (!i->scannable)
            return false;
    return true;
}


}  // namespace

ScanMode scan_mode_from_string(const std::string& s)
{
    if (s == "Overscan" || s == "1")
        return ScanMode::Overscan;
    if (s == "Stepscan" || s == "2")
        return ScanMode::Stepscan;
    if (s == "Directed" || s == "3")
        return ScanMode::Directed;
    return ScanMode::Autoscan;
}

const char* to_string(ScanMode mode)
{
    switch (mode) {
    case ScanMode::Overscan: return "Overscan";
    case ScanMode::Stepscan: return "Stepscan";
    case ScanMode::Directed: return "Directed";
    default: return "Autoscan";
    }
}

std::vector<ScanAction> supported_scan_actions(ScanMode mode)
{
    switch (mode) {
    case ScanMode::Stepscan: return {ScanAction::Step, ScanAction::Activate};
    case ScanMode::Directed:
        return {ScanAction::Left, ScanAction::Right, ScanAction::Up, ScanAction::Down, ScanAction::Activate};
    default: return {ScanAction::Step};
    }
}

// ---------------------------------------------------------------------------
// Chunker

namespace {

/// Keys in rows, top to bottom, each row left to right. Keys belong to a
/// row when their vertical centers are close: rects of a row differ by
/// fractions of a pixel on screen (Onboard compared rounded rects).
std::vector<std::vector<Key*>> rows_of(std::vector<Key*> keys)
{
    auto center_y = [](const Key* k) {
        const Rect r = k->canvas_border_rect();
        return r.y + r.h / 2;
    };
    std::stable_sort(keys.begin(), keys.end(), [&](const Key* a, const Key* b) { return center_y(a) < center_y(b); });
    std::vector<std::vector<Key*>> rows;
    double row_y = 0.0, row_h = 0.0;
    for (Key* k : keys) {
        const double y = center_y(k), h = k->canvas_border_rect().h;
        if (rows.empty() || std::abs(y - row_y) > 0.5 * std::min(row_h, h)) {
            rows.emplace_back();
            row_y = y;
            row_h = h;
        }
        rows.back().push_back(k);
    }
    for (auto& row : rows)
        std::stable_sort(row.begin(), row.end(), [](const Key* a, const Key* b) {
            return a->canvas_border_rect().x < b->canvas_border_rect().x;
        });
    return rows;
}

Chunker::Node leaf(Key* key)
{
    Chunker::Node n;
    n.key = key;
    return n;
}

}  // namespace

void Chunker::chunk(std::vector<Key*> keys)
{
    root_ = Node{};
    if (kind_ == Kind::Group) {
        // groups of scan priorities, rows of keys
        std::stable_sort(keys.begin(), keys.end(),
                         [](const Key* a, const Key* b) { return scan_priority(*a) < scan_priority(*b); });
        std::vector<Node> groups;
        for (std::size_t i = 0; i < keys.size();) {
            const int p = scan_priority(*keys[i]);
            std::size_t j = i;
            while (j < keys.size() && scan_priority(*keys[j]) == p)
                ++j;
            Node group;
            for (auto& row : rows_of(std::vector<Key*>(keys.begin() + static_cast<long>(i),
                                                       keys.begin() + static_cast<long>(j)))) {
                Node r;
                for (Key* k : row)
                    r.children.push_back(leaf(k));
                group.children.push_back(std::move(r));
            }
            groups.push_back(std::move(group));
            i = j;
        }
        if (groups.size() == 1)
            root_ = std::move(groups.front());
        else
            root_.children = std::move(groups);
    }
    else {
        const auto rows = rows_of(std::move(keys));
        for (const auto& row : rows) {
            if (kind_ == Kind::Grid) {
                Node r;
                for (Key* k : row)
                    r.children.push_back(leaf(k));
                root_.children.push_back(std::move(r));
            }
            else {
                for (Key* k : row)
                    root_.children.push_back(leaf(k));
            }
        }
    }
    reset();
}

const Chunker::Node& Chunker::level() const
{
    const Node* n = &root_;
    for (const auto& [index, length] : path_)
        n = &n->children[static_cast<std::size_t>(index)];
    return *n;
}

const Chunker::Node& Chunker::current() const
{
    static const Node empty_node;
    const Node& l = level();
    if (index_ < 0 || static_cast<std::size_t>(index_) >= l.children.size())
        return empty_node;
    return l.children[static_cast<std::size_t>(index_)];
}

namespace {
void highlight_rec(const Chunker::Node& n, bool hl, std::vector<Key*>& keys)
{
    if (n.key) {
        if (n.key->scanned != hl) {
            n.key->scanned = hl;
            keys.push_back(n.key);
        }
        return;
    }
    for (const auto& c : n.children)
        highlight_rec(c, hl, keys);
}
}  // namespace

std::vector<Key*> Chunker::highlight(bool hl)
{
    std::vector<Key*> keys;
    if (!empty())
        highlight_rec(current(), hl, keys);
    return keys;
}

std::vector<Key*> Chunker::highlight_all(bool hl)
{
    std::vector<Key*> keys;
    highlight_rec(root_, hl, keys);
    return keys;
}

void Chunker::next()
{
    if (length_ <= 0)
        return;
    const int n = (index_ + 1) % length_;
    if (n <= index_)  // wrapped, also on a level of one
        ++cycles;
    index_ = n;
}

void Chunker::previous()
{
    if (length_ <= 0)
        return;
    const int p = (index_ - 1 + length_) % length_;
    if (p >= index_)
        ++cycles;
    index_ = p;
}

bool Chunker::ascend()
{
    if (!can_ascend())
        return false;
    std::tie(index_, length_) = path_.back();
    path_.pop_back();
    cycles = 0;
    return true;
}

bool Chunker::descend()
{
    if (empty())
        return false;
    const Node* obj = &current();
    while (obj->is_list() && !obj->children.empty()) {
        path_.emplace_back(index_, length_);
        index_ = 0;
        length_ = static_cast<int>(obj->children.size());
        cycles = 0;
        if (length_ == 1) {
            obj = &obj->children.front();
            continue;
        }
        return true;
    }
    return false;
}

void Chunker::select_neighbor(bool above)
{
    const Key* k = key();
    if (!k || !can_ascend())
        return;
    const Rect kr = k->canvas_border_rect();
    const double kx = kr.x + kr.w / 2;
    ascend();
    if (above)
        previous();
    else
        next();
    int neighbor = 0;
    double min_dx = std::numeric_limits<double>::max();
    const Node& row = current();
    for (std::size_t i = 0; i < row.children.size(); ++i) {
        if (!row.children[i].key)
            continue;
        const Rect r = row.children[i].key->canvas_border_rect();
        const double dx = std::abs(kx - (r.x + r.w / 2));
        if (dx < min_dx) {
            min_dx = dx;
            neighbor = static_cast<int>(i);
        }
    }
    descend();
    index_ = std::min(neighbor, std::max(0, length_ - 1));
}

void Chunker::up() { select_neighbor(true); }
void Chunker::down() { select_neighbor(false); }

Key* Chunker::key() const
{
    if (empty())
        return nullptr;
    return current().key;
}

void Chunker::reset()
{
    cycles = 0;
    index_ = 0;
    length_ = static_cast<int>(root_.children.size());
    path_.clear();
}

// ---------------------------------------------------------------------------
// Scanner

Scanner::Scanner(Keyboard& keyboard) : keyboard_(keyboard) { apply_settings(); }

Scanner::~Scanner()
{
    activation_timer_.stop();
    reset();
}

void Scanner::apply_settings()
{
    const Settings& s = keyboard_.settings();
    const ScanMode mode = scan_mode_from_string(s.scanner_mode);
    if (chunker_ && mode == mode_ && s.scanner_user_scan == user_scan_)
        return;
    reset();
    chunker_.reset();
    keys_.clear();
    mode_ = mode;
    user_scan_ = s.scanner_user_scan;
    update_layer();
}

void Scanner::update_layer()
{
    if (activation_timer_.is_running())
        return;  // the activation updates afterwards
    std::vector<Key*> keys;
    std::vector<std::pair<Key*, Rect>> placed;
    if (LayoutRoot* layout = keyboard_.layout())
        for (Key* k : layout->item().keys())
            if (k->is_path_visible() && k->sensitive && path_scannable(*k) && !k->canvas_border_rect().is_empty()) {
                keys.push_back(k);
                placed.emplace_back(k, k->canvas_border_rect());
            }
    if (chunker_ && placed == keys_)
        return;  // nothing changed: keep scanning where we are
    reset();
    keys_ = std::move(placed);
    const Chunker::Kind kind = mode_ == ScanMode::Overscan   ? Chunker::Kind::Flat
                               : mode_ == ScanMode::Directed ? Chunker::Kind::Grid
                                                             : Chunker::Kind::Group;
    chunker_ = std::make_unique<Chunker>(kind);
    if (log_level() >= LogLevel::Debug)
        for (const Key* k : keys) {
            const Rect r = k->canvas_border_rect();
            OB_DEBUG(LOG, "scannable ", k->theme_id, " ", r.x, ",", r.y, " ", r.w, "x", r.h, " priority ",
                     scan_priority(*k));
        }
    chunker_->chunk(std::move(keys));
    init_position();
}

void Scanner::forget_keys()
{
    stop();
    activation_timer_.stop();
    chunker_.reset();
    keys_.clear();
}

void Scanner::redraw(const std::vector<Key*>& keys)
{
    if (!keys.empty())
        keyboard_.redraw(keys);
}

int Scanner::max_cycles() const { return std::max(1, keyboard_.settings().scanner_cycles); }

void Scanner::start(double interval)
{
    timer_.start(std::max(0.01, interval), [this] { return scan(); });
}

void Scanner::reset()
{
    stop();
    paused_ = false;
    if (chunker_)
        redraw(chunker_->highlight_all(false));
}

void Scanner::init_position()
{
    if (!chunker_)
        return;
    switch (mode_) {
    case ScanMode::Stepscan:
        chunker_->reset();
        redraw(chunker_->highlight(true));
        break;
    case ScanMode::Directed:
        chunker_->descend();
        redraw(chunker_->highlight(true));
        break;
    default:
        break;
    }
}

void Scanner::activate(Key* key)
{
    if (!key)
        return;
    paused_ = false;
    auto fire = [this, key] {
        key->scanned = false;
        const KeyEvent ev{1, EventType::Click, false};
        keyboard_.key_down(key, nullptr, ev);
        keyboard_.key_up(key, nullptr, ev);
        update_layer();  // keys may have changed (layers, suggestions)
        restore_highlight();
    };
    if (keyboard_.settings().scanner_feedback_flash) {
        flash_ = ACTIVATION_FLASH_COUNT;
        activation_timer_.start(ACTIVATION_FLASH_INTERVAL, [this, key, fire] {
            if (flash_ > 0) {
                key->scanned = !key->scanned;
                --flash_;
                redraw({key});
                return true;
            }
            activation_timer_.stop();  // update_layer() checks it
            fire();
            return false;
        });
    }
    else {
        fire();
    }
}

void Scanner::restore_highlight()
{
    // The modes that always show a position show it again after the flash.
    if (chunker_ && !chunker_->empty() && (mode_ == ScanMode::Stepscan || mode_ == ScanMode::Directed))
        redraw(chunker_->highlight(true));
}

ScanAction Scanner::map_action(int detail, bool pressed, bool is_key) const
{
    const Settings& s = keyboard_.settings();
    const auto& map = is_key ? s.scanner_device_key_map : s.scanner_device_button_map;
    const auto it = map.find(detail);
    if (it == map.end())
        return ScanAction::Unhandled;
    // Only bindings of actions this mode has count; the dialog hides the others.
    const auto supported = supported_scan_actions(mode_);
    const auto bound = static_cast<ScanAction>(it->second);
    if (std::find(supported.begin(), supported.end(), bound) == supported.end())
        return ScanAction::Unhandled;
    switch (mode_) {
    case ScanMode::Autoscan:
        if (user_scan_)
            return pressed ? ScanAction::StepStart : ScanAction::StepStop;
        return pressed ? ScanAction::Step : ScanAction::Unhandled;
    case ScanMode::Overscan:
        return pressed ? ScanAction::Step : ScanAction::Unhandled;
    default:
        return pressed ? bound : ScanAction::Unhandled;
    }
}

void Scanner::handle_button(int button, bool pressed)
{
    if (activation_timer_.is_running())
        return;
    const ScanAction a = map_action(button, pressed, false);
    if (a != ScanAction::Unhandled)
        do_action(a);
}

void Scanner::handle_key(int keycode, bool pressed)
{
    if (activation_timer_.is_running())
        return;
    const ScanAction a = map_action(keycode, pressed, true);
    if (a != ScanAction::Unhandled)
        do_action(a);
}

void Scanner::handle_action(ScanAction action)
{
    if (!activation_timer_.is_running())
        do_action(action);
}

ScanAction Scanner::alternate(ScanAction action) const
{
    if (keyboard_.settings().scanner_alternate && swapped_)
        return action == ScanAction::Step ? ScanAction::Activate : ScanAction::Step;
    return action;
}

void Scanner::do_action(ScanAction action)
{
    if (!chunker_ || chunker_->empty())
        return;
    const Settings& s = keyboard_.settings();
    // Activation may replace the chunker: every branch is done with it
    // before activate().
    Chunker& c = *chunker_;
    switch (mode_) {
    case ScanMode::Autoscan:
        if (user_scan_) {  // the scanner moves only while the switch is down
            if (action == ScanAction::StepStart) {
                if (paused_) {  // every press but the first of a scan
                    redraw(c.highlight(false));
                    c.descend();
                }
                paused_ = false;
                redraw(c.highlight(true));
                start(s.scanner_interval);
            }
            else if (action == ScanAction::StepStop) {
                stop();
                if (!c.can_descend()) {
                    redraw(c.highlight(false));
                    Key* key = c.key();
                    c.reset();
                    activate(key);
                }
                else {
                    paused_ = true;
                }
            }
            break;
        }
        if (!running()) {
            redraw(c.highlight(true));
            start(s.scanner_interval);
        }
        else {
            stop();
            redraw(c.highlight(false));
            if (c.descend()) {
                redraw(c.highlight(true));
                start(s.scanner_interval);
            }
            else {
                Key* key = c.key();
                c.reset();
                activate(key);
            }
        }
        break;

    case ScanMode::Overscan:  // fast forward, slow backtracking
        if (!running()) {
            fast_ = true;
            step_ = -1;
            redraw(c.highlight(true));
            start(s.scanner_interval_fast);
        }
        else if (step_ >= 0) {
            stop();
            redraw(c.highlight(false));
            Key* key = c.key();
            c.reset();
            activate(key);
        }
        else {
            step_ = s.scanner_backtrack;
            fast_ = false;
            c.cycles = 0;
            start(s.scanner_interval);
        }
        break;

    case ScanMode::Stepscan:
        if (action == alternate(ScanAction::Step)) {
            redraw(c.highlight(false));
            c.next();
            if (c.cycles >= max_cycles())
                init_position();
            else
                redraw(c.highlight(true));
        }
        else {
            // Onboard swaps the switches on every press of Activate, also
            // when it enters a group: the user alternates between them.
            redraw(c.highlight(false));
            swapped_ = !swapped_;
            if (c.descend())
                redraw(c.highlight(true));
            else
                activate(c.key());
        }
        break;

    case ScanMode::Directed: {
        std::vector<Key*> keys = c.highlight(false);
        switch (action) {
        case ScanAction::Left: c.previous(); break;
        case ScanAction::Right: c.next(); break;
        case ScanAction::Up: c.up(); break;
        case ScanAction::Down: c.down(); break;
        case ScanAction::Activate:
            redraw(keys);
            activate(c.key());  // highlights again when it is done
            return;
        default: break;
        }
        for (Key* k : c.highlight(true))
            keys.push_back(k);
        redraw(keys);
        break;
    }
    }
}

bool Scanner::scan()
{
    if (!chunker_)
        return false;
    Chunker& c = *chunker_;
    redraw(c.highlight(false));
    if (mode_ == ScanMode::Overscan) {
        if (step_ > 0) {
            c.previous();
            --step_;
            redraw(c.highlight(true));
            return true;
        }
        c.next();
        if (c.cycles >= max_cycles()) {
            c.reset();
            return false;
        }
        redraw(c.highlight(true));
        if (!fast_) {
            stop();
            do_action(ScanAction::Step);  // no selection while backtracking: fast forward again
            return false;
        }
        return true;
    }
    c.next();
    if (c.cycles >= max_cycles()) {
        c.reset();
        return false;
    }
    redraw(c.highlight(true));
    return true;
}

}  // namespace onboard
