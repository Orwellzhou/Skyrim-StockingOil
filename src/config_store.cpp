#include "config_store.h"
#include "../external/json/json.hpp"

#include <Windows.h>
#include <algorithm>
#include <fstream>
#include <cstdarg>
#include <cstdio>
#include <filesystem>

using json = nlohmann::json;

ConfigStore& ConfigStore::Get()
{
    static ConfigStore inst;
    return inst;
}

std::string ConfigStore::ToLowerAscii(const std::string& s)
{
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c == '/') c = '\\';
    }
    return out;
}

std::string ConfigStore::ExtractFileName(const std::string& path)
{
    size_t pos = path.find_last_of("\\/");
    if (pos == std::string::npos) return path;
    return path.substr(pos + 1);
}

// Guarantees valid UTF-8 for ImGui & JSON regardless of ESP language (English/Chinese/Japanese/ANSI)
std::string ConfigStore::SanitizeUtf8(const char* raw)
{
    if (!raw || !raw[0]) return {};
    std::string out;
    const unsigned char* s = reinterpret_cast<const unsigned char*>(raw);
    size_t i = 0;
    while (s[i] && out.size() < 240) {
        unsigned char c = s[i];
        if (c < 0x20) {
            ++i;
            continue;
        }
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
        } else if ((c & 0xE0) == 0xC0 && (s[i + 1] & 0xC0) == 0x80) {
            out.push_back(static_cast<char>(s[i]));
            out.push_back(static_cast<char>(s[i + 1]));
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && (s[i + 1] & 0xC0) == 0x80 && (s[i + 2] & 0xC0) == 0x80) {
            out.push_back(static_cast<char>(s[i]));
            out.push_back(static_cast<char>(s[i + 1]));
            out.push_back(static_cast<char>(s[i + 2]));
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && (s[i + 1] & 0xC0) == 0x80 && (s[i + 2] & 0xC0) == 0x80 && (s[i + 3] & 0xC0) == 0x80) {
            out.push_back(static_cast<char>(s[i]));
            out.push_back(static_cast<char>(s[i + 1]));
            out.push_back(static_cast<char>(s[i + 2]));
            out.push_back(static_cast<char>(s[i + 3]));
            i += 4;
        } else {
            // Invalid UTF-8 byte (e.g., raw Latin-1/GBK from unlocalized ESP): replace safely
            out.push_back('?');
            ++i;
        }
    }
    return out;
}

void ConfigStore::InitPaths()
{
    char modulePath[MAX_PATH] = {};
    HMODULE hMod = nullptr;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCSTR>(&ConfigStore::Get),
        &hMod);
    if (hMod) {
        GetModuleFileNameA(hMod, modulePath, MAX_PATH);
    }

    std::filesystem::path dllPath(modulePath);
    std::filesystem::path dir = dllPath.parent_path() / "StockingOil";
    std::filesystem::path langDir = dllPath.parent_path() / "StockingOil Language";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    m_configDir  = dir.string();
    m_langDir    = langDir.string();
    m_configPath = (dir / "config.json").string();
    m_iniPath    = (dllPath.parent_path() / "StockingOil.ini").string();
    m_logPath    = (dir / "StockingOil.log").string();

    // Truncate log on startup
    std::ofstream ofs(m_logPath, std::ios::trunc);
}

