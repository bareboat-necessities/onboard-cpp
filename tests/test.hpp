// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Minimal self-registering test framework (no external dependencies).

#pragma once

#include <cmath>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace test {

struct Case {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<Case>& registry()
{
    static std::vector<Case> cases;
    return cases;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

struct Failure {
    std::string message;
};

inline int& failures()
{
    static int n = 0;
    return n;
}

}  // namespace test

#define TEST_CONCAT2(a, b) a##b
#define TEST_CONCAT(a, b) TEST_CONCAT2(a, b)
#define TEST(name)                                                                    \
    static void name();                                                               \
    static test::Registrar TEST_CONCAT(registrar_, name)(#name, &name);              \
    static void name()

#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (!(cond)) {                                                                \
            std::ostringstream os_;                                                   \
            os_ << __FILE__ << ":" << __LINE__ << ": CHECK(" #cond ") failed";        \
            throw test::Failure{os_.str()};                                           \
        }                                                                             \
    } while (0)

#define CHECK_EQ(a, b)                                                                \
    do {                                                                              \
        const auto& va_ = (a);                                                        \
        const auto& vb_ = (b);                                                        \
        if (!(va_ == vb_)) {                                                          \
            std::ostringstream os_;                                                   \
            os_ << __FILE__ << ":" << __LINE__ << ": CHECK_EQ(" #a ", " #b ") failed: " \
                << va_ << " != " << vb_;                                              \
            throw test::Failure{os_.str()};                                           \
        }                                                                             \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                         \
    do {                                                                              \
        const double va_ = (a), vb_ = (b);                                            \
        if (std::abs(va_ - vb_) > (eps)) {                                            \
            std::ostringstream os_;                                                   \
            os_ << __FILE__ << ":" << __LINE__ << ": CHECK_NEAR(" #a ", " #b ") failed: " \
                << va_ << " != " << vb_;                                              \
            throw test::Failure{os_.str()};                                           \
        }                                                                             \
    } while (0)
