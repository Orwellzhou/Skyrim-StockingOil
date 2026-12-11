#include "smf_bridge.h"
#include "config_store.h"
#include "ui_menu.h"

#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

namespace SMFBridge
{
    struct ImVec2 { float x, y; };
    struct ImVec4 { float x, y, z, w; };

    struct SMFWindowInterface
    {
        std::atomic<bool> IsOpen{false};
    };

    using FnAddSectionItem     = void(__cdecl*)(const char* path, void(__stdcall* fn)());
    using FnRenameSection      = bool(__cdecl*)(const char* oldName, const char* newName);
    using FnAddWindow          = SMFWindowInterface*(__cdecl*)(void(__stdcall* fn)());
    using FnBegin              = bool(__cdecl*)(const char* name, bool* p_open, int flags);
    using FnEnd                = void(__cdecl*)();
    using FnSetNextWindowSize  = void(__cdecl*)(ImVec2 size, int cond);
    using FnSetNextWindowPos   = void(__cdecl*)(ImVec2 pos, int cond, ImVec2 pivot);
    using FnBeginChildStr      = bool(__cdecl*)(const char* str_id, ImVec2 size, int child_flags, int window_flags);
    using FnEndChild           = void(__cdecl*)();
    using FnText               = void(__cdecl*)(const char* fmt, ...);
    using FnTextColored        = void(__cdecl*)(ImVec4 col, const char* fmt, ...);
    using FnTextDisabled       = void(__cdecl*)(const char* fmt, ...);
    using FnCheckbox           = bool(__cdecl*)(const char* label, bool* v);
    using FnButton             = bool(__cdecl*)(const char* label, ImVec2 size);
    using FnSmallButton        = bool(__cdecl*)(const char* label);
    using FnSliderFloat        = bool(__cdecl*)(const char* label, float* v, float v_min, float v_max, const char* fmt, int flags);
    using FnSameLine           = void(__cdecl*)(float offset_from_start_x, float spacing);
    using FnSeparator          = void(__cdecl*)();
    using FnSpacing            = void(__cdecl*)();
    using FnBeginCombo         = bool(__cdecl*)(const char* label, const char* preview_value, int flags);
    using FnEndCombo           = void(__cdecl*)();
    using FnSelectableBool     = bool(__cdecl*)(const char* label, bool selected, int flags, ImVec2 size);
    using FnCollapsingHeader   = bool(__cdecl*)(const char* label, int flags);
    using FnIsItemHovered      = bool(__cdecl*)(int flags);
    using FnIsItemClicked      = bool(__cdecl*)(int mouse_button);
    using FnBeginTooltip       = bool(__cdecl*)();
    using FnEndTooltip         = void(__cdecl*)();
    using FnPushIDInt              = void(__cdecl*)(int int_id);
    using FnPopID                  = void(__cdecl*)();
    using FnInputTextWithHint      = bool(__cdecl*)(const char* label, const char* hint, char* buf, size_t buf_size, int flags, void* cb, void* ud);
    using FnOpenPopupStr           = void(__cdecl*)(const char* str_id, int popup_flags);
    using FnBeginPopup             = bool(__cdecl*)(const char* str_id, int flags);
    using FnEndPopup               = void(__cdecl*)();
    using FnGetContentRegionAvail  = void(__cdecl*)(ImVec2* pOut);
    using FnSetNextItemWidth       = void(__cdecl*)(float item_width);

    struct SMFApi
    {
        FnAddSectionItem        AddSectionItem        = nullptr;
        FnRenameSection         RenameSection         = nullptr;
        FnAddWindow             AddWindow             = nullptr;
        FnBegin                 Begin                 = nullptr;
        FnEnd                   End                   = nullptr;
        FnSetNextWindowSize     SetNextWindowSize     = nullptr;
        FnSetNextWindowPos      SetNextWindowPos      = nullptr;
        FnBeginChildStr         BeginChild            = nullptr;
        FnEndChild              EndChild              = nullptr;
        FnText                  Text                  = nullptr;
        FnTextColored           TextColored           = nullptr;
        FnTextDisabled          TextDisabled          = nullptr;
        FnCheckbox              Checkbox              = nullptr;
        FnButton                Button                = nullptr;
        FnSmallButton           SmallButton           = nullptr;
        FnSliderFloat           SliderFloat           = nullptr;
        FnSameLine              SameLine              = nullptr;
        FnSeparator             Separator             = nullptr;
        FnSpacing               Spacing               = nullptr;
        FnBeginCombo            BeginCombo            = nullptr;
        FnEndCombo              EndCombo              = nullptr;
        FnSelectableBool        Selectable            = nullptr;
        FnCollapsingHeader      CollapsingHeader      = nullptr;
        FnIsItemHovered         IsItemHovered         = nullptr;
        FnIsItemClicked         IsItemClicked         = nullptr;
        FnBeginTooltip          BeginTooltip          = nullptr;
        FnEndTooltip            EndTooltip            = nullptr;
        FnPushIDInt             PushID                = nullptr;
        FnPopID                 PopID                 = nullptr;
        FnInputTextWithHint     InputTextWithHint     = nullptr;
        FnOpenPopupStr          OpenPopup             = nullptr;
        FnBeginPopup            BeginPopup            = nullptr;
        FnEndPopup              EndPopup              = nullptr;
        FnGetContentRegionAvail GetContentRegionAvail = nullptr;
        FnSetNextItemWidth      SetNextItemWidth      = nullptr;
        bool                    ready                 = false;
    };

