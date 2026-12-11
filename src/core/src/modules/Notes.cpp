#include "BuiltinModules.h"

#include <gwr/sdk/ModuleBase.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <format>
#include <string>
#include <utility>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace notes_impl {

struct NoteTab {
    std::string name;
    std::string text;
};

struct NotesSettings {
    std::vector<NoteTab> tabs;
    int active = 0;
    float text_size = 16.0f;
    std::string text;  // single-note format before tabs; moved into the first tab on load
};

// GWToolbox's Notepad: several named notes as tabs, with rename, reorder and close.
class Notes final : public sdk::ModuleBase<NotesSettings> {
public:
    Notes() : ModuleBase("notes") {}

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        EnsureTab();
        ImGui::SetNextWindowSize(ImVec2(360, 300), ImGuiCond_FirstUseEver);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
        const bool open = ImGui::Begin(TR("Notes##gwr"), visible);
        ImGui::PopStyleVar();
        if (open) DrawTabs();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        bool changed = ImGui::SliderFloat(TR("Text size"), &settings_.text_size, 10.0f, 40.0f, TR("%.0f px"));
        size_t chars = 0;
        for (const auto& t : settings_.tabs) chars += t.text.size();
        ImGui::TextWrapped(TR("%zu notes, %zu characters. Notes are saved automatically while you type. "
                           "Right-click a tab to rename, move or close it."),
                           settings_.tabs.size(), chars);
        if (ImGui::Button(TR("Delete all notes"))) ImGui::OpenPopup("clear?");
        if (ImGui::BeginPopup("clear?")) {
            ImGui::TextUnformatted(TR("Delete all notes and tabs?"));
            if (ImGui::Button(TR("Delete"))) {
                settings_.tabs.clear();
                settings_.active = 0;
                EnsureTab();
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (changed) RequestSave();
    }

protected:
    void OnSettingsLoaded() override
    {
        if (!settings_.text.empty() || settings_.tabs.empty()) {
            settings_.tabs.insert(settings_.tabs.begin(), NoteTab{"Note 1", std::move(settings_.text)});
            settings_.text.clear();
        }
        settings_.text_size = std::clamp(settings_.text_size, 10.0f, 40.0f);
        select_ = std::clamp(settings_.active, 0, static_cast<int>(settings_.tabs.size()) - 1);
    }

private:
    void EnsureTab()
    {
        if (settings_.tabs.empty()) settings_.tabs.push_back({"Note 1", {}});
        settings_.active = std::clamp(settings_.active, 0, static_cast<int>(settings_.tabs.size()) - 1);
    }

    std::string NewTabName() const
    {
        for (size_t n = settings_.tabs.size() + 1;; ++n) {
            std::string name = TRF("Note {}", n);
            if (std::ranges::none_of(settings_.tabs, [&](const NoteTab& t) { return t.name == name; })) return name;
        }
    }

    void DrawTabs()
    {
        bool changed = false;
        int close_request = -1;
        if (ImGui::BeginTabBar("##notes_tabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) {
            if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
                settings_.tabs.push_back({NewTabName(), {}});
                changed = true;
            }
            const int count = static_cast<int>(settings_.tabs.size());
            for (int i = 0; i < count; ++i) {
                auto& tab = settings_.tabs[i];
                ImGui::PushID(i);
                bool keep_open = true;
                // Like GWToolbox, only the active tab shows its close button, so a stray click
                // on another tab cannot close it.
                bool* p_open = (count > 1 && i == settings_.active) ? &keep_open : nullptr;
                ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
                if (select_ == i) {
                    flags |= ImGuiTabItemFlags_SetSelected;
                    select_ = -1;
                }
                const std::string label = std::format("{}###tab", tab.name);
                const bool shown = ImGui::BeginTabItem(label.c_str(), p_open, flags);
                if (ImGui::BeginPopupContextItem("tab_menu")) {
                    if (ImGui::MenuItem(TR("Rename"))) StartRename(i);
                    if (ImGui::MenuItem(TR("Move left"), nullptr, false, i > 0)) move_ = {i, i - 1};
                    if (ImGui::MenuItem(TR("Move right"), nullptr, false, i + 1 < count)) move_ = {i, i + 1};
                    if (ImGui::MenuItem(TR("Close"), nullptr, false, count > 1)) close_request = i;
                    ImGui::EndPopup();
                }
                if (!keep_open) close_request = i;
                if (shown) {
                    if (settings_.active != i) {
                        settings_.active = i;
                        changed = true;
                    }
                    changed |= DrawTabContent(i);
                    ImGui::EndTabItem();
                }
                ImGui::PopID();
            }
            ImGui::EndTabBar();
        }

        if (move_.first >= 0) {
            std::swap(settings_.tabs[move_.first], settings_.tabs[move_.second]);
            if (settings_.active == move_.first) settings_.active = move_.second;
            else if (settings_.active == move_.second) settings_.active = move_.first;
            select_ = settings_.active;
            renaming_ = -1;
            move_ = {-1, -1};
            changed = true;
        }
        if (close_request >= 0) {
            confirm_close_ = close_request;
            ImGui::OpenPopup(TR("Close note?##gwr_notes"));
        }
        changed |= DrawCloseConfirm();
        if (changed) RequestSave();
    }

    bool DrawTabContent(int i)
    {
        bool changed = false;
        auto& tab = settings_.tabs[i];
        if (renaming_ == i) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (rename_focus_) {
                ImGui::SetKeyboardFocusHere();
                rename_focus_ = false;
            }
            const bool confirmed = ImGui::InputText("##rename", &rename_buf_, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if (confirmed) {
                if (!rename_buf_.empty()) {
                    tab.name = rename_buf_;
                    changed = true;
                }
                renaming_ = -1;
            } else if (ImGui::IsItemDeactivated()) {
                renaming_ = -1;
            }
        }
        ImGui::PushFont(sdk::Host().font_regular, settings_.text_size * sdk::Scale());
        changed |= ImGui::InputTextMultiline("##text", &tab.text, ImVec2(-FLT_MIN, -FLT_MIN), ImGuiInputTextFlags_AllowTabInput);
        ImGui::PopFont();
        return changed;
    }

    bool DrawCloseConfirm()
    {
        bool changed = false;
        if (ImGui::BeginPopupModal(TR("Close note?##gwr_notes"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            const bool valid = confirm_close_ >= 0 && confirm_close_ < static_cast<int>(settings_.tabs.size()) && settings_.tabs.size() > 1;
            if (valid) {
                ImGui::Text(TR("Close \"%s\"? Its text is deleted."), settings_.tabs[confirm_close_].name.c_str());
                if (ImGui::Button(TR("Close note"))) {
                    settings_.tabs.erase(settings_.tabs.begin() + confirm_close_);
                    if (settings_.active >= confirm_close_ && settings_.active > 0) --settings_.active;
                    select_ = settings_.active;
                    renaming_ = -1;
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
            } else {
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        return changed;
    }

    void StartRename(int i)
    {
        renaming_ = i;
        rename_buf_ = settings_.tabs[i].name;
        rename_focus_ = true;
        select_ = i;
    }

    int select_ = -1;  // tab to select on the next frame
    int renaming_ = -1;
    bool rename_focus_ = false;
    std::string rename_buf_;
    int confirm_close_ = -1;
    std::pair<int, int> move_{-1, -1};
};

}

sdk::IModule* CreateNotes()
{
    return new Notes();
}

}