void ConfigStore::Log(const char* fmt, ...)
{
    if (m_logPath.empty()) return;
    char buf[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);
    std::ofstream ofs(m_logPath, std::ios::app);
    if (ofs) {
        char ts[64];
        snprintf(ts, sizeof(ts), "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        ofs << ts << buf << "\n";
    }
}

void ConfigStore::EnsureDefaultPresets()
{
    if (!presets.empty()) return;
    bool en = IsEnglish();

    // 1. 经典黑丝油光 / Classic Black Oil
    {
        OilPreset p;
        p.name = en ? "Classic Black Oil" : "经典黑丝油光";
        p.fineReflectionGain   = 2.10f;
        p.broadReflectionGain  = 0.08f;
        p.specularGain         = 1.25f;
        p.environmentGain      = 0.85f;
        p.fineRoughness        = 0.40f;
        p.broadRoughness       = 0.52f;
        p.fineWeight           = 0.35f;
        p.anisotropy           = 0.86f;
        p.fiberRotationDegrees = 0.0f;
        p.nativeSpecular       = 0.045f;
        p.fresnelBaseOpacity   = 0.32f;
        p.fresnelOpacity       = 1.00f;
        p.edgeOpacityStrength  = 1.00f;
        p.edgeOpacityPower     = 1.85f;
        p.edgeOpacityMaxPath   = 15.0f;
        p.frontOpacityScale    = 0.82f;
        p.opacityExponent      = 0.65f;
        p.blackDye             = 0.30f;
        p.baseGain             = 1.15f;
        p.normalStrength       = 0.45f;
        p.specularAA           = 1.60f;
        presets.push_back(p);
    }

    // 2. 超透暗边黑丝 / Sheer Dark-Edge Black
    {
        OilPreset p;
        p.name = en ? "Sheer Dark-Edge Black" : "超透暗边黑丝";
        p.fineReflectionGain   = 1.75f;
        p.broadReflectionGain  = 0.05f;
        p.specularGain         = 1.10f;
        p.environmentGain      = 0.75f;
        p.fineRoughness        = 0.36f;
        p.broadRoughness       = 0.50f;
        p.fineWeight           = 0.38f;
        p.anisotropy           = 0.88f;
        p.fresnelBaseOpacity   = 0.14f;
        p.fresnelOpacity       = 1.00f;
        p.edgeOpacityStrength  = 1.00f;
        p.edgeOpacityPower     = 2.10f;
        p.edgeOpacityMaxPath   = 16.0f;
        p.frontOpacityScale    = 0.65f;
        p.opacityExponent      = 0.85f;
        p.blackDye             = 0.35f;
        p.baseGain             = 1.10f;
        p.normalStrength       = 0.40f;
        p.specularAA           = 1.50f;
        presets.push_back(p);
    }

    // 3. 强油光亮丝 / High-Gloss Wet Look
    {
        OilPreset p;
        p.name = en ? "High-Gloss Wet Look" : "强油光亮丝";
        p.fineReflectionGain   = 3.40f;
        p.broadReflectionGain  = 0.22f;
        p.specularGain         = 1.65f;
        p.environmentGain      = 1.00f;
        p.fineRoughness        = 0.28f;
        p.broadRoughness       = 0.42f;
        p.fineWeight           = 0.45f;
        p.anisotropy           = 0.90f;
        p.nativeSpecular       = 0.065f;
        p.fresnelBaseOpacity   = 0.38f;
        p.fresnelOpacity       = 1.00f;
        p.edgeOpacityStrength  = 1.00f;
        p.edgeOpacityPower     = 1.65f;
        p.edgeOpacityMaxPath   = 14.0f;
        p.frontOpacityScale    = 0.85f;
        p.opacityExponent      = 0.55f;
        p.blackDye             = 0.20f;
        p.baseGain             = 1.20f;
        p.normalStrength       = 0.50f;
        p.specularAA           = 1.80f;
        presets.push_back(p);
    }

    // 4. 肉丝/白丝自然油光 / Natural Nude or White
    {
        OilPreset p;
        p.name = en ? "Natural Nude / White" : "肉丝/白丝自然油光";
        p.fineReflectionGain   = 1.65f;
        p.broadReflectionGain  = 0.12f;
        p.specularGain         = 1.05f;
        p.environmentGain      = 0.85f;
        p.fineRoughness        = 0.44f;
        p.broadRoughness       = 0.55f;
        p.fineWeight           = 0.32f;
        p.anisotropy           = 0.84f;
        p.fresnelBaseOpacity   = 0.20f;
        p.fresnelOpacity       = 0.90f;
        p.edgeOpacityStrength  = 0.85f;
        p.edgeOpacityPower     = 1.60f;
        p.edgeOpacityMaxPath   = 10.0f;
        p.frontOpacityScale    = 0.85f;
        p.opacityExponent      = 0.75f;
        p.blackDye             = 0.00f;
        p.baseGain             = 1.05f;
        p.normalStrength       = 0.45f;
        p.specularAA           = 1.50f;
        presets.push_back(p);
    }

    // 5. 丝绸/缎面服装柔光 / Silk & Satin Garment
    {
        OilPreset p;
        p.name = en ? "Silk / Satin Garment" : "丝绸/缎面服装柔光";
        p.fineReflectionGain   = 1.40f;
        p.broadReflectionGain  = 0.32f;
        p.specularGain         = 1.15f;
        p.environmentGain      = 0.90f;
        p.fineRoughness        = 0.38f;
        p.broadRoughness       = 0.48f;
        p.fineWeight           = 0.40f;
        p.anisotropy           = 0.65f;
        p.nativeSpecular       = 0.05f;
        p.fresnelBaseOpacity   = 0.00f;
        p.fresnelOpacity       = 0.00f;
        p.edgeOpacityStrength  = 0.25f;
        p.edgeOpacityPower     = 1.80f;
        p.frontOpacityScale    = 1.00f;
        p.opacityExponent      = 1.00f;
        p.blackDye             = 0.00f;
        p.baseGain             = 1.02f;
        p.normalStrength       = 0.60f;
        p.specularAA           = 1.40f;
        presets.push_back(p);
    }

    // 6. 漆皮/胶衣高光 / Latex & Gloss Leather
    {
        OilPreset p;
        p.name = en ? "Latex / Gloss Leather" : "漆皮/胶衣高光";
        p.fineReflectionGain   = 2.60f;
        p.broadReflectionGain  = 0.45f;
        p.specularGain         = 1.80f;
        p.environmentGain      = 1.10f;
        p.fineRoughness        = 0.16f;
        p.broadRoughness       = 0.28f;
        p.fineWeight           = 0.55f;
        p.anisotropy           = 0.35f;
        p.nativeSpecular       = 0.08f;
        p.fresnelBaseOpacity   = 0.00f;
        p.fresnelOpacity       = 0.00f;
        p.edgeOpacityStrength  = 0.35f;
        p.edgeOpacityPower     = 2.20f;
        p.frontOpacityScale    = 1.00f;
        p.opacityExponent      = 1.00f;
        p.blackDye             = 0.00f;
        p.baseGain             = 1.00f;
        p.normalStrength       = 0.35f;
        p.specularAA           = 1.80f;
        presets.push_back(p);
    }
}

static json PresetToJson(const OilPreset& p)
{
    return json{
        {"name", p.name},
        {"fineReflectionGain", p.fineReflectionGain},
        {"broadReflectionGain", p.broadReflectionGain},
        {"specularGain", p.specularGain},
        {"environmentGain", p.environmentGain},
        {"fineRoughness", p.fineRoughness},
        {"broadRoughness", p.broadRoughness},
        {"fineWeight", p.fineWeight},
        {"anisotropy", p.anisotropy},
        {"fiberRotationDegrees", p.fiberRotationDegrees},
        {"nativeSpecular", p.nativeSpecular},
        {"smoothness", p.smoothness},
        {"fresnelBaseOpacity", p.fresnelBaseOpacity},
        {"fresnelOpacity", p.fresnelOpacity},
        {"edgeOpacityStrength", p.edgeOpacityStrength},
        {"edgeOpacityPower", p.edgeOpacityPower},
        {"edgeOpacityMaxPath", p.edgeOpacityMaxPath},
        {"frontOpacityScale", p.frontOpacityScale},
        {"opacityExponent", p.opacityExponent},
        {"blackDye", p.blackDye},
        {"baseGain", p.baseGain},
        {"normalStrength", p.normalStrength},
        {"specularAA", p.specularAA},
        {"alphaReflectionPower", p.alphaReflectionPower},
        {"alphaReflectionInfl", p.alphaReflectionInfl},
        {"suppressEmission", p.suppressEmission},
        {"weaveStrength", p.weaveStrength},
        {"weaveScale", p.weaveScale},
        {"tintPreserve", p.tintPreserve},
    };
}

static OilPreset PresetFromJson(const json& j)
{
    OilPreset p;
    p.name                 = j.value("name", p.name);
    p.fineReflectionGain   = j.value("fineReflectionGain", p.fineReflectionGain);
    p.broadReflectionGain  = j.value("broadReflectionGain", p.broadReflectionGain);
    p.specularGain         = j.value("specularGain", p.specularGain);
    p.environmentGain      = j.value("environmentGain", p.environmentGain);
    p.fineRoughness        = j.value("fineRoughness", p.fineRoughness);
    p.broadRoughness       = j.value("broadRoughness", p.broadRoughness);
    p.fineWeight           = j.value("fineWeight", p.fineWeight);
    p.anisotropy           = j.value("anisotropy", p.anisotropy);
    p.fiberRotationDegrees = j.value("fiberRotationDegrees", p.fiberRotationDegrees);
    p.nativeSpecular       = j.value("nativeSpecular", p.nativeSpecular);
    p.smoothness           = j.value("smoothness", p.smoothness);
    p.fresnelBaseOpacity   = j.value("fresnelBaseOpacity", p.fresnelBaseOpacity);
    p.fresnelOpacity       = j.value("fresnelOpacity", p.fresnelOpacity);
    p.edgeOpacityStrength  = j.value("edgeOpacityStrength", p.edgeOpacityStrength);
    p.edgeOpacityPower     = j.value("edgeOpacityPower", p.edgeOpacityPower);
    p.edgeOpacityMaxPath   = j.value("edgeOpacityMaxPath", p.edgeOpacityMaxPath);
    p.frontOpacityScale    = j.value("frontOpacityScale", p.frontOpacityScale);
    p.opacityExponent      = j.value("opacityExponent", p.opacityExponent);
    p.blackDye             = j.value("blackDye", p.blackDye);
    p.baseGain             = j.value("baseGain", p.baseGain);
    p.normalStrength       = j.value("normalStrength", p.normalStrength);
    p.specularAA           = j.value("specularAA", p.specularAA);
    p.alphaReflectionPower = j.value("alphaReflectionPower", p.alphaReflectionPower);
    p.alphaReflectionInfl  = j.value("alphaReflectionInfl", p.alphaReflectionInfl);
    p.suppressEmission     = j.value("suppressEmission", p.suppressEmission);
    p.weaveStrength        = j.value("weaveStrength", p.weaveStrength);
    p.weaveScale           = j.value("weaveScale", p.weaveScale);
    p.tintPreserve         = j.value("tintPreserve", p.tintPreserve);
    return p;
}

int ConfigStore::ParseKeyName(const std::string& raw)
{
    std::string s = ToLowerAscii(raw);
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    if (s.empty() || s == "none" || s == "off") return 0;
    if (s.size() == 1) {
        char c = s[0];
        if (c >= 'a' && c <= 'z') return static_cast<int>(c - 'a' + 'A');
        if (c >= '0' && c <= '9') return static_cast<int>(c);
        if (c == '~' || c == '`') return VK_OEM_3;
        if (c == '-') return VK_OEM_MINUS;
        if (c == '=') return VK_OEM_PLUS;
        if (c == '[') return VK_OEM_4;
        if (c == ']') return VK_OEM_6;
        if (c == ';') return VK_OEM_1;
        if (c == '\'') return VK_OEM_7;
        if (c == ',') return VK_OEM_COMMA;
        if (c == '.') return VK_OEM_PERIOD;
        if (c == '/') return VK_OEM_2;
        if (c == '\\') return VK_OEM_5;
    }
    if (s.size() == 4 && s.rfind("num", 0) == 0 && s[3] >= '0' && s[3] <= '9') {
        return VK_NUMPAD0 + (s[3] - '0');
    }
    if (s == "tab") return VK_TAB;
    if (s == "space") return VK_SPACE;
    if (s == "capslock") return VK_CAPITAL;
    if (s == "f1") return VK_F1;   if (s == "f2") return VK_F2;   if (s == "f3") return VK_F3;
    if (s == "f4") return VK_F4;   if (s == "f5") return VK_F5;   if (s == "f6") return VK_F6;
    if (s == "f7") return VK_F7;   if (s == "f8") return VK_F8;   if (s == "f9") return VK_F9;
    if (s == "f10") return VK_F10; if (s == "f11") return VK_F11; if (s == "f12") return VK_F12;
    if (s == "insert" || s == "ins") return VK_INSERT;
    if (s == "delete" || s == "del") return VK_DELETE;
    if (s == "home") return VK_HOME;
    if (s == "end") return VK_END;
    if (s == "pageup" || s == "pgup") return VK_PRIOR;
    if (s == "pagedown" || s == "pgdn") return VK_NEXT;
    if (s == "pause") return VK_PAUSE;
    if (s == "scrolllock") return VK_SCROLL;
    try {
        int v = std::stoi(s, nullptr, 0);
        if (v >= 0 && v <= 255) return v;
    } catch (...) {}
    return VK_F10;
}

std::string ConfigStore::FormatKeyName(int vk)
{
    if (vk == 0) return "OFF";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return std::string("Num") + static_cast<char>('0' + (vk - VK_NUMPAD0));
    }
    switch (vk) {
        case VK_F1: return "F1"; case VK_F2: return "F2"; case VK_F3: return "F3";
        case VK_F4: return "F4"; case VK_F5: return "F5"; case VK_F6: return "F6";
        case VK_F7: return "F7"; case VK_F8: return "F8"; case VK_F9: return "F9";
        case VK_F10: return "F10"; case VK_F11: return "F11"; case VK_F12: return "F12";
        case VK_INSERT: return "Insert"; case VK_DELETE: return "Delete";
        case VK_HOME: return "Home"; case VK_END: return "End";
        case VK_PRIOR: return "PageUp"; case VK_NEXT: return "PageDown";
        case VK_PAUSE: return "Pause"; case VK_SCROLL: return "ScrollLock";
        case VK_TAB: return "Tab"; case VK_SPACE: return "Space"; case VK_CAPITAL: return "CapsLock";
        default: {
            char buf[32];
            snprintf(buf, sizeof(buf), "0x%02X", vk);
            return buf;
        }
    }
}

