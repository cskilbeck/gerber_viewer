#pragma once

#include <filesystem>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

//////////////////////////////////////////////////////////////////////

extern char const *app_name;
extern char const *settings_filename;
extern char const *app_friendly_name;

//////////////////////////////////////////////////////////////////////

std::filesystem::path config_path(std::string const &application_name, std::string const &filename);

inline std::filesystem::path path_from_utf8(std::string_view utf8)
{
    return std::filesystem::path(std::u8string_view(reinterpret_cast<char8_t const *>(utf8.data()), utf8.size()));
}

inline std::string utf8_from_path(std::filesystem::path const &p)
{
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<char const *>(u8.data()), u8.size());
}

// ImGui helpers
bool IconCheckbox(const char *label, bool *v, const char *icon_on, const char *icon_off);
bool IconCheckboxTristate(const char *label, int *v, const char *icon_on, const char *icon_off, const char *icon_mixed);
bool IconButton(const char *label, const char *icon);
void RightAlignButtons(const std::vector<const char *> &labels);
int MsgBox(char const *banner, char const *text, char const *yes_text = "Yes", char const *no_text = "No");

inline double get_time()
{
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
