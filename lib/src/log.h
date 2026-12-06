#ifndef LOG_H
#define LOG_H

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>

// Timestamped logging, shared by the capture and detection threads.
// Each call writes one whole line while holding the lock, so messages from
// different threads never interleave.
namespace birdeos
{
inline std::string log_timestamp()
{
    using namespace std::chrono;

    const auto now = system_clock::now();
    const std::time_t seconds = system_clock::to_time_t(now);
    const auto millis = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;

    std::tm local{};
    localtime_r(&seconds, &local);

    std::ostringstream out;
    out << std::put_time(&local, "%Y-%m-%d %H:%M:%S") << '.'
        << std::setfill('0') << std::setw(3) << millis;
    return out.str();
}

inline void log(const std::string& message, bool error = false)
{
    // function-local static in an inline function: one mutex for the whole program
    static std::mutex mutex;

    std::ostringstream line;
    line << '[' << log_timestamp() << "] " << message << '\n';

    std::lock_guard<std::mutex> lock(mutex);
    (error ? std::cerr : std::cout) << line.str() << std::flush;
}
}

#endif
