#pragma once
#include <cstdint>
#include <string>
#include <cmath>
#include <algorithm>

struct OilPreset
{
    std::string name = "默认黑丝油光";

    // 光泽与高光 (Direct & Env Specular)
    float fineReflectionGain   = 1.85f;  // 纵向亮带强度 (0 ~ 8)
    float broadReflectionGain  = 0.12f;  // 宽亮面强度 (0 ~ 1)
    float specularGain         = 1.20f;  // 直射高光总强度 (0 ~ 4)
    float environmentGain      = 0.85f;  // 环境反射倍率 (0 ~ 1)
    float fineRoughness        = 0.42f;  // 亮带粗糙度 (0.055 ~ 1)
    float broadRoughness       = 0.55f;  // 宽高光粗糙度 (0.055 ~ 1)
    float fineWeight           = 0.35f;  // 细高光占比 (0 ~ 1)
    float anisotropy           = 0.85f;  // 纤维各向异性 (-0.98 ~ 0.98)
    float fiberRotationDegrees = 0.0f;   // 纤维旋转角度 (-180 ~ 180)
    float nativeSpecular       = 0.045f; // F0 基础反射率 (0 ~ 0.25)
    float smoothness           = 0.25f;  // 原生平滑度参考 (0.1 ~ 0.99)

    // 透肉与暗边增厚 (Beer-Lambert Grazing Opacity)
    float fresnelBaseOpacity   = 0.28f;  // 整条丝袜覆盖感 (0 ~ 1)
    float fresnelOpacity       = 1.00f;  // 覆盖与暗边总量 (0 ~ 1)
    float edgeOpacityStrength  = 1.00f;  // 暗边增厚强度 (0 ~ 1)
    float edgeOpacityPower     = 1.75f;  // 暗边过渡曲线 (0.25 ~ 8)
    float edgeOpacityMaxPath   = 14.0f;  // 边缘最大厚度 (1 ~ 16)
    float frontOpacityScale    = 0.85f;  // 正面基础不透明度 (0 ~ 1)
    float opacityExponent      = 0.70f;  // 基础透明度曲线 (0.3 ~ 2)

    // 底色与细节 (Albedo, Normal, SpecAA)
    float blackDye             = 0.25f;  // 黑色底染比例 (0 ~ 1)
    float baseGain             = 1.10f;  // 贴图颜色亮度 (0.05 ~ 1.5)
    float normalStrength       = 0.50f;  // 法线贴图强度 (0 ~ 1)
    float specularAA           = 1.50f;  // 高光防闪烁强度 (0 ~ 2)
    float alphaReflectionPower = 2.50f;  // 厚薄反射曲线 (0.05 ~ 8)
    float alphaReflectionInfl  = 0.65f;  // 贴图厚薄影响反射 (0 ~ 1)
    float suppressEmission     = 1.00f;  // 压制材质自发光 (0 or 1)

    // 质感增强与浅色适配 (Micro-Weave & Tint-Preserving Beer-Lambert)
    float weaveStrength        = 0.35f;  // 微编织质感强度 (0 ~ 1)
    float weaveScale           = 220.0f; // 编织密度 (40 ~ 600)
    float tintPreserve         = 0.65f;  // 本色增厚比例 (0 ~ 1)
};

// Matches cbuffer StockingOilCB : register(b13) in StockingOil.hlsli (128 bytes = 8 float4)
struct alignas(16) OilCBuffer
{
    float surface[4];        // (Enabled, NormalStrength, BaseGain, OpacityExponent)
    float lobes[4];          // (FineWeight, FineRoughness, BroadRoughness, Anisotropy)
    float optics[4];         // (NativeSpecular, Smoothness, FiberRotationRad, SpecularGain)
    float finish[4];         // (FineReflectionGain, BroadReflectionGain, BlackDye, EnvironmentGain)
    float fabric[4];         // (AlphaReflectionPower, AlphaReflectionInfluence, SpecularAA, SuppressEmission)
    float angleOpacity[4];   // (EdgeOpacityStrength, EdgeOpacityPower, EdgeOpacityMaxPath, FrontOpacityScale)
    float opacityControl[4]; // (FresnelOpacity, FresnelBaseOpacity, HighlightAmount, TimeSec)
    float reserved[4];       // (0, 0, 0, 0)
};
static_assert(sizeof(OilCBuffer) == 128, "OilCBuffer must be 128 bytes");