    static SMFApi s_api;
    static SMFWindowInterface* s_floatingWin = nullptr;
    static std::atomic<ULONGLONG> s_lastRenderTick{0};
    static bool s_skinnedOnly = true;
    static bool s_playerOnlyScan = true;
    static char s_searchBuf[128] = "";
    static char s_newPresetBuf[128] = "";
    static std::string s_selectedPreset;
    static int s_selectedRuleIdx = -1;
    static std::string s_statusMsg;
    static std::string s_registeredSection;
    static std::atomic<bool> s_waitingForKeyBind{false};
    static ULONGLONG s_keyBindStartTick = 0;

    inline const char* T(const char* key, const char* zh, const char* en)
    {
        return ConfigStore::Get().T(key, zh, en);
    }

    static void SyncSMFSectionName()
    {
        if (!s_api.ready || !s_api.RenameSection || s_registeredSection.empty()) return;
        std::string newSec = T("smf.section", "丝袜油光着色器", "StockingOil Shader");
        if (!newSec.empty() && newSec != s_registeredSection) {
            if (s_api.RenameSection(s_registeredSection.c_str(), newSec.c_str())) {
                s_registeredSection = newSec;
            }
        }
    }

    bool IsWaitingForKeyBind()
    {
        return s_waitingForKeyBind.load();
    }

    bool IsAvailable() { return s_api.ready && s_floatingWin != nullptr; }

    bool IsFloatingWindowOpen()
    {
        return s_floatingWin != nullptr && s_floatingWin->IsOpen.load();
    }

    void SetFloatingWindowOpen(bool open)
    {
        if (!s_floatingWin) return;
        s_floatingWin->IsOpen.store(open);
        if (!open) {
            auto& store = ConfigStore::Get();
            std::lock_guard<std::mutex> lock(store.Mutex());
            store.highlightShape.clear();
            store.highlightDiffuse.clear();
        }
    }

    void ToggleFloatingWindow()
    {
        SetFloatingWindowOpen(!IsFloatingWindowOpen());
    }

    bool IsScannerActive()
    {
        if (IsFloatingWindowOpen()) return true;
        ULONGLONG last = s_lastRenderTick.load();
        if (last == 0) return false;
        return (GetTickCount64() - last) < 1000ULL;
    }

    static void SMFSlider(const char* label, float* v, float vmin, float vmax, float defVal, const char* fmt = "%.2f")
    {
        if (s_api.SetNextItemWidth && s_api.GetContentRegionAvail) {
            ImVec2 avail{0.0f, 0.0f};
            s_api.GetContentRegionAvail(&avail);
            float w = std::max(110.0f, avail.x - 165.0f);
            s_api.SetNextItemWidth(w);
        }
        s_api.SliderFloat(label, v, vmin, vmax, fmt, 0);
        if (s_api.IsItemClicked && s_api.IsItemClicked(1)) {
            *v = defVal;
        }
    }

