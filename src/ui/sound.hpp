// Copyright © 2013-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Key press sound, port of Onboard's Sound/osk_audio. libcanberra is
// loaded at runtime on first use, so it costs nothing while sound is off
// and isn't a hard dependency.

#pragma once

#include <filesystem>

namespace onboard {

class Sound {
public:
    explicit Sound(std::filesystem::path sound_file) : file_(std::move(sound_file)) {}
    ~Sound();
    Sound(const Sound&) = delete;
    Sound& operator=(const Sound&) = delete;

    void play_key_feedback();

private:
    bool init();

    std::filesystem::path file_;
    bool tried_ = false;
    void* lib_ = nullptr;
    void* ctx_ = nullptr;  // ca_context*
    int (*play_)(void*, unsigned, ...) = nullptr;
    int (*destroy_)(void*) = nullptr;
};

}  // namespace onboard
