// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "log.hpp"

#include <atomic>
#include <mutex>

namespace onboard {

namespace {
std::atomic<LogLevel> g_level{LogLevel::Warning};
std::mutex g_mutex;
}  // namespace

LogLevel log_level() { return g_level.load(std::memory_order_relaxed); }

void set_log_level(LogLevel level) { g_level.store(level, std::memory_order_relaxed); }

bool parse_log_level(std::string_view name, LogLevel& out)
{
    if (name == "error")
        out = LogLevel::Error;
    else if (name == "warning" || name == "warn")
        out = LogLevel::Warning;
    else if (name == "info")
        out = LogLevel::Info;
    else if (name == "debug" || name == "all")
        out = LogLevel::Debug;
    else
        return false;
    return true;
}

void write_log_line(LogLevel level, std::string_view domain, const std::string& message)
{
    static constexpr std::string_view names[] = {"ERROR", "WARNING", "INFO", "DEBUG"};
    std::lock_guard lock(g_mutex);
    std::cerr << names[static_cast<int>(level)] << " " << domain << ": " << message << '\n';
}

}  // namespace onboard
