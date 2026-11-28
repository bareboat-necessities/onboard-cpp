// Copyright © 2008-2016 Onboard developers (see AUTHORS.onboard)
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Loads .onboard layout files and their SVG key geometry.
// Port of Onboard/LayoutLoaderSVG.py.

#pragma once

#include "keymap.hpp"
#include "layout.hpp"
#include "util.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace onboard {

class LayoutFileError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class PhysicalLayout { Auto, Iso, Ansi };

struct LayoutLoadOptions {
    const Keymap* keymap = nullptr;  // nullptr: keycode keys show "?"
    const Theme* theme = nullptr;
    const ColorScheme* color_scheme = nullptr;
    /// Directories searched for included files (user dir before system dir).
    std::vector<std::filesystem::path> layout_dirs;
    PhysicalLayout physical_layout = PhysicalLayout::Auto;
    /// Label of snippet n, empty if unassigned.
    std::function<std::string(int)> snippet_label;
    /// Hide the word suggestion bar and show the 'nowordlist' alternatives.
    bool word_suggestions = false;
};

/// Supported layout format versions.
inline constexpr Version LAYOUT_FORMAT_LEGACY{1, 0};
inline constexpr Version LAYOUT_FORMAT_LAYOUT_TREE{2, 0};
inline constexpr Version LAYOUT_FORMAT_2_2{2, 2};
inline constexpr Version LAYOUT_FORMAT_3_2{3, 2};

/// Load a layout. Throws LayoutFileError on fatal errors.
std::unique_ptr<LayoutRoot> load_layout(const std::filesystem::path& filename, const LayoutLoadOptions& options);

/// Read id/summary metadata of a layout without loading it.
struct LayoutInfo {
    std::string id;
    std::string summary;
    std::string section;
    std::filesystem::path filename;
};
std::optional<LayoutInfo> read_layout_info(const std::filesystem::path& filename);

/// Show/hide the word suggestion bar ('wordlist' vs 'nowordlist' groups).
void apply_word_suggestion_visibility(LayoutItem& root, bool enable);

/// "ch(fr), us" style matching against the system layout; exposed for tests.
bool layout_string_matches(std::string_view layout_str, const SystemKeyboardLayout& sys);

}  // namespace onboard
