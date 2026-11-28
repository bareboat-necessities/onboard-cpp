// Copyright © 2013-2016 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sound.hpp"

#include "core/log.hpp"

#include <dlfcn.h>

namespace onboard {

namespace {
constexpr std::string_view LOG = "Sound";
constexpr const char* EVENT_ID = "onboard-key-feedback";
}  // namespace

Sound::~Sound()
{
    if (ctx_ && destroy_)
        destroy_(ctx_);
    if (lib_)
        dlclose(lib_);
}

bool Sound::init()
{
    tried_ = true;
    lib_ = dlopen("libcanberra.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib_) {
        OB_WARN(LOG, "libcanberra not available, no key sounds (install libcanberra0)");
        return false;
    }
    auto create = reinterpret_cast<int (*)(void**)>(dlsym(lib_, "ca_context_create"));
    auto change_props = reinterpret_cast<int (*)(void*, ...)>(dlsym(lib_, "ca_context_change_props"));
    auto cache = reinterpret_cast<int (*)(void*, ...)>(dlsym(lib_, "ca_context_cache"));
    play_ = reinterpret_cast<int (*)(void*, unsigned, ...)>(dlsym(lib_, "ca_context_play"));
    destroy_ = reinterpret_cast<int (*)(void*)>(dlsym(lib_, "ca_context_destroy"));
    if (!create || !change_props || !play_ || !destroy_ || create(&ctx_) != 0 || !ctx_) {
        OB_WARN(LOG, "libcanberra initialization failed");
        ctx_ = nullptr;
        return false;
    }
    change_props(ctx_, "application.name", "Onboard", "application.id", "org.onboard.Onboard",
                 "application.icon_name", "onboard-cpp", nullptr);
    if (cache)  // keep the sample around for low latency
        cache(ctx_, "event.id", EVENT_ID, "media.filename", file_.c_str(), nullptr);
    return true;
}

void Sound::play_key_feedback()
{
    if (!tried_)
        init();
    if (!ctx_)
        return;
    // Our own copy of Onboard's sound, so we don't need its sound theme file.
    play_(ctx_, 0, "event.id", EVENT_ID, "media.filename", file_.c_str(), "canberra.cache-control", "permanent",
          nullptr);
}

}  // namespace onboard
