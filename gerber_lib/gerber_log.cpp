//////////////////////////////////////////////////////////////////////

#include <cstdlib>
#include <mutex>

#include "gerber_error.h"

//////////////////////////////////////////////////////////////////////

namespace
{
    using namespace std::chrono;

    steady_clock::time_point const &get_startup_timestamp()
    {
        static steady_clock::time_point const startup{ steady_clock::now() };
        return startup;
    }

    std::mutex &get_log_mutex()
    {
        static std::mutex m;
        return m;
    }

    [[maybe_unused]] constexpr char const *black = "\x1b[30m";
    [[maybe_unused]] constexpr char const *red = "\x1b[31m";
    [[maybe_unused]] constexpr char const *green = "\x1b[32m";
    [[maybe_unused]] constexpr char const *yellow = "\x1b[33m";
    [[maybe_unused]] constexpr char const *blue = "\x1b[34m";
    [[maybe_unused]] constexpr char const *magenta = "\x1b[35m";
    [[maybe_unused]] constexpr char const *cyan = "\x1b[36m";
    [[maybe_unused]] constexpr char const *white = "\x1b[37m";
    [[maybe_unused]] constexpr char const *default_color = "\x1b[39m";

#if defined(LOG_USE_OUTPUT_DEBUG_STRING)
    constexpr char const *reset_color = "";
#else
    constexpr char const *reset_color = "\x1b[0m";
#endif

    constexpr char const *log_level_colors[] = { green, cyan, yellow, magenta, red, red };
    constexpr char const *log_level_names[] = { "D", "V", "I", "W", "E", "F" };

    //////////////////////////////////////////////////////////////////////

    constexpr char const *log_color(gerber_lib::gerber_log_level level)
    {
#if defined(LOG_USE_OUTPUT_DEBUG_STRING)
        return "";
#else
        int l = level;
        if(l < 0 || static_cast<size_t>(l) >= std::size(log_level_colors)) {
            return default_color;
        }
        return log_level_colors[l];
#endif
    }

    //////////////////////////////////////////////////////////////////////

    constexpr char const *log_name(gerber_lib::gerber_log_level level)
    {
        int l = level;
        if(l < 0 || static_cast<size_t>(l) >= std::size(log_level_names)) {
            return "?";
        }
        return log_level_names[l];
    }

}    // namespace

//////////////////////////////////////////////////////////////////////

namespace gerber_lib
{
    std::atomic<gerber_log_emitter_function> log_emitter_function{ nullptr };

    std::atomic<gerber_log_level> log_level{ log_level_error };

    //////////////////////////////////////////////////////////////////////

    void gerber_log(gerber_log_level level, char const *context, char const *fmt, std::format_args const &fmt_args)
    {
        auto now = steady_clock::now();
        auto nanos = duration_cast<nanoseconds>(now - get_startup_timestamp()).count();
        if(nanos < 0) {
            nanos = 0;
        }
        auto micros = nanos / 1000;
        auto micro10 = (nanos / 100) % 10;
        char const *level_name = log_name(level);
        char const *level_color = log_color(level);
        char const *safe_context = (context != nullptr) ? context : "";
        std::string message;
        if(fmt != nullptr) {
            try {
                message = std::vformat(fmt, fmt_args);
            } catch(std::format_error const &e) {
                message = std::string("<format error: ") + e.what() + ">";
            }
        }
        std::string log_message = std::format("{:010d}.{} {}{} {:<12.12s} {}{}", micros, micro10, level_color, level_name, safe_context, reset_color, message);
        if(auto fn = log_emitter_function.load(std::memory_order_acquire); fn != nullptr) {
            std::lock_guard lock(get_log_mutex());
            fn(log_message.c_str());
        }

        if(level == log_level_fatal) {
            SAFE_TRAP();
            std::abort();
        }
    }

}    // namespace gerber_lib
