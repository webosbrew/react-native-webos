/*
 * When the process started, so that everything after it can be measured against something.
 *
 * A television is not a fast computer, and "how long before a viewer sees anything" is the
 * number that decides whether an app feels like part of the set or like a web page. Guessing
 * at it from the outside - launching and watching - measures the launcher as much as the
 * app, so the app reports it.
 *
 * The clock starts on the first call, which app/main.cpp makes as its first statement.
 */
#pragma once

#include <chrono>

namespace facebook::react::webos {

inline std::chrono::steady_clock::time_point processStart() {
    static const auto start = std::chrono::steady_clock::now();
    return start;
}

// Milliseconds since the process started.
inline double millisecondsSinceStart() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                     processStart())
            .count();
}

}  // namespace facebook::react::webos
