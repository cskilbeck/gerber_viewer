//////////////////////////////////////////////////////////////////////

#include <cmath>
#include <limits>
#include <filesystem>
#include <cstring>

#include "gerber_error.h"
#include "gerber_reader.h"

LOG_CONTEXT("line_reader", info);

namespace gerber_lib
{
    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::open(char const *data, size_t size)
    {
        if(data == nullptr) {
            return error_invalid_parameter;
        }
        if(size == 0) {
            return error_empty_file;
        }
        file_data = data;
        file_size = size;
        file_pos = 0;
        line_number = 1;
        filename = std::format("mem:{:p}:{}", static_cast<void const *>(file_data), file_size);
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::open(char const *file_path)
    {
        if(file_path == nullptr) {
            return error_internal_bad_pointer;
        }

        std::filesystem::path fs_path(std::u8string_view(reinterpret_cast<char8_t const *>(file_path), std::strlen(file_path)));

        std::error_code fs_ec;
        if(!std::filesystem::exists(fs_path, fs_ec) || fs_ec) {
            return error_file_not_found;
        }

        if(!std::filesystem::is_regular_file(fs_path, fs_ec) || fs_ec) {
            return error_invalid_file_attributes;
        }

        auto file_bytes = std::filesystem::file_size(fs_path, fs_ec);
        if(fs_ec) {
            return error_cant_open_file;
        }

        if(file_bytes == 0) {
            return error_empty_file;
        }

        std::ifstream in_stream(fs_path, std::ios::binary);

        if(!in_stream.is_open()) {
            std::error_code const ec(errno, std::generic_category());
            LOG_ERROR("Error opening file {}: {}", file_path, ec.message());
            return error_cant_open_file;
        }

        file_buffer.clear();
        file_buffer.reserve(file_bytes);
        file_buffer.assign(std::istreambuf_iterator(in_stream), std::istreambuf_iterator<char>());

        file_data = file_buffer.data();
        file_size = file_buffer.size();

        filename.assign(file_path);
        LOG_VERBOSE("Opened file {}, {} bytes available", filename, file_size);
        file_pos = 0;
        line_number = 1;
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_reader::close()
    {
        file_data = nullptr;
        file_size = 0;
        file_buffer.clear();
    }

    //////////////////////////////////////////////////////////////////////

    bool gerber_reader::eof() const
    {
        return file_pos >= file_size;
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_reader::skip(size_t num_chars)
    {
        for(; num_chars != 0 && !eof(); --num_chars) {
            skip_whitespace();
            if(eof()) {
                break;
            }
            file_pos += 1;
        }
    }

    //////////////////////////////////////////////////////////////////////

    void gerber_reader::rewind(size_t num_chars)
    {
        if(file_pos > file_size) {
            file_pos = file_size;
        }
        for(; num_chars != 0 && file_pos != 0; --num_chars) {
            file_pos -= 1;
            skip_whitespace_reverse();
        }
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::peek(char *c)
    {
        if(c == nullptr) {
            return error_internal_bad_pointer;
        }
        skip_whitespace();
        if(eof()) {
            return error_end_of_file;
        }
        *c = file_data[file_pos];
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::read_char(char *c)
    {
        if(c == nullptr) {
            return error_internal_bad_pointer;
        }
        skip_whitespace();
        if(eof()) {
            return error_end_of_file;
        }
        *c = file_data[file_pos];
        file_pos += 1;
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::read_short(uint32_t *c, int count)
    {
        if(c == nullptr) {
            return error_internal_bad_pointer;
        }
        if(count < 0 || count > 4) {
            return error_internal_bad_argument;
        }
        uint32_t r = 0;
        for(int i = 0; i < count; ++i) {
            char a;
            CHECK(read_char(&a));
            r <<= 8;
            r |= static_cast<uint8_t>(a);
        }
        *c = r;
        return ok;
    }

    //////////////////////////////////////////////////////////////////////
    // skip_whitespace is not locale-aware because neither is the spec

    void gerber_reader::skip_whitespace()
    {
        while(!eof()) {
            char c = file_data[file_pos];
            switch(c) {
            case '\n':
                line_number += 1;
            case ' ':
            case '\r':
            case '\f':
            case '\t':
            case '\v':
                file_pos += 1;
                continue;
            }
            break;
        }
    }

    //////////////////////////////////////////////////////////////////////
    // skip_whitespace_reverse is not locale-aware because neither is the spec

    void gerber_reader::skip_whitespace_reverse()
    {
        while(file_pos != 0) {
            char c = file_data[file_pos];
            switch(c) {
            case '\n':
                line_number -= 1;
            case ' ':
            case '\r':
            case '\f':
            case '\t':
            case '\v':
                file_pos -= 1;
                continue;
            }
            break;
        }
    }

    //////////////////////////////////////////////////////////////////////
    // read_until does NOT skip whitespace...

    gerber_error_code gerber_reader::read_until(std::string *s, char value)
    {
        std::string result;
        while(!eof()) {
            char c = file_data[file_pos];
            if(c == value) {
                if(s != nullptr) {
                    *s = result;
                }
                return ok;
            }
            file_pos += 1;
            result.push_back(c);
        }
        return error_missing_terminator;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::get_int64(int64_t *value, size_t *length)
    {
        if(value == nullptr) {
            return error_internal_bad_pointer;
        }

        size_t len = 0;
        uint64_t mag = 0;

        char c;
        CHECK(peek(&c));
        bool negate = c == '-';

        if(negate || c == '+') {
            file_pos += 1;
        }

        uint64_t const max_mag = negate ? (static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ULL)
                                        : static_cast<uint64_t>(std::numeric_limits<int64_t>::max());

        while(!eof()) {
            c = file_data[file_pos];
            if(c < '0' || c > '9') {
                break;
            }
            uint64_t digit = static_cast<uint64_t>(c - '0');
            if(mag > (max_mag - digit) / 10ULL) {
                LOG_ERROR("Integer overflow at line {}", line_number);
                return error_out_of_range;
            }
            mag = mag * 10ULL + digit;
            file_pos += 1;
            len += 1;
        }
        if(len == 0) {
            LOG_ERROR("Missing int at line {}", line_number);
            return error_missing_integer_value;
        }
        if(negate) {
            *value = (mag == static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) + 1ULL)
                         ? std::numeric_limits<int64_t>::min()
                         : -static_cast<int64_t>(mag);
        } else {
            *value = static_cast<int64_t>(mag);
        }
        if(length != nullptr) {
            *length = len;
        }
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::get_int(int *value, size_t *length)
    {
        if(value == nullptr) {
            return error_internal_bad_pointer;
        }
        int64_t v = 0;
        CHECK(get_int64(&v, length));
        if(v < std::numeric_limits<int>::min() || v > std::numeric_limits<int>::max()) {
            LOG_ERROR("32-bit integer overflow at line {}", line_number);
            return error_out_of_range;
        }
        *value = static_cast<int>(v);
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    gerber_error_code gerber_reader::get_double(double *value, size_t *length)
    {
        if(value == nullptr) {
            return error_internal_bad_pointer;
        }

        // Doesn't handle exponent because it's not supported in the spec

        size_t len = 0;
        double number = 0.0;

        double divide = 1.0;
        bool found_decimal_point{ false };
        size_t num_digits = 0;

        char c;
        CHECK(peek(&c));
        bool negate = c == '-';

        if(negate || c == '+') {
            file_pos += 1;
        }

        while(!eof()) {
            c = file_data[file_pos];
            if(c == '.') {
                if(found_decimal_point) {
                    break;
                }
                found_decimal_point = true;
                file_pos += 1;
                len += 1;
                continue;
            }
            if(c < '0' || c > '9') {
                break;
            }
            num_digits += 1;
            double digit = c - '0';
            if(found_decimal_point) {
                divide /= 10.0;
                number += digit * divide;
            } else {
                number *= 10.0;
                number += digit;
            }
            file_pos += 1;
            len += 1;
        }
        if(num_digits == 0) {
            LOG_ERROR("Missing real number at line {}", line_number);
            return error_missing_real_number_value;
        }
        if(negate) {
            number = -number;
        }
        if(!std::isfinite(number)) {
            LOG_ERROR("Non-finite real number at line {}", line_number);
            return error_out_of_range;
        }
        if(length != nullptr) {
            *length = len;
        }
        *value = number;
        return ok;
    }

    //////////////////////////////////////////////////////////////////////

    std::string_view gerber_reader::read_line()
    {
        size_t start = file_pos;
        while(file_pos < file_size) {
            char c = file_data[file_pos];
            if(c == '\n') {
                size_t len = file_pos - start;
                file_pos += 1;
                line_number += 1;
                // trim trailing \r
                if(len > 0 && file_data[start + len - 1] == '\r') {
                    len -= 1;
                }
                return std::string_view(file_data + start, len);
            }
            file_pos += 1;
        }
        // EOF without newline
        return std::string_view(file_data + start, file_pos - start);
    }

}    // namespace gerber_lib
