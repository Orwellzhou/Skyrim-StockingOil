#include "ui_menu.h"
#include "config_store.h"
#include "../external/imgui/imgui.h"

#include <Windows.h>
#include <algorithm>
#include <vector>
#include <string>
#include <cstdio>

namespace UIMenu
{
    static bool s_open = false;
    static bool s_waitingForKey = false;
    static bool s_skinnedOnly = true;
    static char s_searchBuf[128] = "";
    static char s_newPresetName[128] = "";
    static std::string s_selectedPresetName;
    static std::string s_statusMessage;
    static float s_statusTimer = 0.0f;

    bool IsOpen() { return s_open; }
    void Toggle() { SetOpen(!s_open); }
    bool IsWaitingForKeyBind() { return s_open && s_waitingForKey; }

    const char* GetKeyName(int vkCode)
    {
        static char buf[64];
        if (vkCode == 0) return "OFF";
        if (vkCode >= 'A' && vkCode <= 'Z') {
            buf[0] = static_cast<char>(vkCode);
            buf[1] = '\0';
            return buf;
        }
        if (vkCode >= '0' && vkCode <= '9') {
            buf[0] = static_cast<char>(vkCode);
            buf[1] = '\0';
            return buf;
        }
        if (vkCode >= VK_NUMPAD0 && vkCode <= VK_NUMPAD9) {
            snprintf(buf, sizeof(buf), "Num%d", vkCode - VK_NUMPAD0);
            return buf;
        }
        switch (vkCode) {
            case VK_F1: return "F1"; case VK_F2: return "F2"; case VK_F3: return "F3";
            case VK_F4: return "F4"; case VK_F5: return "F5"; case VK_F6: return "F6";
            case VK_F7: return "F7"; case VK_F8: return "F8"; case VK_F9: return "F9";
            case VK_F10: return "F10"; case VK_F11: return "F11"; case VK_F12: return "F12";
            case VK_INSERT: return "Insert"; case VK_DELETE: return "Delete";
            case VK_HOME: return "Home"; case VK_END: return "End";
            case VK_PRIOR: return "PageUp"; case VK_NEXT: return "PageDown";
            case VK_PAUSE: return "Pause"; case VK_SCROLL: return "ScrollLock";
            case VK_TAB: return "Tab"; case VK_SPACE: return "Space";
            case VK_CAPITAL: return "CapsLock";
            case VK_OEM_3: return "~";
            case VK_OEM_MINUS: return "-"; case VK_OEM_PLUS: return "=";
            case VK_OEM_4: return "["; case VK_OEM_6: return "]";
            case VK_OEM_1: return ";"; case VK_OEM_7: return "'";
            case VK_OEM_COMMA: return ","; case VK_OEM_PERIOD: return ".";
            case VK_OEM_2: return "/"; case VK_OEM_5: return "\\";
            default: {
                UINT sc = MapVirtualKeyA(static_cast<UINT>(vkCode), MAPVK_VK_TO_VSC);
                if (GetKeyNameTextA(static_cast<LONG>(sc << 16), buf, sizeof(buf)) > 0) {
                    return buf;
                }
                snprintf(buf, sizeof(buf), "0x%02X", vkCode);
                return buf;
            }
        }
    }

    void OnKeyBindCaptured(int vkCode)
    {
        s_waitingForKey = false;
        if (vkCode == VK_ESCAPE) {
            s_statusMessage = "已取消修改快捷键";
            s_statusTimer   = 2.5f;
            return;
        }
        auto& store = ConfigStore::Get();
        {
            std::lock_guard<std::mutex> lock(store.Mutex());
            store.toggleKey = vkCode;
        }
        store.Save();
        s_statusMessage = std::string("快捷键已修改并保存为: ") + GetKeyName(vkCode);
        s_statusTimer   = 3.5f;
    }

    void SetOpen(bool open)
    {
        s_open = open;
        if (!s_open) {
            s_waitingForKey = false;
            auto& store = ConfigStore::Get();
            std::lock_guard<std::mutex> lock(store.Mutex());
            store.highlightShape.clear();
            store.highlightDiffuse.clear();
        }
    }