    static void RenderStockingsBody(bool isFloating)
    {
        auto& store = ConfigStore::Get();
        bool wantSave = false;
        bool wantReload = false;

        {
            std::lock_guard<std::mutex> lock(store.Mutex());

            store.highlightShape.clear();
            store.highlightDiffuse.clear();

            if (s_selectedPreset.empty() && !store.presets.empty()) {
                s_selectedPreset = store.presets[0].name;
            }
            if (s_selectedRuleIdx >= static_cast<int>(store.rules.size())) {
                s_selectedRuleIdx = static_cast<int>(store.rules.size()) - 1;
            }
            if (s_selectedRuleIdx < 0 && !store.rules.empty()) {
                s_selectedRuleIdx = 0;
                s_selectedPreset = store.rules[0].presetName;
            }

            // Top bar
            s_api.Checkbox(T("bar.master_enable", "总开关", "Master Enable"), &store.globalEnabled);
            s_api.SameLine(0.0f, 10.0f);
            s_api.Checkbox(T("bar.player_only", "仅对玩家生效", "Player Only"), &store.playerOnlyEffect);
            s_api.SameLine(0.0f, 10.0f);
            s_api.Checkbox(T("bar.compare_off", "临时关闭对比", "Compare Off"), &store.previewCompareDisable);
            s_api.SameLine(0.0f, 10.0f);
            if (s_api.Button(T("bar.save_all", "保存全部配置", "Save All"), ImVec2{0, 0})) {
                wantSave = true;
                s_statusMsg = T("msg.saved", "配置已保存！", "Saved!");
            }
            s_api.SameLine(0.0f, 8.0f);
            if (s_api.Button(T("bar.reload", "重载配置", "Reload"), ImVec2{0, 0})) {
                wantReload = true;
                s_statusMsg = T("msg.reloaded", "已重新加载配置！", "Reloaded!");
            }
            s_api.SameLine(0.0f, 8.0f);
            if (s_api.Button(T("bar.clear_scan", "清空扫描", "Clear"), ImVec2{0, 0})) {
                store.observedParts.clear();
                s_statusMsg = T("msg.cleared", "已清空扫描列表", "Cleared scan list");
            }
            s_api.SameLine(0.0f, 8.0f);
            {
                std::string langBtn = std::string(T("bar.language", "语言", "Language")) + "##langbtn";
                if (s_api.Button(langBtn.c_str(), ImVec2{0, 0})) {
                    store.ScanLanguagesUnlocked();
                    if (s_api.OpenPopup) {
                        s_api.OpenPopup("StockOilLangPopup", 0);
                    }
                }
                if (s_api.BeginPopup && s_api.EndPopup && s_api.BeginPopup("StockOilLangPopup", 0)) {
                    for (const auto& info : store.availableLanguages) {
                        bool sel = (ConfigStore::ToLowerAscii(info.code) == ConfigStore::ToLowerAscii(store.language));
                        if (s_api.Selectable(info.displayName.c_str(), sel, 0, ImVec2{0, 0})) {
                            store.SetLanguageUnlocked(info.code);
                            SyncSMFSectionName();
                            wantSave = true;
                            s_statusMsg = std::string(T("msg.lang_switched", "已切换语言: ", "Switched language: ")) + info.displayName;
                        }
                    }
                    s_api.EndPopup();
                }
            }
            if (!s_statusMsg.empty()) {
                s_api.SameLine(0.0f, 12.0f);
                s_api.TextColored(ImVec4{0.4f, 1.0f, 0.55f, 1.0f}, "%s", s_statusMsg.c_str());
            }

            s_api.Separator();

            // Left pane: parts & rules (responsive width: 35% of window, clamped [260, 420])
            float leftW = isFloating ? 340.0f : 380.0f;
            if (s_api.GetContentRegionAvail) {
                ImVec2 winAvail{0.0f, 0.0f};
                s_api.GetContentRegionAvail(&winAvail);
                if (winAvail.x > 400.0f) {
                    leftW = std::clamp(winAvail.x * 0.35f, 260.0f, 420.0f);
                }
            }
            if (s_api.BeginChild("StockOilLeft", ImVec2{leftW, 0.0f}, 1 /* Borders */, 0)) {
                s_api.TextColored(ImVec4{0.45f, 0.85f, 1.0f, 1.0f}, "%s", T("left.title", "第一步：勾选你的服装/丝袜部件", "Step 1: Check your garment / stocking part"));
                s_api.TextDisabled("%s", T("left.hint", "鼠标移到名字上，游戏里会闪青色光！", "Hover a part to highlight it cyan in-game!"));
                s_api.Checkbox(T("left.armor_only", "仅显示服装 (过滤身体/头发/脸/眼)", "Armor Only (Hide Body/Hair/Face/Eye)"), &s_skinnedOnly);
                s_api.Checkbox(T("left.player_only_scan", "仅扫描玩家本人 (隐藏其他NPC)", "Player Only (Hide NPCs)"), &s_playerOnlyScan);
                if (s_api.InputTextWithHint) {
                    if (s_api.SetNextItemWidth) s_api.SetNextItemWidth(-1.0f);
                    s_api.InputTextWithHint("##search", T("left.search_hint", "搜索服装名/部件名/贴图...", "Search armor / shape / texture..."), s_searchBuf, sizeof(s_searchBuf), 0, nullptr, nullptr);
                }

                auto formatPartLabel = [](const ObservedPart& op) -> std::string {
                    if (!op.armorName.empty()) {
                        if (!op.shapeName.empty() && op.shapeName[0] == '(') {
                            if (!op.diffuseFile.empty()) {
                                return "[" + op.armorName + "] (" + op.diffuseFile + ")";
                            }
                            return "[" + op.armorName + "]";
                        }
                        return "[" + op.armorName + "] " + op.shapeName;
                    }
                    std::string label = op.shapeName;
                    if (!op.diffuseFile.empty()) label += "  [" + op.diffuseFile + "]";
                    return label;
                };

                auto isLikelyStocking = [](const ObservedPart& op) -> bool {
                    std::string s = ConfigStore::ToLowerAscii(op.armorName + " " + op.shapeName + " " + op.diffuseFile);
                    return s.find("stock") != std::string::npos || s.find("panty") != std::string::npos ||
                           s.find("tight") != std::string::npos || s.find("hose") != std::string::npos ||
                           s.find("nylon") != std::string::npos || s.find("sock") != std::string::npos ||
                           op.armorName.find("丝袜") != std::string::npos || op.armorName.find("裤袜") != std::string::npos ||
                           op.armorName.find("黑丝") != std::string::npos || op.armorName.find("白丝") != std::string::npos ||
                           op.armorName.find("袜") != std::string::npos;
                };

                auto isLikelyBodyOrHair = [&](const ObservedPart& op) -> bool {
                    if (isLikelyStocking(op)) return false;
                    if (op.isBodyOrHair) return true;
                    std::string p = ConfigStore::ToLowerAscii(op.diffusePath + " " + op.shapeName);
                    static const char* kExclude[] = {
                        "femalebody", "femalehead", "femalehands", "femalefeet",
                        "malebody", "malehead", "malehands", "malefeet",
                        "faceparts", "\\hair\\", "hairline", "kshair", "sg_hair",
                        "eyelash", "eyebrow", "brow", "mouth", "teeth", "tongue",
                        "\\eyes\\", "eye_", "vagina", "genital", "pubic", "schlong", "3ba_body", "cbbe"
                    };
                    for (const char* kw : kExclude) {
                        if (p.find(kw) != std::string::npos) return true;
                    }
                    return false;
                };

                std::string searchL = ConfigStore::ToLowerAscii(s_searchBuf);
                std::vector<ObservedPart> parts;
                for (const auto& kv : store.observedParts) {
                    const auto& op = kv.second;
                    if (store.currentFrame > op.lastSeenFrame + 300) continue;
                    if (s_playerOnlyScan && !op.isPlayer) continue;
                    if (s_skinnedOnly) {
                        if (!op.isSkinned) continue;
                        if (isLikelyBodyOrHair(op)) continue;
                    }
                    if (!searchL.empty()) {
                        if (ConfigStore::ToLowerAscii(op.armorName).find(searchL) == std::string::npos &&
                            ConfigStore::ToLowerAscii(op.shapeName).find(searchL) == std::string::npos &&
                            ConfigStore::ToLowerAscii(op.diffuseFile).find(searchL) == std::string::npos) {
                            continue;
                        }
                    }
                    parts.push_back(op);
                }
                std::sort(parts.begin(), parts.end(), [&](const ObservedPart& a, const ObservedPart& b) {
                    int pa = isLikelyStocking(a) ? 0 : 1;
                    int pb = isLikelyStocking(b) ? 0 : 1;
                    if (pa != pb) return pa < pb;
                    return formatPartLabel(a) < formatPartLabel(b);
                });

                s_api.Text(T("left.visible_parts", "当前画面检测到的部件 (%zu 个)：", "Visible parts (%zu):"), parts.size());
                float obsH = 180.0f;
                if (s_api.GetContentRegionAvail) {
                    ImVec2 avail{0.0f, 0.0f};
                    s_api.GetContentRegionAvail(&avail);
                    // Reserve ~36px for the separator + "已保存的服装" heading, split remaining height 50/50
                    obsH = (avail.y - 36.0f) * 0.5f;
                    if (obsH < 60.0f) obsH = 60.0f;
                }
                if (s_api.BeginChild("StockOilObs", ImVec2{0.0f, obsH}, 1, 0)) {
                    if (parts.empty()) {
                        s_api.TextDisabled("%s", T("left.no_parts",
                            "暂无部件，请切第三人称看主角（或取消勾选“仅扫描玩家本人”）。",
                            "No parts found. Switch to 3rd-person / tfc (or uncheck Player Only)."));
                    }
                    for (size_t i = 0; i < parts.size(); ++i) {
                        const auto& op = parts[i];
                        s_api.PushID(static_cast<int>(i));

                        TargetRule* existing = store.FindRule(op.shapeName, op.diffusePath);
                        bool isEn = (existing != nullptr && existing->enabled);

                        std::string label = formatPartLabel(op);

                        if (s_api.Checkbox(label.c_str(), &isEn)) {
                            if (isEn) {
                                if (existing) {
                                    existing->enabled = true;
                                    if (existing->displayName.empty() && !op.armorName.empty()) {
                                        existing->displayName = label;
                                    }
                                    s_selectedPreset = existing->presetName;
                                    s_selectedRuleIdx = static_cast<int>(existing - store.rules.data());
                                } else {
                                    TargetRule r;
                                    r.shapeName     = op.shapeName;
                                    r.diffuseFilter = op.diffuseFile;
                                    r.displayName   = label;
                                    r.presetName    = s_selectedPreset;
                                    r.enabled       = true;
                                    store.rules.push_back(r);
                                    s_selectedRuleIdx = static_cast<int>(store.rules.size()) - 1;
                                }
                                s_statusMsg = std::string(T("msg.enabled", "已开启并选中: ", "Enabled & selected: ")) + label;
                            } else if (existing) {
                                existing->enabled = false;
                                s_statusMsg = std::string(T("msg.disabled", "已关闭: ", "Disabled: ")) + label;
                            }
                        }
                        if (s_api.IsItemHovered && s_api.IsItemHovered(0)) {
                            store.highlightShape   = op.shapeName;
                            store.highlightDiffuse = op.diffuseFile;
                            if (s_api.BeginTooltip && s_api.BeginTooltip()) {
                                if (!op.armorName.empty()) {
                                    s_api.Text(T("tip.esp_armor", "ESP服装名: %s", "ESP Armor: %s"), op.armorName.c_str());
                                }
                                s_api.Text(T("tip.shape", "部件名: %s", "Shape: %s"), op.shapeName.c_str());
                                s_api.Text(T("tip.texture", "贴图: %s", "Texture: %s"), op.diffusePath.empty() ? "(none)" : op.diffusePath.c_str());
                                s_api.Text(T("tip.owner", "归属: %s", "Owner: %s"), op.isPlayer ? T("tip.owner_player", "玩家本人", "Player") : T("tip.owner_npc", "其他NPC", "NPC"));
                                s_api.TextColored(ImVec4{0.3f, 1.0f, 1.0f, 1.0f}, "%s", T("tip.highlighted", "已在画面中青色高亮此部件", "Highlighted cyan in-game"));
                                s_api.EndTooltip();
                            }
                        }
                        s_api.PopID();
                    }
                }
                s_api.EndChild();

                s_api.Separator();
                s_api.TextColored(ImVec4{1.0f, 0.82f, 0.4f, 1.0f}, T("left.saved_rules", "已保存的服装 (%zu 件，点击切换编辑对象)：", "Saved Garments (%zu - Click to Select):"), store.rules.size());
                if (s_api.BeginChild("StockOilRules", ImVec2{0.0f, 0.0f}, 1, 0)) {
                    int delIdx = -1;
                    for (size_t i = 0; i < store.rules.size(); ++i) {
                        auto& r = store.rules[i];
                        s_api.PushID(10000 + static_cast<int>(i));
                        s_api.Checkbox("##ren", &r.enabled);
                        s_api.SameLine(0.0f, 6.0f);
                        float selW = 160.0f;
                        if (s_api.GetContentRegionAvail) {
                            ImVec2 rowAvail{0.0f, 0.0f};
                            s_api.GetContentRegionAvail(&rowAvail);
                            selW = std::max(70.0f, rowAvail.x - 56.0f);
                        }
                        std::string showName = r.displayName.empty() ? r.shapeName : r.displayName;
                        std::string rlabel = showName + " -> " + r.presetName;
                        bool isRowSelected = (static_cast<int>(i) == s_selectedRuleIdx);
                        if (s_api.Selectable(rlabel.c_str(), isRowSelected, 0, ImVec2{selW, 0.0f})) {
                            s_selectedRuleIdx = static_cast<int>(i);
                            s_selectedPreset  = r.presetName;
                        }
                        if (s_api.IsItemHovered && s_api.IsItemHovered(0)) {
                            store.highlightShape   = r.shapeName;
                            store.highlightDiffuse = r.diffuseFilter;
                        }
                        s_api.SameLine(0.0f, 6.0f);
                        if (s_api.SmallButton(T("left.btn_delete", "删除", "Del"))) {
                            delIdx = static_cast<int>(i);
                        }
                        s_api.PopID();
                    }
                    if (delIdx >= 0) {
                        store.rules.erase(store.rules.begin() + delIdx);
                        if (s_selectedRuleIdx == delIdx) s_selectedRuleIdx = -1;
                        else if (s_selectedRuleIdx > delIdx) --s_selectedRuleIdx;
                        s_statusMsg = T("msg.rule_deleted", "已删除服装", "Garment removed");
                    }
                }
                s_api.EndChild();
            }
            s_api.EndChild();

            s_api.SameLine(0.0f, 10.0f);

            // Right pane: sliders
            if (s_api.BeginChild("StockOilRight", ImVec2{0.0f, 0.0f}, 1, 0)) {
                TargetRule* selectedRule = (s_selectedRuleIdx >= 0 && s_selectedRuleIdx < static_cast<int>(store.rules.size()))
                    ? &store.rules[s_selectedRuleIdx]
                    : nullptr;

                if (selectedRule) {
                    std::string targetLabel = selectedRule->displayName.empty() ? selectedRule->shapeName : selectedRule->displayName;
                    s_api.TextColored(ImVec4{1.0f, 0.85f, 0.35f, 1.0f},
                        T("right.editing_garment", "当前编辑服装：%s", "Editing Garment: %s"), targetLabel.c_str());
                    s_selectedPreset = selectedRule->presetName;
                } else {
                    s_api.TextColored(ImVec4{0.45f, 0.85f, 1.0f, 1.0f}, "%s",
                        T("right.step2_hint",
                          "第二步：先在左侧勾选或点选一件服装（不同服装可独立绑定不同预设）",
                          "Step 2: Check or click a garment on the left (each garment can use its own preset)"));
                }

                OilPreset* activePreset = store.FindPreset(s_selectedPreset);
                if (activePreset) {
                    ImVec2 rightAvail{400.0f, 0.0f};
                    if (s_api.GetContentRegionAvail) {
                        s_api.GetContentRegionAvail(&rightAvail);
                    }
                    if (s_api.SetNextItemWidth) {
                        s_api.SetNextItemWidth(std::max(140.0f, rightAvail.x - 210.0f));
                    }
                    if (s_api.BeginCombo(T("right.bound_preset", "绑定预设 (仅影响当前选中服装)", "Bound Preset (Selected Garment)"), activePreset->name.c_str(), 0)) {
                        for (auto& p : store.presets) {
                            bool sel = (p.name == activePreset->name);
                            if (s_api.Selectable(p.name.c_str(), sel, 0, ImVec2{0, 0})) {
                                s_selectedPreset = p.name;
                                activePreset = &p;
                                if (selectedRule) {
                                    selectedRule->presetName = p.name;
                                    std::string tname = selectedRule->displayName.empty() ? selectedRule->shapeName : selectedRule->displayName;
                                    s_statusMsg = tname + " -> " + p.name;
                                } else {
                                    s_statusMsg = p.name;
                                }
                            }
                        }
                        s_api.EndCombo();
                    }

                    if (s_api.InputTextWithHint) {
                        if (s_api.SetNextItemWidth) {
                            s_api.SetNextItemWidth(std::clamp(rightAvail.x - 135.0f, 110.0f, 240.0f));
                        }
                        s_api.InputTextWithHint("##newp", T("right.new_preset_hint", "输入新预设名...", "New preset name..."), s_newPresetBuf, sizeof(s_newPresetBuf), 0, nullptr, nullptr);
                        s_api.SameLine(0.0f, 6.0f);
                        if (s_api.Button(T("right.btn_clone", "复制为新预设", "Clone Preset"), ImVec2{0, 0})) {
                            std::string nn(s_newPresetBuf);
                            if (!nn.empty()) {
                                OilPreset copy = *activePreset;
                                copy.name = nn;
                                store.presets.push_back(copy);
                                s_selectedPreset = nn;
                                activePreset = &store.presets.back();
                                if (selectedRule) {
                                    selectedRule->presetName = nn;
                                }
                                s_newPresetBuf[0] = '\0';
                                s_statusMsg = std::string(T("msg.preset_created", "已创建并绑定新预设: ", "Created & bound preset: ")) + nn;
                            }
                        }
                    }
                    if (s_api.Button(T("right.btn_apply_all", "套用到全部服装", "Apply to All"), ImVec2{0, 0})) {
                        for (auto& r : store.rules) {
                            if (r.enabled) r.presetName = activePreset->name;
                        }
                        s_statusMsg = T("msg.applied_all", "已套用到全部已启用服装", "Applied to all enabled garments");
                    }
                    if (store.presets.size() > 1) {
                        s_api.SameLine(0.0f, 8.0f);
                        if (s_api.Button(T("right.btn_del_preset", "删除当前预设", "Del Preset"), ImVec2{0, 0})) {
                            std::string delName = activePreset->name;
                            auto pit = std::find_if(store.presets.begin(), store.presets.end(),
                                [&](const OilPreset& x) { return x.name == delName; });
                            if (pit != store.presets.end()) {
                                store.presets.erase(pit);
                                std::string fallback = store.presets[0].name;
                                for (auto& r : store.rules) {
                                    if (r.presetName == delName) r.presetName = fallback;
                                }
                                s_selectedPreset = fallback;
                                activePreset = &store.presets[0];
                                s_statusMsg = std::string(T("msg.preset_deleted", "已删除预设: ", "Deleted preset: ")) + delName;
                            }
                        }
                    }

                    s_api.Separator();
                    OilPreset defVal;

                    if (s_api.CollapsingHeader(T("sec.specular", "油光亮带与高光反射", "Oil Sheen & Anisotropic Specular"), 32)) {
                        SMFSlider(T("s.fine_gain", "纵向亮带强度", "Fine Reflection Gain"), &activePreset->fineReflectionGain, 0.0f, 8.0f, defVal.fineReflectionGain);
                        SMFSlider(T("s.broad_gain", "宽亮面强度", "Broad Reflection Gain"), &activePreset->broadReflectionGain, 0.0f, 1.0f, defVal.broadReflectionGain);
                        SMFSlider(T("s.spec_gain", "直射高光总强度", "Direct Specular Gain"), &activePreset->specularGain, 0.0f, 4.0f, defVal.specularGain);
                        SMFSlider(T("s.env_gain", "环境反射倍率", "Environment Reflection"), &activePreset->environmentGain, 0.0f, 1.5f, defVal.environmentGain);
                        SMFSlider(T("s.fine_rough", "亮带粗糙度", "Fine Roughness"), &activePreset->fineRoughness, 0.055f, 1.0f, defVal.fineRoughness, "%.3f");
                        SMFSlider(T("s.broad_rough", "宽高光粗糙度", "Broad Roughness"), &activePreset->broadRoughness, 0.055f, 1.0f, defVal.broadRoughness, "%.3f");
                        SMFSlider(T("s.fine_weight", "细高光占比", "Fine Lobe Weight"), &activePreset->fineWeight, 0.0f, 1.0f, defVal.fineWeight);
                        SMFSlider(T("s.aniso", "纤维各向异性", "Fiber Anisotropy"), &activePreset->anisotropy, -0.98f, 0.98f, defVal.anisotropy);
                        SMFSlider(T("s.fiber_rot", "纤维旋转角度", "Fiber Rotation (Deg)"), &activePreset->fiberRotationDegrees, -180.0f, 180.0f, defVal.fiberRotationDegrees, "%.1f");
                        SMFSlider(T("s.f0", "基础反射率 (F0)", "Base Reflectance (F0)"), &activePreset->nativeSpecular, 0.0f, 0.25f, defVal.nativeSpecular, "%.3f");
                    }
                    if (s_api.CollapsingHeader(T("sec.opacity", "透肉质感与暗边增厚", "Sheerness & Dark-Edge Opacity"), 32)) {
                        SMFSlider(T("s.base_cover", "整条丝袜覆盖感", "Base Coverage"), &activePreset->fresnelBaseOpacity, 0.0f, 1.0f, defVal.fresnelBaseOpacity);
                        SMFSlider(T("s.fresnel_op", "覆盖与暗边总量", "Total Fresnel Opacity"), &activePreset->fresnelOpacity, 0.0f, 1.0f, defVal.fresnelOpacity);
                        SMFSlider(T("s.edge_str", "暗边增厚强度", "Edge Opacity Strength"), &activePreset->edgeOpacityStrength, 0.0f, 1.0f, defVal.edgeOpacityStrength);
                        SMFSlider(T("s.edge_pow", "暗边过渡曲线", "Edge Opacity Power"), &activePreset->edgeOpacityPower, 0.25f, 8.0f, defVal.edgeOpacityPower);
                        SMFSlider(T("s.op_exp", "基础透明度曲线", "Opacity Exponent"), &activePreset->opacityExponent, 0.3f, 2.0f, defVal.opacityExponent);
                    }
                    if (s_api.CollapsingHeader(T("sec.detail", "底色、法线与防闪烁", "Albedo, Normal & Specular AA"), 32)) {
                        SMFSlider(T("s.black_dye", "黑色底染比例", "Black Dye"), &activePreset->blackDye, 0.0f, 1.0f, defVal.blackDye);
                        SMFSlider(T("s.tint_preserve", "本色增厚比例", "Tint-Preserving Edge"), &activePreset->tintPreserve, 0.0f, 1.0f, defVal.tintPreserve);
                        SMFSlider(T("s.weave_str", "微编织质感强度", "Micro-Weave Strength"), &activePreset->weaveStrength, 0.0f, 1.0f, defVal.weaveStrength);
                        SMFSlider(T("s.weave_scale", "编织密度", "Micro-Weave Density"), &activePreset->weaveScale, 40.0f, 600.0f, defVal.weaveScale, "%.0f");
                        SMFSlider(T("s.norm_str", "法线贴图强度", "Normal Map Strength"), &activePreset->normalStrength, 0.0f, 1.0f, defVal.normalStrength);
                        SMFSlider(T("s.spec_aa", "高光防闪烁强度", "Specular AA Strength"), &activePreset->specularAA, 0.0f, 2.0f, defVal.specularAA);
                    }
                }
            }
            s_api.EndChild();
        }

        if (wantSave) store.Save();
        if (wantReload) store.Load();
    }