void ConfigStore::LoadIniUnlocked()
{
    if (m_iniPath.empty()) return;
    DWORD attr = GetFileAttributesA(m_iniPath.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        SaveIniUnlocked();
        return;
    }
    char keyBuf[64] = {};
    if (GetPrivateProfileStringA("General", "ToggleKey", "", keyBuf, sizeof(keyBuf), m_iniPath.c_str()) > 0) {
        toggleKey = ParseKeyName(keyBuf);
    }
    char langBuf[64] = {};
    if (GetPrivateProfileStringA("General", "Language", "", langBuf, sizeof(langBuf), m_iniPath.c_str()) > 0) {
        std::string raw(langBuf);
        while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) raw.erase(raw.begin());
        while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
        std::string lg = ToLowerAscii(raw);
        if (lg == "en" || lg == "english" || lg == "en_us") {
            language = "en";
        } else if (lg == "zh" || lg == "zh_cn" || lg == "cn" || lg == "chinese") {
            language = "zh_CN";
        } else if (!raw.empty()) {
            language = raw;
        }
    }
    int en = GetPrivateProfileIntA("General", "GlobalEnabled", globalEnabled ? 1 : 0, m_iniPath.c_str());
    globalEnabled = (en != 0);
}

void ConfigStore::SaveIniUnlocked()
{
    if (m_iniPath.empty()) return;
    std::ofstream ofs(m_iniPath, std::ios::trunc);
    if (!ofs) return;
    ofs << "[General]\n";
    ofs << "; Language pack name (matches <Language>.json in SKSE\\Plugins\\StockingOil Language\\)\n";
    ofs << "Language=" << language << "\n";
    ofs << "; Floating panel toggle key (F10, F11, F12, Insert, Home, PageUp, PageDown, or OFF)\n";
    ofs << "ToggleKey=" << FormatKeyName(toggleKey) << "\n";
    ofs << "GlobalEnabled=" << (globalEnabled ? 1 : 0) << "\n";
}

