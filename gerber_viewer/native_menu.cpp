#include "native_menu.h"
#include "imgui.h"

namespace ui_menu
{
    namespace
    {
        void render_imgui_items(std::vector<item> const &items, std::function<void(int)> const &on_command)
        {
            for(auto const &it : items) {
                switch(it.kind) {
                case item_kind::separator:
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::Spacing();
                    break;

                case item_kind::submenu:
                    if(ImGui::BeginMenu(it.label.c_str(), it.enabled)) {
                        render_imgui_items(it.children, on_command);
                        ImGui::EndMenu();
                    }
                    break;

                case item_kind::action:
                    if(ImGui::MenuItem(it.label.c_str(), it.shortcut.empty() ? nullptr : it.shortcut.c_str(), false, it.enabled)) {
                        if(it.id > 0 && on_command) {
                            on_command(it.id);
                        }
                    }
                    break;

                case item_kind::checkbox:
                case item_kind::radio:
                    if(ImGui::MenuItem(it.label.c_str(), it.shortcut.empty() ? nullptr : it.shortcut.c_str(), it.checked, it.enabled)) {
                        if(it.id > 0 && on_command) {
                            on_command(it.id);
                        }
                    }
                    break;
                }
            }
        }
    }    // namespace

    //////////////////////////////////////////////////////////////////////

    void render_imgui_menu_bar(menu_bar_spec const &spec, std::function<void(int)> const &on_command)
    {
        float const s = ImGui::GetStyle().FontScaleDpi;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f * s, 6.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * s, 6.0f * s));
        if(ImGui::BeginMainMenuBar()) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * s, 6.0f * s));
            for(auto const &menu : spec.menus) {
                if(menu.kind != item_kind::submenu) {
                    continue;
                }
                if(ImGui::BeginMenu(menu.label.c_str(), menu.enabled)) {
                    render_imgui_items(menu.children, on_command);
                    ImGui::EndMenu();
                }
            }
            ImGui::PopStyleVar();
            ImGui::EndMainMenuBar();
        }
        ImGui::PopStyleVar(3);
    }

}    // namespace ui_menu
