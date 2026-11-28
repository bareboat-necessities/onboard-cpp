// Copyright © 2026 onboard-cpp contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "test.hpp"

#include <cstring>

int main(int argc, char** argv)
{
    int run = 0;
    for (const auto& c : test::registry()) {
        if (argc > 1 && std::strstr(c.name, argv[1]) == nullptr)
            continue;
        ++run;
        // flushed, so a crashing test is identifiable in CI logs
        std::cout << "[ RUN] " << c.name << std::endl;
        try {
            c.fn();
            std::cout << "[ OK ] " << c.name << "\n";
        }
        catch (const test::Failure& f) {
            ++test::failures();
            std::cout << "[FAIL] " << c.name << "\n       " << f.message << "\n";
        }
        catch (const std::exception& ex) {
            ++test::failures();
            std::cout << "[FAIL] " << c.name << "\n       exception: " << ex.what() << "\n";
        }
    }
    std::cout << run - test::failures() << "/" << run << " tests passed\n";
    return test::failures() ? 1 : 0;
}