void ConfigStore::ScanLanguagesUnlocked()
{
    availableLanguages.clear();
    auto hasCode = [&](const std::string& code) {
        std::string cl = ToLowerAscii(code);
        for (const auto& info : availableLanguages) {
            if (ToLowerAscii(info.code) == cl) return true;
        }
        return false;
    };

    std::error_code ec;
    if (!m_langDir.empty() && std::filesystem::exists(m_langDir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(m_langDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            auto ext = ToLowerAscii(entry.path().extension().string());
            if (ext != ".json") continue;
            std::string code = entry.path().stem().string();
            if (code.empty() || hasCode(code)) continue;

            std::string disp = code;
            try {
                std::ifstream ifs(entry.path());
                if (ifs.is_open()) {
                    json j;
                    ifs >> j;
                    if (j.is_object() && j.contains("_language_name") && j["_language_name"].is_string()) {
                        std::string n = j["_language_name"].get<std::string>();
                        if (!n.empty()) disp = n;
                    }
                }
            } catch (...) {}

            availableLanguages.push_back(LangInfo{code, disp});
        }
    }

    if (!hasCode("zh_CN")) {
        availableLanguages.push_back(LangInfo{"zh_CN", "中文 (zh_CN)"});
    }
    if (!hasCode("en")) {
        availableLanguages.push_back(LangInfo{"en", "English"});
    }

    std::sort(availableLanguages.begin(), availableLanguages.end(), [](const LangInfo& a, const LangInfo& b) {
        auto prio = [](const std::string& c) {
            if (c == "zh_CN") return 0;
            if (c == "en") return 1;
            return 2;
        };
        int pa = prio(a.code);
        int pb = prio(b.code);
        if (pa != pb) return pa < pb;
        return a.code < b.code;
    });
}

void ConfigStore::LoadLanguageUnlocked(const std::string& code)
{
    language = code.empty() ? "zh_CN" : code;
    langStrings.clear();

    if (m_langDir.empty()) return;
    std::error_code ec;
    if (!std::filesystem::exists(m_langDir, ec)) {
        Log("Language folder not found (%s); using built-in strings for '%s'.", m_langDir.c_str(), language.c_str());
        return;
    }

    std::filesystem::path target = std::filesystem::path(m_langDir) / (language + ".json");
    if (!std::filesystem::exists(target, ec)) {
        // Case-insensitive stem fallback
        std::string targetL = ToLowerAscii(language);
        for (const auto& entry : std::filesystem::directory_iterator(m_langDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            if (ToLowerAscii(entry.path().extension().string()) != ".json") continue;
            if (ToLowerAscii(entry.path().stem().string()) == targetL) {
                target = entry.path();
                break;
            }
        }
    }

    if (!std::filesystem::exists(target, ec)) {
        Log("Language pack '%s.json' not found in '%s'; using built-in strings.", language.c_str(), m_langDir.c_str());
        return;
    }

    try {
        std::ifstream ifs(target);
        if (!ifs.is_open()) return;
        json j;
        ifs >> j;
        if (j.is_object()) {
            for (auto it = j.begin(); it != j.end(); ++it) {
                if (it.key() == "_language_name") continue;
                if (it.value().is_string()) {
                    langStrings[it.key()] = it.value().get<std::string>();
                }
            }
        }
        Log("Loaded %zu UI strings from language pack: %s", langStrings.size(), target.string().c_str());
    } catch (const std::exception& e) {
        Log("ERROR parsing language pack %s: %s", target.string().c_str(), e.what());
    }
}

void ConfigStore::SetLanguageUnlocked(const std::string& code)
{
    LoadLanguageUnlocked(code);
}

const char* ConfigStore::T(const char* key, const char* zhFallback, const char* enFallback) const
{
    if (key) {
        auto it = langStrings.find(key);
        if (it != langStrings.end() && !it->second.empty()) {
            return it->second.c_str();
        }
    }
    return IsEnglish() ? enFallback : zhFallback;
}

std::string ConfigStore::GetCurrentLanguageDisplayName() const
{
    std::string curL = ToLowerAscii(language);
    for (const auto& info : availableLanguages) {
        if (ToLowerAscii(info.code) == curL) {
            return info.displayName;
        }
    }
    return language;
}

bool ConfigStore::Load()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    presets.clear();
    rules.clear();

    // Load INI & language packs first so language is known before creating default presets!
    LoadIniUnlocked();
    ScanLanguagesUnlocked();
    LoadLanguageUnlocked(language);

    std::ifstream ifs(m_configPath);
    if (!ifs.is_open()) {
        EnsureDefaultPresets();
        Log("Config not found, creating default config at %s", m_configPath.c_str());
        json root;
        root["globalEnabled"] = globalEnabled;
        root["toggleKey"] = toggleKey;
        root["presets"] = json::array();
        for (const auto& p : presets) root["presets"].push_back(PresetToJson(p));
        root["rules"] = json::array();
        std::ofstream ofs(m_configPath);
        if (ofs) ofs << root.dump(2);
        return true;
    }

    try {
        json root;
        ifs >> root;
        globalEnabled    = root.value("globalEnabled", true);
        playerOnlyEffect = root.value("playerOnlyEffect", false);
        toggleKey        = root.value("toggleKey", 0x79);

        if (root.contains("presets") && root["presets"].is_array()) {
            for (const auto& item : root["presets"]) {
                presets.push_back(PresetFromJson(item));
            }
        }
        if (root.contains("rules") && root["rules"].is_array()) {
            for (const auto& item : root["rules"]) {
                TargetRule r;
                r.shapeName     = item.value("shapeName", "");
                r.diffuseFilter = item.value("diffuseFilter", "");
                r.displayName   = item.value("displayName", "");
                r.presetName    = item.value("presetName", "");
                r.enabled       = item.value("enabled", true);
                if (!r.shapeName.empty()) {
                    rules.push_back(std::move(r));
                }
            }
        }
        EnsureDefaultPresets();
        // INI overrides ToggleKey / GlobalEnabled so user edits to StockingOilSKSE.ini always take effect
        LoadIniUnlocked();
        LoadLanguageUnlocked(language);
        Log("Loaded %zu presets and %zu target rules (ToggleKey=%s, Lang=%s).",
            presets.size(), rules.size(), FormatKeyName(toggleKey).c_str(), language.c_str());
        return true;
    } catch (const std::exception& e) {
        Log("ERROR parsing config.json: %s", e.what());
        EnsureDefaultPresets();
        LoadIniUnlocked();
        return false;
    }
}

bool ConfigStore::Save()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    EnsureDefaultPresets();
    SaveIniUnlocked();

    json root;
    root["globalEnabled"]    = globalEnabled;
    root["playerOnlyEffect"] = playerOnlyEffect;
    root["toggleKey"]        = toggleKey;

    root["presets"] = json::array();
    for (const auto& p : presets) {
        root["presets"].push_back(PresetToJson(p));
    }

    root["rules"] = json::array();
    for (const auto& r : rules) {
        root["rules"].push_back(json{
            {"shapeName", r.shapeName},
            {"diffuseFilter", r.diffuseFilter},
            {"displayName", r.displayName},
            {"presetName", r.presetName},
            {"enabled", r.enabled},
        });
    }

    std::ofstream ofs(m_configPath, std::ios::trunc);
    if (!ofs) {
        Log("ERROR failed to save config to %s", m_configPath.c_str());
        return false;
    }
    ofs << root.dump(2);
    Log("Saved %zu presets and %zu target rules.", presets.size(), rules.size());
    return true;
}

