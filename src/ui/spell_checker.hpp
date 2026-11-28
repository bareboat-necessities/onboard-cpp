// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Spell checking through hunspell or aspell in ispell pipe mode ("-a"),
// as Onboard/SpellChecker.py does.

#pragma once

#include "core/word_suggestions.hpp"

#include <sys/types.h>

#include <list>
#include <memory>
#include <string>
#include <utility>

namespace onboard {

class PipeSpellChecker final : public SpellChecker {
public:
    /// backend: "hunspell" or "aspell"
    explicit PipeSpellChecker(std::string backend);
    ~PipeSpellChecker() override;
    PipeSpellChecker(const PipeSpellChecker&) = delete;
    PipeSpellChecker& operator=(const PipeSpellChecker&) = delete;

    bool set_language(const std::string& lang_id) override;
    std::optional<std::vector<std::string>> check(const std::string& word) override;
    const std::string& backend() const { return backend_; }

    /// Parse one result line of the ispell protocol; exposed for tests.
    static std::optional<std::vector<std::string>> parse_result(const std::string& line);

private:
    void stop();
    bool write_line(const std::string& line);
    std::optional<std::string> read_line(int timeout_ms);

    std::string backend_;
    pid_t pid_ = -1;
    int in_fd_ = -1;
    int out_fd_ = -1;
    std::string buffer_;
    std::list<std::pair<std::string, std::optional<std::vector<std::string>>>> cache_;  // most recent first
};

}  // namespace onboard
