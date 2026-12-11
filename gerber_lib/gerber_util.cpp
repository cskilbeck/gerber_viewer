#include <gerber_util.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <charconv>

namespace gerber_util
{
    //////////////////////////////////////////////////////////////////////

    std::string to_lowercase(std::string_view s)
    {
        std::string result;
        result.reserve(s.size());
        for(char c : s) {
            result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        return result;
    }

    //////////////////////////////////////////////////////////////////////

    std::expected<double, ParseError> double_from_string_view(std::string_view sv)
    {
        double value{};

        auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);

        if(ec == std::errc::invalid_argument) {
            return std::unexpected(ParseError::InvalidInput);
        }
        if(ec == std::errc::result_out_of_range) {
            return std::unexpected(ParseError::OutOfRange);
        }
        if(ptr != sv.data() + sv.size() || !std::isfinite(value)) {
            return std::unexpected(ParseError::InvalidInput);
        }
        return value;
    }
}    // namespace gerber_util