    static void __stdcall RenderFloatingWindow()
    {
        if (!s_api.ready || !s_floatingWin || !s_floatingWin->IsOpen.load()) return;
        s_lastRenderTick.store(GetTickCount64());

        s_api.SetNextWindowSize(ImVec2{1120.0f, 680.0f}, 4 /* ImGuiCond_FirstUseEver */);
        s_api.SetNextWindowPos(ImVec2{40.0f, 40.0f}, 4, ImVec2{0.0f, 0.0f});

        bool open = true;
        char title[180];
        {
            auto& store = ConfigStore::Get();
            std::lock_guard<std::mutex> lock(store.Mutex());
            snprintf(title, sizeof(title), "%s [%s]###StockingOilFloat",
                T("win.title", "丝袜油光着色器 (StockingOil SKSE 1.0)", "StockingOil Shader (SKSE 1.0)"),
                UIMenu::GetKeyName(store.toggleKey));
        }

        if (s_api.Begin(title, &open, 32 /* ImGuiWindowFlags_NoCollapse */)) {
            RenderStockingsBody(true);
        }
        s_api.End();

        if (!open) {
            SetFloatingWindowOpen(false);
        }
    }

    static void __stdcall RenderSettingsPage()
    {
        if (!s_api.ready) return;
        s_lastRenderTick.store(GetTickCount64());

        auto& store = ConfigStore::Get();
        bool wantSave = false;
        bool wantReload = false;

        {
            std::lock_guard<std::mutex> lock(store.Mutex());

            s_api.TextColored(ImVec4{0.45f, 0.85f, 1.0f, 1.0f}, "%s",
                T("set.header",
                  "丝袜油光着色器 (StockingOil SKSE 1.0) - 基础设置、语言与快捷键",
                  "StockingOil Shader (SKSE 1.0) - Settings, Language & Hotkey"));
            s_api.TextDisabled("%s",
                T("set.hint",
                  "修改语言或快捷键会自动写入 SKSE\\Plugins\\StockingOilSKSE.ini（语言包位于 SKSE\\Plugins\\StockingOil Language\\）",
                  "Language and hotkey changes save to SKSE\\Plugins\\StockingOilSKSE.ini (packs in SKSE\\Plugins\\StockingOil Language\\)"));
            s_api.Separator();

            s_api.Checkbox(T("set.enable", "启用丝袜油光总开关", "Enable StockingOil Shader"), &store.globalEnabled);
            s_api.SameLine(0.0f, 20.0f);
            s_api.Checkbox(T("bar.player_only", "仅对玩家生效", "Player Only"), &store.playerOnlyEffect);
            s_api.SameLine(0.0f, 20.0f);
            s_api.Checkbox(T("bar.compare_off", "临时关闭对比", "Compare Off"), &store.previewCompareDisable);

            s_api.Spacing();

            // Language switcher (auto-discovers all *.json in SKSE\Plugins\StockingOil Language\)
            std::string curLangDisp = store.GetCurrentLanguageDisplayName();
            if (s_api.BeginCombo(T("set.language", "界面语言 / Language", "Language / 界面语言"), curLangDisp.c_str(), 0)) {
                for (const auto& info : store.availableLanguages) {
                    bool sel = (ConfigStore::ToLowerAscii(info.code) == ConfigStore::ToLowerAscii(store.language));
                    if (s_api.Selectable(info.displayName.c_str(), sel, 0, ImVec2{0, 0})) {
                        store.SetLanguageUnlocked(info.code);
                        SyncSMFSectionName();
                        wantSave = true;
                        s_statusMsg = std::string(T("msg.lang_switched", "已切换语言: ", "Switched language: ")) + info.displayName;
                    }
                }
                s_api.EndCombo();
            }

            // Press-any-key hotkey binder
            s_api.Spacing();
            s_api.Text("%s:", T("set.hotkey", "独立悬浮面板快捷键", "Floating Panel Hotkey"));
            s_api.SameLine(0.0f, 10.0f);

            if (s_waitingForKeyBind.load()) {
                if (s_api.Button(T("set.key_press_any", "请按下任意键... (ESC取消)", "Press any key... (ESC to cancel)"), ImVec2{0, 0})) {
                    s_waitingForKeyBind.store(false);
                    s_statusMsg = T("msg.hotkey_cancelled", "已取消按键绑定", "Key binding cancelled");
                }
                if (GetTickCount64() - s_keyBindStartTick > 180ULL) {
                    for (int vk = 0x08; vk <= 0xFE; ++vk) {
                        // Skip modifier-only keys & mouse/Win keys
                        if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU ||
                            vk == VK_LSHIFT || vk == VK_RSHIFT ||
                            vk == VK_LCONTROL || vk == VK_RCONTROL ||
                            vk == VK_LMENU || vk == VK_RMENU ||
                            vk == VK_LWIN || vk == VK_RWIN || vk == VK_APPS) {
                            continue;
                        }
                        if ((GetAsyncKeyState(vk) & 0x8000) != 0) {
                            s_waitingForKeyBind.store(false);
                            if (vk == VK_ESCAPE) {
                                s_statusMsg = T("msg.hotkey_cancelled", "已取消按键绑定", "Key binding cancelled");
                            } else {
                                store.toggleKey = vk;
                                wantSave = true;
                                s_statusMsg = std::string(T("msg.hotkey_set", "快捷键已修改为: ", "Hotkey set to: ")) + UIMenu::GetKeyName(vk);
                            }
                            break;
                        }
                    }
                }
            } else {
                const char* curKeyName = (store.toggleKey == 0)
                    ? T("set.key_disabled", "已禁用 (仅用F1菜单)", "Disabled (SMF Menu Only)")
                    : UIMenu::GetKeyName(store.toggleKey);
                std::string bindBtn = std::string(curKeyName) + "  (" + T("set.key_click_bind", "点击绑定按键", "Click to Bind Key") + ")##bindkey";
                if (s_api.Button(bindBtn.c_str(), ImVec2{0, 0})) {
                    s_waitingForKeyBind.store(true);
                    s_keyBindStartTick = GetTickCount64();
                }
                if (store.toggleKey != 0) {
                    s_api.SameLine(0.0f, 8.0f);
                    if (s_api.Button(T("set.key_disable_btn", "禁用快捷键", "Disable Hotkey"), ImVec2{0, 0})) {
                        store.toggleKey = 0;
                        wantSave = true;
                        s_statusMsg = std::string(T("msg.hotkey_set", "快捷键已修改为: ", "Hotkey set to: ")) + "OFF";
                    }
                }
            }

            s_api.Spacing();

            if (s_api.Button(T("set.btn_toggle_float", "打开 / 关闭独立悬浮面板", "Open / Close Floating Panel"), ImVec2{0, 0})) {
                ToggleFloatingWindow();
            }
            s_api.SameLine(0.0f, 12.0f);
            if (s_api.Button(T("set.btn_save", "保存全部配置 (INI + JSON)", "Save All (INI + JSON)"), ImVec2{0, 0})) {
                wantSave = true;
                s_statusMsg = T("msg.saved", "配置已保存！", "Configuration saved!");
            }
            s_api.SameLine(0.0f, 12.0f);
            if (s_api.Button(T("set.btn_reload", "重新加载配置", "Reload Config"), ImVec2{0, 0})) {
                wantReload = true;
                s_statusMsg = T("msg.reloaded", "已重新加载配置！", "Configuration reloaded!");
            }

            if (!s_statusMsg.empty()) {
                s_api.Spacing();
                s_api.TextColored(ImVec4{0.4f, 1.0f, 0.55f, 1.0f}, "%s", s_statusMsg.c_str());
            }
        }

