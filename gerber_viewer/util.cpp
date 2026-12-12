#define _CRT_SECURE_NO_WARNINGS

#include <algorithm>
#include <filesystem>
#include <string>
#include <optional>
#include <vector>

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"
#include "imgui_internal.h"

#include "util.h"

#if !defined(_MSC_VER)
#include <unistd.h>
#endif

//////////////////////////////////////////////////////////////////////

char const *app_name{ "gerber_viewer" };
char const *app_friendly_name{ "Gerber Viewer" };
char const *settings_filename{ "settings.json" };

#if defined(__APPLE__)
#include <pwd.h>
#endif

//////////////////////////////////////////////////////////////////////

std::optional<std::string> get_env_var(const std::string &key)
{
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
    // ReSharper disable once CppDeprecatedEntity
    const char *val = std::getenv(key.c_str());
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
    if(val == nullptr) {
        return std::nullopt;
    }
    return std::string(val);
}

//////////////////////////////////////////////////////////////////////

std::filesystem::path config_path(std::string const &application_name, std::string const &filename)
{
    namespace fs = std::filesystem;

    fs::path base_path;
    fs::path app_dir = path_from_utf8(application_name);
    fs::path file_part = path_from_utf8(filename);

#if defined(_WIN32)
    // Windows: Use wide _wgetenv to avoid ANSI codepage corruption on non-ASCII usernames
    wchar_t const *local_app_data = _wgetenv(L"LOCALAPPDATA");
    if(local_app_data != nullptr && local_app_data[0] != L'\0') {
        base_path = fs::path(local_app_data) / app_dir;
    } else {
        wchar_t const *user_profile = _wgetenv(L"USERPROFILE");
        if(user_profile != nullptr && user_profile[0] != L'\0') {
            base_path = fs::path(user_profile) / L"AppData" / L"Local" / app_dir;
        } else {
            base_path = fs::path(".") / app_dir;
        }
    }

#elif defined(__APPLE__)
    // macOS: ~/Library/Application Support/application_name
    const char *home = std::getenv("HOME");
    if(home && home[0] != '\0') {
        base_path = path_from_utf8(home) / "Library" / "Application Support" / app_dir;
    } else {
        // Fallback: Check the password database if $HOME is missing
        struct passwd *pw = getpwuid(getuid());
        if(pw && pw->pw_dir) {
            base_path = path_from_utf8(pw->pw_dir) / "Library" / "Application Support" / app_dir;
        } else {
            std::error_code ec;
            base_path = fs::temp_directory_path(ec) / app_dir;
        }
    }

#else
    // Linux/Unix: Respect XDG_CONFIG_HOME, fallback to ~/.config/application_name
    const char *xdg_config = std::getenv("XDG_CONFIG_HOME");
    if(xdg_config && xdg_config[0] != '\0') {
        base_path = path_from_utf8(xdg_config) / app_dir;
    } else {
        const char *home = std::getenv("HOME");
        if(home && home[0] != '\0') {
            base_path = path_from_utf8(home) / ".config" / app_dir;
        } else {
            std::error_code ec;
            base_path = fs::temp_directory_path(ec) / app_dir;
        }
    }
#endif

    // Ensure the directory exists before returning the file path (non-throwing)
    if(!base_path.empty()) {
        std::error_code ec;
        fs::create_directories(base_path, ec);
    }

    return base_path / file_part;
}

//////////////////////////////////////////////////////////////////////

bool IconCheckbox(const char *label, bool *v, const char *icon_on, const char *icon_off)
{
    ImGuiWindow *window = ImGui::GetCurrentWindow();
    if(window->SkipItems) {
        return false;
    }

    ImGuiContext &g = *GImGui;
    const ImGuiStyle &style = g.Style;
    const ImGuiID id = window->GetID(label);
    const ImVec2 label_size = ImGui::CalcTextSize(label, nullptr, true);

    const float square_sz = ImGui::GetFrameHeight();
    const ImVec2 pos = window->DC.CursorPos;
    // Total bounding box (Icon square + Padding + Label text)
    const ImRect total_bb(
        pos, pos + ImVec2(square_sz + (label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f), label_size.y + style.FramePadding.y * 2.0f));

    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if(!ImGui::ItemAdd(total_bb, id))
        return false;

    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);
    if(pressed) {
        *v = !(*v);
        ImGui::MarkItemEdited(id);
    }

    // 1. Render Background Frame
    const ImU32 col = ImGui::GetColorU32((held && hovered) ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
    ImGui::RenderFrame(pos, pos + ImVec2(square_sz, square_sz), col, true, style.FrameRounding);

    // 2. Render the Icon
    const char *icon = *v ? icon_on : icon_off;
    if(icon != nullptr) {
        ImVec2 icon_size = ImGui::CalcTextSize(icon);
        // Center the icon in the square
        ImVec2 icon_pos = pos + ImVec2((square_sz - icon_size.x) * 0.5f, (square_sz - icon_size.y) * 0.5f);
        window->DrawList->AddText(icon_pos, ImGui::GetColorU32(ImGuiCol_Text), icon);
    }

    // 3. Render Label
    if(label_size.x > 0.0f) {
        ImGui::RenderText(pos + ImVec2(square_sz + style.ItemInnerSpacing.x, style.FramePadding.y), label);
    }

    return pressed;
}

//////////////////////////////////////////////////////////////////////

