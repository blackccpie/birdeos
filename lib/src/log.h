#ifndef LOG_H
#define LOG_H

#include <chrono>
#include <ctime>
#include <functional>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>

// Timestamped logging, shared by the capture and detection threads.
// Each call writes one whole line while holding the lock, so messages from
// different threads never interleave. An optional sink mirrors every line to
// the GUI log pane.
namespace birdeos
{
using log_sink = std::function<void(const std::string&)>;

namespace detail
{
// shared by set_log_sink and log: function-local statics in inline functions
// are one instance for the whole program
inline std::mutex& log_mutex()
{
    static std::mutex mutex;
    return mutex;
}

inline log_sink& log_sink_ref()
{
    static log_sink sink;
    return sink;
}
}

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

inline void set_log_sink(log_sink sink)
{
    std::lock_guard<std::mutex> lock(detail::log_mutex());
    detail::log_sink_ref() = std::move(sink);
}

inline void log(const std::string& message, bool error = false)
{
    const std::string line = '[' + log_timestamp() + "] " + message;

    log_sink mirror;
    {
        std::lock_guard<std::mutex> lock(detail::log_mutex());
        (error ? std::cerr : std::cout) << line << '\n' << std::flush;
        mirror = detail::log_sink_ref();
    }

    // called outside the lock: a sink that logs again must not deadlock
    if(mirror)
    {
        mirror(line);
    }
}
}

#endif