    void InitializeFonts()
    {
        ImGuiIO& io = ImGui::GetIO();
        const char* fontCandidates[] = {
            "C:\\Windows\\Fonts\\msyh.ttc",
            "C:\\Windows\\Fonts\\msyh.ttf",
            "C:\\Windows\\Fonts\\simhei.ttf",
            "C:\\Windows\\Fonts\\simsun.ttc",
        };
        ImFont* loaded = nullptr;
        for (const char* path : fontCandidates) {
            DWORD attr = GetFileAttributesA(path);
            if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                loaded = io.Fonts->AddFontFromFileTTF(path, 17.0f, nullptr, io.Fonts->GetGlyphRangesChineseFull());
                if (loaded) {
                    ConfigStore::Get().Log("Loaded Chinese UI font: %s", path);
                    break;
                }
            }
        }
        if (!loaded) {
            io.Fonts->AddFontDefault();
            ConfigStore::Get().Log("Fallback to default ImGui font.");
        }

        // Clean dark theme
        ImGui::StyleColorsDark();
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowRounding = 6.0f;
        st.FrameRounding  = 4.0f;
        st.GrabRounding   = 4.0f;
        st.WindowPadding  = ImVec2(12, 10);
        st.ItemSpacing    = ImVec2(8, 6);
    }

    static void SetStatus(const std::string& msg)
    {
        s_statusMessage = msg;
        s_statusTimer   = 3.5f;
    }

    static void DrawSliderWithReset(const char* label, float* v, float vmin, float vmax, float defVal, const char* fmt = "%.3f", const char* tip = nullptr)
    {
        ImGui::SliderFloat(label, v, vmin, vmax, fmt);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            *v = defVal;
        }
        if (tip && ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(tip);
            ImGui::TextDisabled("右键点击滑条可恢复默认值 (%.3f)", defVal);
            ImGui::EndTooltip();
        }
    }

    void Render()
    {
        if (!s_open) return;

        auto& store = ConfigStore::Get();
        std::lock_guard<std::mutex> lock(store.Mutex());

        // Reset hover highlight each frame before drawing list
        store.highlightShape.clear();
        store.highlightDiffuse.clear();

        if (s_selectedPresetName.empty() && !store.presets.empty()) {
            s_selectedPresetName = store.presets[0].name;
        }

        ImGui::SetNextWindowSize(ImVec2(940, 660), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(60, 60), ImGuiCond_FirstUseEver);

        bool keepOpen = s_open;
        char titleBuf[160];
        snprintf(titleBuf, sizeof(titleBuf), "丝袜油光着色器 (StockingOil SKSE 1.0)  [%s 开关面板]###StockingOilMain", GetKeyName(store.toggleKey));
        if (!ImGui::Begin(titleBuf, &keepOpen, ImGuiWindowFlags_NoCollapse)) {
            ImGui::End();
            if (!keepOpen) SetOpen(false);
            return;
        }
        if (!keepOpen) {
            ImGui::End();
            SetOpen(false);
            return;
        }

        // Top toolbar
        ImGui::Checkbox("总开关", &store.globalEnabled);
        ImGui::SameLine();
        ImGui::Checkbox("临时关闭对比", &store.previewCompareDisable);
        ImGui::SameLine();
        bool wantSave = ImGui::Button("保存全部配置");

        ImGui::SameLine();
        bool wantReload = ImGui::Button("重载配置");

        ImGui::SameLine();
        if (s_waitingForKey) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.35f, 0.1f, 1.0f));
            if (ImGui::Button("请按任意键... (Esc取消)")) {
                s_waitingForKey = false;
            }
            ImGui::PopStyleColor();
        } else {
            char keyBtn[64];
            snprintf(keyBtn, sizeof(keyBtn), "改快捷键: [%s]", GetKeyName(store.toggleKey));
            if (ImGui::Button(keyBtn)) {
                s_waitingForKey = true;
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("清空扫描")) {
            store.observedParts.clear();
            SetStatus("已清空扫描列表，转动镜头即可重新收集");
        }

        if (s_statusTimer > 0.0f) {
            s_statusTimer -= ImGui::GetIO().DeltaTime;
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.55f, 1.0f), "  %s", s_statusMessage.c_str());
        }

        ImGui::Separator();

        // Two-column layout
        float availW = ImGui::GetContentRegionAvail().x;
        float leftW  = std::max(340.0f, availW * 0.44f);

        // ==================== LEFT PANE: LIVE PARTS & RULES ====================
        ImGui::BeginChild("LeftPane", ImVec2(leftW, 0), true);
        {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "第一步：在下面勾选你的丝袜部件");
            ImGui::TextDisabled("鼠标移到部件名字上，游戏里对应部位会闪青色光！");
            ImGui::Checkbox("仅显示人物服装/蒙皮部件 (推荐)", &s_skinnedOnly);
            ImGui::InputTextWithHint("##search", "搜索部件名或贴图名 (如 stock / panty / leg)...", s_searchBuf, sizeof(s_searchBuf));

            std::string searchL = ConfigStore::ToLowerAscii(s_searchBuf);

            // Collect recent observed parts (seen within last 120 frames)
            std::vector<ObservedPart> parts;
            parts.reserve(store.observedParts.size());
            for (const auto& kv : store.observedParts) {
                const auto& op = kv.second;
                if (store.currentFrame > op.lastSeenFrame + 180) continue;
                if (s_skinnedOnly && !op.isSkinned) continue;
                if (!searchL.empty()) {
                    if (ConfigStore::ToLowerAscii(op.shapeName).find(searchL) == std::string::npos &&
                        ConfigStore::ToLowerAscii(op.diffuseFile).find(searchL) == std::string::npos) {
                        continue;
                    }
                }
                parts.push_back(op);
            }
            std::sort(parts.begin(), parts.end(), [](const ObservedPart& a, const ObservedPart& b) {
                return a.shapeName < b.shapeName;
            });

            ImGui::Text("当前画面检测到的部件 (%zu 个)：", parts.size());
            ImGui::BeginChild("ObservedList", ImVec2(0, 260), true);
            for (size_t i = 0; i < parts.size(); ++i) {
                const auto& op = parts[i];
                ImGui::PushID(static_cast<int>(i));

                TargetRule* existing = store.FindRule(op.shapeName, op.diffusePath);
                bool isEnabled = (existing != nullptr && existing->enabled);

                if (ImGui::Checkbox("##en", &isEnabled)) {
                    if (isEnabled) {
                        if (existing) {
                            existing->enabled = true;
                            s_selectedPresetName = existing->presetName;
                        } else {
                            TargetRule r;
                            r.shapeName     = op.shapeName;
                            r.diffuseFilter = op.diffuseFile;
                            r.presetName    = s_selectedPresetName.empty() && !store.presets.empty()
                                                  ? store.presets[0].name
                                                  : s_selectedPresetName;
                            r.enabled       = true;
                            store.rules.push_back(r);
                        }
                        SetStatus("已为部件开启油光: " + op.shapeName);
                    } else if (existing) {
                        existing->enabled = false;
                        SetStatus("已关闭部件油光: " + op.shapeName);
                    }
                }

                ImGui::SameLine();
                std::string label = op.shapeName;
                if (!op.diffuseFile.empty()) {
                    label += "  [" + op.diffuseFile + "]";
                }
                bool sel = (existing != nullptr && existing->enabled);
                if (ImGui::Selectable(label.c_str(), sel)) {
                    if (existing) {
                        s_selectedPresetName = existing->presetName;
                    }
                }
                if (ImGui::IsItemHovered()) {
                    store.highlightShape   = op.shapeName;
                    store.highlightDiffuse = op.diffuseFile;
                    ImGui::BeginTooltip();
                    ImGui::Text("部件名 (Shape): %s", op.shapeName.c_str());
                    ImGui::Text("贴图路径: %s", op.diffusePath.empty() ? "(无)" : op.diffusePath.c_str());
                    ImGui::TextColored(ImVec4(0.3f, 1.0f, 1.0f, 1.0f), "已在游戏画面中青色高亮此部件");
                    ImGui::EndTooltip();
                }

                ImGui::PopID();
            }
            ImGui::EndChild();

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.4f, 1.0f), "已保存的丝袜规则 (%zu 条)：", store.rules.size());

            ImGui::BeginChild("RulesList", ImVec2(0, 0), true);
            int deleteIdx = -1;
            for (size_t i = 0; i < store.rules.size(); ++i) {
                auto& r = store.rules[i];
                ImGui::PushID(10000 + static_cast<int>(i));

                ImGui::Checkbox("##ren", &r.enabled);
                ImGui::SameLine();

                std::string rlabel = r.shapeName + " -> " + r.presetName;
                if (ImGui::Selectable(rlabel.c_str(), false, 0, ImVec2(ImGui::GetContentRegionAvail().x - 48.0f, 0))) {
                    s_selectedPresetName = r.presetName;
                }
                if (ImGui::IsItemHovered()) {
                    store.highlightShape   = r.shapeName;
                    store.highlightDiffuse = r.diffuseFilter;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("删除")) {
                    deleteIdx = static_cast<int>(i);
                }

                // Quick preset rebind dropdown per rule on next line if needed
                ImGui::PopID();
            }
            if (deleteIdx >= 0) {
                store.rules.erase(store.rules.begin() + deleteIdx);
                SetStatus("已删除规则");
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // ==================== RIGHT PANE: PRESET SLIDERS ====================
        ImGui::BeginChild("RightPane", ImVec2(0, 0), true);
        {
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "第二步：拖动滑条实时调油光效果");

            OilPreset* activePreset = store.FindPreset(s_selectedPresetName);
            if (!activePreset && !store.presets.empty()) {
                activePreset = &store.presets[0];
                s_selectedPresetName = activePreset->name;
            }

            if (activePreset) {
                // Preset selector
                if (ImGui::BeginCombo("当前编辑预设", activePreset->name.c_str())) {
                    for (auto& p : store.presets) {
                        bool isSel = (p.name == activePreset->name);
                        if (ImGui::Selectable(p.name.c_str(), isSel)) {
                            s_selectedPresetName = p.name;
                            activePreset = &p;
                        }
                    }
                    ImGui::EndCombo();
                }

                // Apply current preset to all enabled rules button (convenience for single-stocking tweaking)
                ImGui::InputTextWithHint("##newp", "输入新预设名称...", s_newPresetName, sizeof(s_newPresetName));
                ImGui::SameLine();
                if (ImGui::Button("复制为新预设")) {
                    std::string nn(s_newPresetName);
                    if (!nn.empty()) {
                        OilPreset copy = *activePreset;
                        copy.name = nn;
                        store.presets.push_back(copy);
                        s_selectedPresetName = nn;
                        activePreset = &store.presets.back();
                        s_newPresetName[0] = '\0';
                        SetStatus("已创建新预设: " + nn);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("套用到全部已勾选丝袜")) {
                    for (auto& r : store.rules) {
                        if (r.enabled) r.presetName = activePreset->name;
                    }
                    SetStatus("已将当前预设绑定到所有已启用丝袜");
                }

                ImGui::Separator();

                OilPreset defVal;
                if (ImGui::CollapsingHeader("油光亮带与高光反射", ImGuiTreeNodeFlags_DefaultOpen)) {
                    DrawSliderWithReset("纵向亮带强度", &activePreset->fineReflectionGain, 0.0f, 8.0f, defVal.fineReflectionGain, "%.2f", "顺着腿部纤维方向的细长油光亮带强度，越大越油亮");
                    DrawSliderWithReset("宽亮面强度", &activePreset->broadReflectionGain, 0.0f, 1.0f, defVal.broadReflectionGain, "%.2f", "大面积柔和反光，调低可减少塑料感");
                    DrawSliderWithReset("直射高光总强度", &activePreset->specularGain, 0.0f, 4.0f, defVal.specularGain, "%.2f", "太阳光/室内灯光照射下的总油光倍率");
                    DrawSliderWithReset("环境反射倍率", &activePreset->environmentGain, 0.0f, 1.5f, defVal.environmentGain, "%.2f", "环境光/天空反射的保留比例");
                    DrawSliderWithReset("亮带粗糙度", &activePreset->fineRoughness, 0.055f, 1.0f, defVal.fineRoughness, "%.3f", "越小亮带越细越锐利，越大越柔和");
                    DrawSliderWithReset("宽高光粗糙度", &activePreset->broadRoughness, 0.055f, 1.0f, defVal.broadRoughness, "%.3f", "宽反光面的扩散范围");
                    DrawSliderWithReset("细高光占比", &activePreset->fineWeight, 0.0f, 1.0f, defVal.fineWeight, "%.2f", "细亮带与宽亮面的比例");
                    DrawSliderWithReset("纤维各向异性", &activePreset->anisotropy, -0.98f, 0.98f, defVal.anisotropy, "%.2f", "决定亮带拉长方向和拉长程度，一般 0.8~0.92 效果最好");
                    DrawSliderWithReset("纤维旋转角度", &activePreset->fiberRotationDegrees, -180.0f, 180.0f, defVal.fiberRotationDegrees, "%.1f°", "如果某件丝袜的亮带变成横向了，把它调成 90° 即可变成纵向！");
                    DrawSliderWithReset("基础反射率 (F0)", &activePreset->nativeSpecular, 0.0f, 0.25f, defVal.nativeSpecular, "%.3f", "尼龙丝袜的菲涅尔基准反射率");
                }

                if (ImGui::CollapsingHeader("透肉质感与暗边增厚", ImGuiTreeNodeFlags_DefaultOpen)) {
                    DrawSliderWithReset("整条丝袜覆盖感", &activePreset->fresnelBaseOpacity, 0.0f, 1.0f, defVal.fresnelBaseOpacity, "%.2f", "整条丝袜的额外不透明覆盖，越大越厚实");
                    DrawSliderWithReset("覆盖与暗边总量", &activePreset->fresnelOpacity, 0.0f, 1.0f, defVal.fresnelOpacity, "%.2f", "0=完全保留原版透明度，1=完全启用丝袜透肉暗边");
                    DrawSliderWithReset("暗边增厚强度", &activePreset->edgeOpacityStrength, 0.0f, 1.0f, defVal.edgeOpacityStrength, "%.2f", "腿部边缘侧面变实变黑的强度");
                    DrawSliderWithReset("暗边过渡曲线", &activePreset->edgeOpacityPower, 0.25f, 8.0f, defVal.edgeOpacityPower, "%.2f", "越高边缘黑边越窄越陡，推荐 1.5~2.5");
                    DrawSliderWithReset("边缘最大厚度", &activePreset->edgeOpacityMaxPath, 1.0f, 16.0f, defVal.edgeOpacityMaxPath, "%.1f", "边缘光程上限，越高边缘越实");
                    DrawSliderWithReset("正面基础不透明度", &activePreset->frontOpacityScale, 0.0f, 1.0f, defVal.frontOpacityScale, "%.2f", "正面直视时的透肉程度，调低正面更透肉");
                    DrawSliderWithReset("基础透明度曲线", &activePreset->opacityExponent, 0.3f, 2.0f, defVal.opacityExponent, "%.2f", "小于 1 更不透，大于 1 更通透");
                }

                if (ImGui::CollapsingHeader("底色、法线与防闪烁", ImGuiTreeNodeFlags_DefaultOpen)) {
                    DrawSliderWithReset("黑色底染比例", &activePreset->blackDye, 0.0f, 1.0f, defVal.blackDye, "%.2f", "把丝袜底色染黑（彩色/肉丝请设为 0）");
                    DrawSliderWithReset("本色增厚比例", &activePreset->tintPreserve, 0.0f, 1.0f, defVal.tintPreserve, "%.2f", "边缘增厚时保留丝袜原本颜色（解决白丝/彩丝边缘发灰发脏）");
                    DrawSliderWithReset("微编织质感强度", &activePreset->weaveStrength, 0.0f, 1.0f, defVal.weaveStrength, "%.2f", "程序化尼龙经纬微法线与漫反射微凹凸（改善低质感贴图）");
                    DrawSliderWithReset("编织密度", &activePreset->weaveScale, 40.0f, 600.0f, defVal.weaveScale, "%.0f", "微编织纹理平铺密度（数值越大织纹越细腻）");
                    DrawSliderWithReset("贴图颜色亮度", &activePreset->baseGain, 0.05f, 1.5f, defVal.baseGain, "%.2f", "原贴图颜色的整体明暗倍率");
                    DrawSliderWithReset("法线贴图强度", &activePreset->normalStrength, 0.0f, 1.0f, defVal.normalStrength, "%.2f", "降低法线强度可让丝袜表面更顺滑");
                    DrawSliderWithReset("高光防闪烁强度", &activePreset->specularAA, 0.0f, 2.0f, defVal.specularAA, "%.2f", "抑制远处或斜视角的高光锯齿闪烁");
                    DrawSliderWithReset("厚薄反射曲线", &activePreset->alphaReflectionPower, 0.05f, 8.0f, defVal.alphaReflectionPower, "%.2f", "贴图透明度对油光强度的衰减曲线");
                    DrawSliderWithReset("贴图厚薄影响反射", &activePreset->alphaReflectionInfl, 0.0f, 1.0f, defVal.alphaReflectionInfl, "%.2f", "破洞/蕾丝透明区域自动减弱油光");
                }
            }
        }
        ImGui::EndChild();

        ImGui::End();

        // Execute save/reload outside lock
        if (wantSave || wantReload) {
            store.Mutex().unlock();
            if (wantSave) {
                if (store.Save()) SetStatus("已保存到 config.json！");
                else SetStatus("保存失败，请查看日志");
            }
            if (wantReload) {
                store.Load();
                SetStatus("已重新加载 config.json！");
            }
            store.Mutex().lock();
        }
    }
}