inline OilCBuffer PackOilCBuffer(const OilPreset& p, bool enabled, float highlightAmount, float timeSec)
{
    OilCBuffer cb{};
    cb.surface[0] = enabled ? 1.0f : 0.0f;
    cb.surface[1] = std::clamp(p.normalStrength, 0.0f, 1.0f);
    cb.surface[2] = std::clamp(p.baseGain, 0.05f, 2.0f);
    cb.surface[3] = std::clamp(p.opacityExponent, 0.25f, 3.0f);

    cb.lobes[0] = std::clamp(p.fineWeight, 0.0f, 1.0f);
    cb.lobes[1] = std::clamp(p.fineRoughness, 0.055f, 1.0f);
    cb.lobes[2] = std::clamp(p.broadRoughness, 0.055f, 1.0f);
    cb.lobes[3] = std::clamp(p.anisotropy, -0.98f, 0.98f);

    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    cb.optics[0] = std::clamp(p.nativeSpecular, 0.0f, 0.25f);
    cb.optics[1] = std::clamp(p.smoothness, 0.1f, 0.99f);
    cb.optics[2] = p.fiberRotationDegrees * kDegToRad;
    cb.optics[3] = std::clamp(p.specularGain, 0.0f, 4.0f);

    cb.finish[0] = std::clamp(p.fineReflectionGain, 0.0f, 8.0f);
    cb.finish[1] = std::clamp(p.broadReflectionGain, 0.0f, 2.0f);
    cb.finish[2] = std::clamp(p.blackDye, 0.0f, 1.0f);
    cb.finish[3] = std::clamp(p.environmentGain, 0.0f, 2.0f);

    cb.fabric[0] = std::clamp(p.alphaReflectionPower, 0.05f, 8.0f);
    cb.fabric[1] = std::clamp(p.alphaReflectionInfl, 0.0f, 1.0f);
    cb.fabric[2] = std::clamp(p.specularAA, 0.0f, 2.0f);
    cb.fabric[3] = (p.suppressEmission >= 0.5f) ? 1.0f : 0.0f;

    cb.angleOpacity[0] = std::clamp(p.edgeOpacityStrength, 0.0f, 1.0f);
    cb.angleOpacity[1] = std::clamp(p.edgeOpacityPower, 0.25f, 8.0f);
    cb.angleOpacity[2] = std::clamp(p.edgeOpacityMaxPath, 1.0f, 16.0f);
    cb.angleOpacity[3] = std::clamp(p.frontOpacityScale, 0.0f, 1.0f);

    cb.opacityControl[0] = std::clamp(p.fresnelOpacity, 0.0f, 1.0f);
    cb.opacityControl[1] = std::clamp(p.fresnelBaseOpacity, 0.0f, 1.0f);
    cb.opacityControl[2] = std::clamp(highlightAmount, 0.0f, 1.0f);
    cb.opacityControl[3] = timeSec;

    cb.reserved[0] = 0.0f; // filled per-draw with isModelSpaceNormal
    cb.reserved[1] = std::clamp(p.weaveStrength, 0.0f, 1.0f);
    cb.reserved[2] = std::clamp(p.weaveScale, 40.0f, 600.0f);
    cb.reserved[3] = std::clamp(p.tintPreserve, 0.0f, 1.0f);

    return cb;
}

struct TargetRule
{
    std::string shapeName;      // Exact or case-insensitive BSGeometry name
    std::string diffuseFilter;  // Optional diffuse texture filename / substring (empty = match any diffuse with this shapeName)
    std::string displayName;    // Optional human-readable ESP armor name for UI display
    std::string presetName;     // Bound preset name
    bool        enabled = true;
};

struct ObservedPart
{
    std::string shapeName;
    std::string armorName;
    std::string diffusePath;
    std::string diffuseFile;
    uint32_t    armorFormID = 0;
    bool        isSkinned = false;
    bool        isBodyOrHair = false;
    bool        isPlayer = false;
    uint64_t    lastSeenFrame = 0;
};