bool IconCheckboxTristate(const char *label, int *v, const char *icon_on, const char *icon_off, const char *icon_mixed)
{
    ImGuiWindow *window = ImGui::GetCurrentWindow();
    if(window->SkipItems) {
        return false;
    }

    ImGuiContext &g = *GImGui;
    const ImGuiStyle &style = g.Style;
    const ImGuiID id = window->GetID(label);
    const ImVec2 label_size = ImGui::CalcTextSize(label, nullptr, true);

    const float square_sz = ImGui::GetFrameHeight();
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect total_bb(
        pos, pos + ImVec2(square_sz + (label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f), label_size.y + style.FramePadding.y * 2.0f));

    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if(!ImGui::ItemAdd(total_bb, id))
        return false;

    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);

    if(pressed) {
        // Simple toggle logic: If Mixed or Off -> turn On. If On -> turn Off.
        *v += 1;
        if(*v >= 3) {
            *v = 0;
        }
        ImGui::MarkItemEdited(id);
    }

    // 1. Render Background Frame
    const ImU32 col = ImGui::GetColorU32((held && hovered) ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
    ImGui::RenderFrame(pos, pos + ImVec2(square_sz, square_sz), col, true, style.FrameRounding);

    // 2. Icon Selection Logic
    const char *icon = icon_off;
    if(*v == 1)
        icon = icon_on;
    else if(*v == 2)
        icon = icon_mixed;

    if(icon) {
        ImVec2 icon_size = ImGui::CalcTextSize(icon);
        ImVec2 icon_pos = pos + ImVec2((square_sz - icon_size.x) * 0.5f, (square_sz - icon_size.y) * 0.5f);

        // Optional: Dim the color if in mixed state to match ImGui's native feel
        ImU32 icon_col = ImGui::GetColorU32(ImGuiCol_Text);
        window->DrawList->AddText(icon_pos, icon_col, icon);
    }

    // 3. Render Label
    if(label_size.x > 0.0f) {
        ImGui::RenderText(pos + ImVec2(square_sz + style.ItemInnerSpacing.x, style.FramePadding.y), label);
    }

    return pressed;
}

//////////////////////////////////////////////////////////////////////

bool IconButton(const char *label, const char *icon)
{
    ImGuiWindow *window = ImGui::GetCurrentWindow();
    if(window->SkipItems)
        return false;

    ImGuiContext &g = *GImGui;
    const ImGuiStyle &style = g.Style;
    const ImGuiID id = window->GetID(label);
    const ImVec2 label_size = ImGui::CalcTextSize(label, nullptr, true);

    const float square_sz = ImGui::GetFrameHeight();
    const ImVec2 pos = window->DC.CursorPos;
    // Total bounding box (Icon square + Padding + Label text)
    const ImRect total_bb(
        pos, pos + ImVec2(square_sz + (label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f), label_size.y + style.FramePadding.y * 2.0f));

    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if(!ImGui::ItemAdd(total_bb, id))
        return false;

    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);

    // 1. Render Background Frame
    const ImU32 col = ImGui::GetColorU32((held && hovered) ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
    ImGui::RenderFrame(pos, pos + ImVec2(square_sz, square_sz), col, true, style.FrameRounding);

    // 3. Render Label
    if(label_size.x > 0.0f) {
        ImGui::RenderText(pos + ImVec2(square_sz + style.ItemInnerSpacing.x, style.FramePadding.y), label);
    }

    // 2. Render the Icon
    if(icon != nullptr) {
        ImVec2 icon_size = ImGui::CalcTextSize(icon);
        // Center the icon in the square
        ImVec2 icon_pos = pos + ImVec2((square_sz - icon_size.x) * 0.5f, (square_sz - icon_size.y) * 0.5f);
        window->DrawList->AddText(icon_pos, ImGui::GetColorU32(ImGuiCol_Text), icon);
    }


    return pressed;
}

//////////////////////////////////////////////////////////////////////

void RightAlignButtons(const std::vector<const char *> &labels)
{
    if(labels.empty()) {
        return;
    }
    float totalWidth = 0.0f;
    float spacing = ImGui::GetStyle().ItemSpacing.x;
    for(auto label : labels) {
        totalWidth += ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    }
    totalWidth += spacing * (labels.size() - 1);
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - totalWidth - ImGui::GetStyle().WindowPadding.x);
}

//////////////////////////////////////////////////////////////////////

int MsgBox(char const *banner, char const *text, char const *yes_text, char const *no_text)
{
    int rc = 0;
    float const s = ImGui::GetStyle().FontScaleDpi;
    ImGuiViewport const *vp = ImGui::GetMainViewport();
    float pad_x = 18.0f * s;
    float pad_y = 14.0f * s;
    float min_w = 380.0f * s;
    float max_w = std::max(min_w, std::min(vp->WorkSize.x * 0.5f, 520.0f * s));
    ImVec2 text_size = ImGui::CalcTextSize(text, nullptr, false, max_w - pad_x * 2.0f);
    float w = std::clamp(text_size.x + pad_x * 2.0f + 8.0f * s, min_w, max_w);

    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(w, -1.0f), ImVec2(w, -1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    if(ImGui::BeginPopupModal(banner, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove)) {
        ImGui::TextWrapped("%s", text);
        ImGui::Dummy(ImVec2(0.0f, 8.0f * s));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 6.0f * s));

        float spacing = ImGui::GetStyle().ItemSpacing.x;
        float yes_w = std::max(76.0f * s, ImGui::CalcTextSize(yes_text).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        float no_w = std::max(76.0f * s, ImGui::CalcTextSize(no_text).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        float total_w = yes_w + no_w + spacing;
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - total_w - ImGui::GetStyle().WindowPadding.x);

        if(ImGui::Button(yes_text, ImVec2(yes_w, 0.0f))) {
            rc = 1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if(ImGui::Button(no_text, ImVec2(no_w, 0.0f))) {
            rc = 2;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(1);
    return rc;
}
