// Copyright © 2012-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace onboard {

/// Alternative characters for a key label (e.g. "e" -> é è ê ...), or nullptr.
const std::vector<std::string>* find_canonical_equivalents(std::string_view ch);

}  // namespace onboard
