// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tiny leveled logger. Avoids <format> so it builds with GCC 12 (Debian 12).

#pragma once

#include <iostream>
#include <sstream>
#include <string_view>

namespace onboard {

enum class LogLevel { Error = 0, Warning = 1, Info = 2, Debug = 3 };

LogLevel log_level();
void set_log_level(LogLevel level);
bool parse_log_level(std::string_view name, LogLevel& out);
void write_log_line(LogLevel level, std::string_view domain, const std::string& message);

template <typename... Args>
void log_message(LogLevel level, std::string_view domain, Args&&... args)
{
    if (level > log_level())
        return;
    std::ostringstream os;
    (os << ... << std::forward<Args>(args));
    write_log_line(level, domain, os.str());
}

}  // namespace onboard

#define OB_LOG(level, domain, ...) ::onboard::log_message(::onboard::LogLevel::level, domain, __VA_ARGS__)
#define OB_ERROR(domain, ...) OB_LOG(Error, domain, __VA_ARGS__)
#define OB_WARN(domain, ...) OB_LOG(Warning, domain, __VA_ARGS__)
#define OB_INFO(domain, ...) OB_LOG(Info, domain, __VA_ARGS__)
#define OB_DEBUG(domain, ...) OB_LOG(Debug, domain, __VA_ARGS__)
