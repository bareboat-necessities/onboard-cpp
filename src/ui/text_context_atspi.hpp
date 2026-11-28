// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Text around the caret of the focused entry, read with AT-SPI. Port of the
// parts of Onboard/AtspiTextContext.py and DomainGenericText that word
// suggestions need.

#pragma once

#include "core/word_suggestions.hpp"

#include <memory>

namespace onboard {

/// nullptr if AT-SPI isn't available in this build or session.
std::unique_ptr<TextContext> create_atspi_text_context();

}  // namespace onboard
