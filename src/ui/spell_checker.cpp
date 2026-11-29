// Copyright © 2012-2017 marmuta <marmvta@gmail.com>
// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "spell_checker.hpp"

#include "core/log.hpp"
#include "core/util.hpp"

#include <glib.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <vector>

namespace onboard {

namespace {
constexpr std::string_view LOG = "SpellChecker";
constexpr std::size_t CACHE_SIZE = 64;
}  // namespace

PipeSpellChecker::PipeSpellChecker(std::string backend) : backend_(std::move(backend)) {}

PipeSpellChecker::~PipeSpellChecker() { stop(); }

void PipeSpellChecker::stop()
{
    if (in_fd_ >= 0)
        close(in_fd_);
    if (out_fd_ >= 0)
        close(out_fd_);
    in_fd_ = out_fd_ = -1;
    if (pid_ > 0) {
        // Don't hang on a child that won't quit: give it a moment, then
        // kill it and reap it whenever it's gone.
        const pid_t pid = pid_;
        auto reaped = [pid](int ms) {
            for (int waited = 0;; waited += 10) {
                const pid_t r = waitpid(pid, nullptr, WNOHANG);
                if (r == pid || (r < 0 && errno != EINTR))
                    return true;
                if (waited >= ms)
                    return false;
                g_usleep(10000);
            }
        };
        kill(pid, SIGTERM);
        if (!reaped(200)) {
            kill(pid, SIGKILL);
            if (!reaped(50))
                g_child_watch_add(pid, [](GPid p, gint, gpointer) { g_spawn_close_pid(p); }, nullptr);
        }
    }
    pid_ = -1;
    buffer_.clear();
    cache_.clear();
}

bool PipeSpellChecker::set_language(const std::string& lang_id)
{
    stop();
    gchar* program = g_find_program_in_path(backend_.c_str());
    if (!program) {
        OB_INFO(LOG, backend_, " not found, no spelling suggestions");
        return false;
    }
    std::vector<std::string> args{program, "-a"};
    if (backend_ == "aspell") {
        args.insert(args.end(), {"--encoding=utf-8", "-l", lang_id});
    }
    else {
        args.insert(args.end(), {"-i", "UTF-8", "-d", lang_id});
    }
    g_free(program);
    std::vector<gchar*> argv;
    for (auto& a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);

    GError* error = nullptr;
    GPid pid = 0;
    const auto flags = static_cast<GSpawnFlags>(G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDERR_TO_DEV_NULL);
    if (!g_spawn_async_with_pipes(nullptr, argv.data(), nullptr, flags, nullptr, nullptr, &pid, &in_fd_, &out_fd_,
                                  nullptr, &error)) {
        OB_WARN(LOG, "failed to start ", backend_, ": ", error ? error->message : "?");
        if (error)
            g_error_free(error);
        in_fd_ = out_fd_ = -1;
        return false;
    }
    pid_ = pid;
    // the banner, "@(#) International Ispell Version ..."
    const auto banner = read_line(2000);
    if (!banner || !banner->starts_with("@(#)")) {
        OB_INFO(LOG, backend_, " has no dictionary for ", lang_id);
        stop();
        return false;
    }
    write_line("!");  // terse mode: nothing for correct words... except a blank line
    OB_INFO(LOG, "spell checking with ", backend_, " (", lang_id, ")");
    return true;
}

bool PipeSpellChecker::write_line(const std::string& line)
{
    if (in_fd_ < 0)
        return false;
    const std::string data = line + "\n";
    std::size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = write(in_fd_, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            stop();
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

std::optional<std::string> PipeSpellChecker::read_line(int timeout_ms)
{
    while (out_fd_ >= 0) {
        const auto nl = buffer_.find('\n');
        if (nl != std::string::npos) {
            std::string line = buffer_.substr(0, nl);
            buffer_.erase(0, nl + 1);
            return line;
        }
        pollfd pfd{out_fd_, POLLIN, 0};
        const int r = poll(&pfd, 1, timeout_ms);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0) {
            OB_WARN(LOG, backend_, " doesn't respond, stopping it");
            stop();
            return std::nullopt;
        }
        char buf[4096];
        const ssize_t n = read(out_fd_, buf, sizeof(buf));
        if (n <= 0) {
            stop();
            return std::nullopt;
        }
        buffer_.append(buf, static_cast<std::size_t>(n));
    }
    return std::nullopt;
}

std::optional<std::vector<std::string>> PipeSpellChecker::parse_result(const std::string& line)
{
    // "& word count offset: s1, s2" misspelled with suggestions,
    // "# word offset" misspelled without, anything else: correct
    if (line.starts_with("&")) {
        const auto colon = line.find(':');
        std::vector<std::string> out;
        if (colon != std::string::npos)
            for (const auto& s : split(line.substr(colon + 1), ','))
                if (auto t = trim(s); !t.empty())
                    out.emplace_back(t);
        return out;
    }
    if (line.starts_with("#"))
        return std::vector<std::string>{};
    return std::nullopt;
}

std::optional<std::vector<std::string>> PipeSpellChecker::check(const std::string& word)
{
    if (word.empty() || in_fd_ < 0)
        return std::nullopt;
    for (auto it = cache_.begin(); it != cache_.end(); ++it)
        if (it->first == word) {
            cache_.splice(cache_.begin(), cache_, it);
            return cache_.front().second;
        }
    // "^" keeps the word from being taken as a command
    if (!write_line("^" + word))
        return std::nullopt;
    std::optional<std::vector<std::string>> result;
    while (auto line = read_line(1000)) {
        if (line->empty())
            break;  // end of the results for this line
        if (auto r = parse_result(*line); r && !result)
            result = std::move(r);
    }
    cache_.emplace_front(word, result);
    if (cache_.size() > CACHE_SIZE)
        cache_.pop_back();
    return result;
}

}  // namespace onboard