OilPreset* ConfigStore::FindPreset(const std::string& name)
{
    for (auto& p : presets) {
        if (p.name == name) return &p;
    }
    return presets.empty() ? nullptr : &presets[0];
}

TargetRule* ConfigStore::FindRule(const std::string& shapeName, const std::string& diffusePath)
{
    std::string shapeL = ToLowerAscii(shapeName);
    std::string diffL  = ToLowerAscii(diffusePath);
    std::string fileL  = ToLowerAscii(ExtractFileName(diffusePath));

    for (auto& r : rules) {
        if (ToLowerAscii(r.shapeName) != shapeL) continue;
        if (r.diffuseFilter.empty()) return &r;
        std::string filtL = ToLowerAscii(r.diffuseFilter);
        if (fileL == filtL || diffL.find(filtL) != std::string::npos) {
            return &r;
        }
    }
    return nullptr;
}

const OilPreset* ConfigStore::MatchRuleAndPreset(const std::string& shapeName, const std::string& diffusePath, bool isPlayer, bool& outHighlighted)
{
    outHighlighted = false;

    std::string shapeL = ToLowerAscii(shapeName);
    std::string fileL  = ToLowerAscii(ExtractFileName(diffusePath));

    if (!highlightShape.empty() && ToLowerAscii(highlightShape) == shapeL) {
        if (highlightDiffuse.empty() || ToLowerAscii(highlightDiffuse) == fileL) {
            outHighlighted = true;
        }
    }

    if (!globalEnabled || previewCompareDisable) {
        return nullptr;
    }

    if (playerOnlyEffect && !isPlayer) {
        return nullptr;
    }

    TargetRule* r = FindRule(shapeName, diffusePath);
    if (!r || !r->enabled) {
        return nullptr;
    }
    return FindPreset(r->presetName);
}