        if (wantSave) store.Save();
        if (wantReload) store.Load();
    }

    static void __stdcall RenderStockingsPage()
    {
        if (!s_api.ready) return;
        s_lastRenderTick.store(GetTickCount64());
        RenderStockingsBody(false);
    }

    bool Register()
    {
        HMODULE hSMF = GetModuleHandleA("SKSEMenuFramework.dll");
        if (!hSMF) {
            ConfigStore::Get().Log("SKSEMenuFramework.dll not loaded; fallback to standalone overlay.");
            return false;
        }

        auto load = [&](auto& fn, const char* name) -> bool {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(GetProcAddress(hSMF, name));
            if (!fn) {
                ConfigStore::Get().Log("SMF missing export: %s", name);
                return false;
            }
            return true;
        };

        bool ok = true;
        ok &= load(s_api.AddSectionItem,    "AddSectionItem");
        ok &= load(s_api.AddWindow,         "AddWindow");
        ok &= load(s_api.Begin,             "igBegin");
        ok &= load(s_api.End,               "igEnd");
        ok &= load(s_api.SetNextWindowSize, "igSetNextWindowSize");
        ok &= load(s_api.SetNextWindowPos,  "igSetNextWindowPos");
        ok &= load(s_api.BeginChild,        "igBeginChild_Str");
        ok &= load(s_api.EndChild,          "igEndChild");
        ok &= load(s_api.Text,              "igText");
        ok &= load(s_api.TextColored,       "igTextColored");
        ok &= load(s_api.TextDisabled,      "igTextDisabled");
        ok &= load(s_api.Checkbox,          "igCheckbox");
        ok &= load(s_api.Button,            "igButton");
        ok &= load(s_api.SmallButton,       "igSmallButton");
        ok &= load(s_api.SliderFloat,       "igSliderFloat");
        ok &= load(s_api.SameLine,          "igSameLine");
        ok &= load(s_api.Separator,         "igSeparator");
        ok &= load(s_api.Spacing,           "igSpacing");
        ok &= load(s_api.BeginCombo,        "igBeginCombo");
        ok &= load(s_api.EndCombo,          "igEndCombo");
        ok &= load(s_api.Selectable,        "igSelectable_Bool");
        ok &= load(s_api.CollapsingHeader,  "igCollapsingHeader_TreeNodeFlags");
        ok &= load(s_api.IsItemHovered,     "igIsItemHovered");
        ok &= load(s_api.IsItemClicked,     "igIsItemClicked");
        ok &= load(s_api.BeginTooltip,      "igBeginTooltip");
        ok &= load(s_api.EndTooltip,        "igEndTooltip");
        ok &= load(s_api.PushID,            "igPushID_Int");
        ok &= load(s_api.PopID,             "igPopID");
        s_api.RenameSection         = reinterpret_cast<FnRenameSection>(GetProcAddress(hSMF, "RenameSection"));
        s_api.InputTextWithHint     = reinterpret_cast<FnInputTextWithHint>(GetProcAddress(hSMF, "igInputTextWithHint"));
        s_api.OpenPopup             = reinterpret_cast<FnOpenPopupStr>(GetProcAddress(hSMF, "igOpenPopup_Str"));
        s_api.BeginPopup            = reinterpret_cast<FnBeginPopup>(GetProcAddress(hSMF, "igBeginPopup"));
        s_api.EndPopup              = reinterpret_cast<FnEndPopup>(GetProcAddress(hSMF, "igEndPopup"));
        s_api.GetContentRegionAvail = reinterpret_cast<FnGetContentRegionAvail>(GetProcAddress(hSMF, "igGetContentRegionAvail"));
        s_api.SetNextItemWidth      = reinterpret_cast<FnSetNextItemWidth>(GetProcAddress(hSMF, "igSetNextItemWidth"));

        if (!ok) {
            ConfigStore::Get().Log("SMF API incomplete; fallback to standalone overlay.");
            return false;
        }

        s_api.ready = true;
        s_floatingWin = s_api.AddWindow(&RenderFloatingWindow);
        {
            std::string sec  = T("smf.section", "丝袜油光着色器", "StockingOil Shader");
            std::string pSet = sec + "/" + T("smf.page_settings", "设置与快捷键", "Settings & Hotkey");
            std::string pTun = sec + "/" + T("smf.page_tuning", "丝袜部件与调参", "Garments & Tuning");
            s_registeredSection = sec;
            s_api.AddSectionItem(pSet.c_str(), &RenderSettingsPage);
            s_api.AddSectionItem(pTun.c_str(), &RenderStockingsPage);
        }
        ConfigStore::Get().Log("Registered StockingOil SMF sections AND native floating window (lang=%s, win=%p)!",
            ConfigStore::Get().language.c_str(), s_floatingWin);
        return true;
    }
}
