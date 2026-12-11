// StockingOilStandalone - 100% Independent D3D11 Pixel Shader Overlay
// Works on Vanilla Skyrim SE/AE, ENB, Community Shaders, and Open Shaders!
// Reads Skyrim's native BSLightingShader VS output (TEXCOORD0..3, POSITION1),
// native textures (t0=Diffuse, t1=Normal), and native PerGeometry cb2 (DirLight, Ambient, PointLights).

Texture2D<float4> TexColorSampler      : register(t0);
Texture2D<float4> TexNormalSampler     : register(t1);
Texture2D<float4> TexShadowMaskSampler : register(t14);

SamplerState SampColorSampler  : register(s0);
SamplerState SampNormalSampler : register(s1);

// Native Skyrim SE/AE BSLightingShader PerGeometry constant buffer (bound by game engine)
cbuffer PerGeometry : register(b2)
{
    float3 DirLightDirection                  : packoffset(c0);
    float3 DirLightColor                      : packoffset(c1);
    float4 ShadowLightMaskSelect              : packoffset(c2);
    float4 MaterialData                       : packoffset(c3);
    float  AlphaTestRef                       : packoffset(c4);
    float3 EmitColor                          : packoffset(c4.y);
    float4 ProjectedUVParams                  : packoffset(c6);
    float4 SSRParams                          : packoffset(c7);
    float4 WorldMapOverlayParametersPS        : packoffset(c8);
    float4 ProjectedUVParams2                 : packoffset(c9);
    float4 ProjectedUVParams3                 : packoffset(c10);
    row_major float3x4 DirectionalAmbient     : packoffset(c11);
    float4 AmbientSpecularTintAndFresnelPower : packoffset(c14);
    float4 PointLightPosition[7]              : packoffset(c15);
    float4 PointLightColor[7]                 : packoffset(c22);
    float2 NumLightNumShadowLight             : packoffset(c29);
};

// Bound by StockingOilStandalone.dll in DrawIndexed overlay pass
cbuffer StockingOilCB : register(b13)
{
    float4 OilSurface;         // x=Enabled, y=NormalStrength, z=BaseGain, w=OpacityExponent
    float4 OilLobes;           // x=FineWeight, y=FineRoughness, z=BroadRoughness, w=Anisotropy
    float4 OilOptics;          // x=NativeSpecular(F0), y=Smoothness, z=FiberRotationRad, w=SpecularGain
    float4 OilFinish;          // x=FineReflectionGain, y=BroadReflectionGain, z=BlackDye, w=EnvironmentGain
    float4 OilFabric;          // x=AlphaReflectionPower, y=AlphaReflectionInfluence, z=SpecularAA, w=SuppressEmission
    float4 OilAngleOpacity;    // x=EdgeOpacityStrength, y=EdgeOpacityPower, z=EdgeOpacityMaxPath, w=FrontOpacityScale
    float4 OilOpacityControl;  // x=FresnelOpacity, y=FresnelBaseOpacity, z=HighlightAmount, w=TimeSec
    float4 OilReserved;        // x=IsModelSpaceNormal, y=WeaveStrength, z=WeaveScale, w=TintPreserve
};

struct PS_INPUT
{
    float4 Position      : SV_POSITION0;
    float2 TexCoord0     : TEXCOORD0;
    float3 TBN0          : TEXCOORD1;
    float3 TBN1          : TEXCOORD2;
    float3 TBN2          : TEXCOORD3;
    float4 WorldPosition : POSITION1;
};

static const float PI = 3.14159265359;

float3 SafeNormalize(float3 v, float3 fallback)
{
    float lenSq = dot(v, v);
    return (lenSq > 1e-10 && lenSq < 1e20) ? (v * rsqrt(lenSq)) : fallback;
}

float EvalAnisoGGX(float NdotH, float TdotH, float BdotH, float NdotV, float TdotV, float BdotV, float NdotL, float TdotL, float BdotL, float2 aXY)
{
    float2 hScaled = float2(TdotH, BdotH) / aXY;
    float denom = NdotH * NdotH + dot(hScaled, hScaled);
    float D = 1.0 / max(PI * aXY.x * aXY.y * denom * denom, 1e-6);

    float lambdaV = NdotL * length(float3(TdotV * aXY.x, BdotV * aXY.y, NdotV));
    float lambdaL = NdotV * length(float3(TdotL * aXY.x, BdotL * aXY.y, NdotL));
    float V = 0.5 / max(lambdaV + lambdaL, 1e-6);

    return D * V;
}

struct SpecParams
{
    float2 aBroadXY;
    float2 aFineXY;
    float  F0;
    float  broadCoeff;
    float  fineCoeff;
    float  specScale;
};

SpecParams BuildSpecParams(float2 specAAVar, float rawAlpha)
{
    SpecParams sp;
    // OilOptics.y (Smoothness, default 0.25) modulates effective roughness around baseline
    float smoothFactor = clamp(1.0 - (OilOptics.y - 0.25) * 0.45, 0.45, 1.25);
    float rFine  = clamp(OilLobes.y * smoothFactor, 0.055, 1.0);
    float rBroad = clamp(OilLobes.z * smoothFactor, 0.055, 1.0);
    float aniso  = clamp(OilLobes.w, -0.98, 0.98);

    float aBroad = rBroad * rBroad;
    sp.aBroadXY  = min(sqrt(aBroad * aBroad + specAAVar), 1.0);

    float aFine     = rFine * rFine;
    float2 aFineRaw = max(aFine * float2(1.0 + aniso, 1.0 - aniso), 0.02);
    sp.aFineXY      = min(sqrt(aFineRaw * aFineRaw + specAAVar), 1.0);

    sp.F0 = saturate(OilOptics.x);

    float fineWeight = saturate(OilLobes.x);
    sp.broadCoeff    = (1.0 - fineWeight) * max(OilFinish.y, 0.0);
    sp.fineCoeff     = fineWeight * max(OilFinish.x, 0.0);

    float aPow      = max(OilFabric.x, 0.05);
    float aInfl     = saturate(OilFabric.y);
    float alphaMask = lerp(1.0, pow(saturate(rawAlpha), aPow), aInfl);
    sp.specScale    = max(OilOptics.w, 0.0) * alphaMask * 1.8;
    return sp;
}

float3 EvaluateDirectSpecular(
    float3 N, float3 T_rot, float3 B_rot, SpecParams sp,
    float3 V, float3 L, float3 lightColor)
{
    float NdotV = dot(N, V);
    float NdotL = dot(N, L);
    if (NdotV <= 1e-4 || NdotL <= 1e-4) {
        return 0.0.xxx;
    }

    float3 H = SafeNormalize(L + V, N);
    float NdotH = saturate(dot(N, H));
    float TdotH = dot(T_rot, H);
    float BdotH = dot(B_rot, H);

    float TdotV = dot(T_rot, V);
    float BdotV = dot(B_rot, V);
    float TdotL = dot(T_rot, L);
    float BdotL = dot(B_rot, L);

    float broadDV = EvalAnisoGGX(NdotH, TdotH, BdotH, NdotV, TdotV, BdotV, NdotL, TdotL, BdotL, sp.aBroadXY);
    float fineDV  = EvalAnisoGGX(NdotH, TdotH, BdotH, NdotV, TdotV, BdotV, NdotL, TdotL, BdotL, sp.aFineXY);

    float VdotH = saturate(dot(V, H));
    float om = 1.0 - VdotH;
    float om2 = om * om;
    float F = sp.F0 + (1.0 - sp.F0) * (om2 * om2 * om);

    float lobeSum = broadDV * sp.broadCoeff + fineDV * sp.fineCoeff;
    float specScalar = lobeSum * F * NdotL * sp.specScale;

    return max(lightColor, 0.0.xxx) * specScalar;
}

float3 EvaluateAmbientSheen(
    float3 N, float3 T_rot, float3 B_rot, float3 V,
    float3 ambientColor, float rawAlpha)
{
    float NdotV = saturate(dot(N, V));
    float3 softL = SafeNormalize(V + float3(0.0, 0.0, 0.35), V);
    float3 H = SafeNormalize(softL + V, N);

    float NdotH = saturate(dot(N, H));
    float TdotH = dot(T_rot, H);
    float BdotH = dot(B_rot, H);

    float rFine = clamp(OilLobes.y, 0.055, 1.0);
    float aniso = clamp(OilLobes.w, -0.98, 0.98);
    float aFine = rFine * rFine;
    float2 aXY  = max(aFine * float2(1.0 + aniso, 1.0 - aniso), 0.04);

    float2 hScaled = float2(TdotH, BdotH) / aXY;
    float denom = NdotH * NdotH + dot(hScaled, hScaled);
    float finePeak = saturate(1.0 / max(denom * denom * 8.0, 1.0));

    float rBroad = clamp(OilLobes.z, 0.055, 1.0);
    float broadPeak = pow(NdotH, lerp(24.0, 3.0, rBroad));

    float om = 1.0 - NdotV;
    float F0 = saturate(OilOptics.x);
    float fresnel = F0 + (1.0 - F0) * (om * om * om * om * om);

    float fineWeight = saturate(OilLobes.x);
    float fineGain   = max(OilFinish.x, 0.0);
    float broadGain  = max(OilFinish.y, 0.0);
    float envGain    = max(OilFinish.w, 0.0);
    float specGain   = max(OilOptics.w, 0.0);

    float aPow  = max(OilFabric.x, 0.05);
    float aInfl = saturate(OilFabric.y);
    float alphaMask = lerp(1.0, pow(saturate(rawAlpha), aPow), aInfl);

    float sheen = (finePeak * fineWeight * fineGain * 1.15 + broadPeak * (1.0 - fineWeight) * broadGain * 0.55)
        * (0.45 + fresnel * 3.5) * envGain * specGain * alphaMask;

    // Keep ambient sheen grounded to actual scene brightness (tiny 0.02 floor prevents NaN/zero issues)
    float3 baseAmb = max(ambientColor, 0.02.xxx);
    return baseAmb * sheen;
}

// Premultiplied-style output for BlendState:
//   FinalColor = out.rgb + DestColor * (1.0 - out.a)
float4 main(PS_INPUT input) : SV_Target0
{
    float4 diffuse = TexColorSampler.Sample(SampColorSampler, input.TexCoord0);
    if (diffuse.a < 0.02) {
        discard;
    }

    // Hover cyan highlight mode
    if (OilOpacityControl.z > 0.01) {
        float pulse = (0.45 + 0.35 * sin(OilOpacityControl.w * 6.5)) * OilOpacityControl.z;
        float3 tint = float3(0.08, 0.95, 1.0);
        return float4(tint * pulse, pulse);
    }

    if (OilSurface.x < 0.5) {
        discard;
    }

    float3 V = SafeNormalize(-input.WorldPosition.xyz, float3(0.0, 1.0, 0.0));

    float3x3 tbn   = float3x3(input.TBN0, input.TBN1, input.TBN2);
    float3x3 tbnTr = transpose(tbn);
    float3 rawT    = SafeNormalize(tbnTr[0], float3(1.0, 0.0, 0.0));
    float3 geoN    = SafeNormalize(tbnTr[2], float3(0.0, 0.0, 1.0));

    // Reconstruct world normal (handles both tangent-space garments and model-space body/head)
    float3 N = geoN;
    if (OilReserved.x < 0.5) {
        float4 rawNormSample = TexNormalSampler.Sample(SampNormalSampler, input.TexCoord0);
        float3 tsN = rawNormSample.xyz * 2.0 - 1.0;
        float3 mappedN = SafeNormalize(mul(tbn, tsN), geoN);
        N = SafeNormalize(lerp(geoN, mappedN, saturate(OilSurface.y)), geoN);
    }

    // Ensure normal faces camera for double-sided cloth/skirts
    if (dot(N, V) < 0.0) {
        N = -N;
        geoN = -geoN;
    }

    // Rotated fiber tangent/bitangent frame + screen-space Specular AA
    float3 fallbackAxis = (abs(N.z) < 0.999) ? float3(1.0, 0.0, 0.0) : float3(0.0, 0.0, 1.0);
    float3 fallbackT    = SafeNormalize(cross(fallbackAxis, N), float3(1.0, 0.0, 0.0));
    float3 T0           = SafeNormalize(rawT - N * dot(rawT, N), fallbackT);
    float3 B0           = SafeNormalize(cross(N, T0), float3(0.0, 1.0, 0.0));

    float s, c;
    sincos(OilOptics.z, s, c);
    float3 T_rot = SafeNormalize(T0 * c + B0 * s, T0);
    float3 B_rot = SafeNormalize(B0 * c - T0 * s, B0);

    // Procedural nylon micro-weave normal + diffuse-derived micro-bump (improves flat/low-res textures)
    float weaveStr   = saturate(OilReserved.y);
    float weaveScale = clamp(OilReserved.z, 40.0, 600.0);
    float albedoLuma = saturate(dot(diffuse.rgb, float3(0.2126, 0.7152, 0.0722)));
    float weaveRoughMod = 1.0;
    if (weaveStr > 0.001) {
        float2 uvW = input.TexCoord0 * weaveScale;
        float2 fw  = fwidth(uvW);
        float  aaFade = smoothstep(0.65, 0.12, max(fw.x, fw.y));

        // Anisotropic knit micro-weave derivatives (orthogonal warp/weft)
        float2 phase = uvW * float2(6.2831853, 9.4247780);
        float  wT = cos(phase.x) * sin(phase.y);
        float  wB = sin(phase.x) * cos(phase.y);
        float  weavePattern = sin(phase.x) * sin(phase.y);

        // Diffuse-derived micro-bump for lace/seams when normal map is flat
        float  dLx = ddx_coarse(albedoLuma);
        float  dLy = ddy_coarse(albedoLuma);
        float2 diffBump = clamp(float2(dLx, dLy) * 6.0, -0.35, 0.35);

        float bumpAmp = weaveStr * 0.22 * aaFade;
        float3 microPerturb = T_rot * (wT * bumpAmp + diffBump.x * weaveStr * 0.18)
                            + B_rot * (wB * bumpAmp + diffBump.y * weaveStr * 0.18);
        N = SafeNormalize(N + microPerturb, N);
        weaveRoughMod = 1.0 + weavePattern * weaveStr * aaFade * 0.10;
    }

    float3 dNdx = ddx_coarse(N);
    float3 dNdy = ddy_coarse(N);
    float vx = dot(dNdx, T_rot);
    float vy = dot(dNdy, T_rot);
    float ux = dot(dNdx, B_rot);
    float uy = dot(dNdy, B_rot);
    float2 specAAVar = min(max(float2(vx * vx + vy * vy, ux * ux + uy * uy) * 0.25, 0.0) * max(OilFabric.z, 0.0), 0.02);

    // Sample native Skyrim screen-space shadow mask (t14) safely if bound
    float4 shadowMask = float4(1.0, 1.0, 1.0, 1.0);
    uint smW = 0, smH = 0;
    TexShadowMaskSampler.GetDimensions(smW, smH);
    if (smW > 0 && smH > 0) {
        int2 smCoord = clamp(int2(input.Position.xy), int2(0, 0), int2(int(smW) - 1, int(smH) - 1));
        shadowMask = TexShadowMaskSampler.Load(int3(smCoord, 0));
    }
    float dirShadow = saturate(shadowMask.x);

    // Precompute light-invariant specular parameters once per pixel
    SpecParams sp = BuildSpecParams(specAAVar, diffuse.a);
    sp.aFineXY = clamp(sp.aFineXY * weaveRoughMod, 0.02, 1.0);

    // 1. Native Directional Light (sun/moon) with real Skyrim shadow mask
    float3 dirL = SafeNormalize(DirLightDirection, float3(0.0, 0.0, 1.0));
    float3 oilSpec = EvaluateDirectSpecular(N, T_rot, B_rot, sp, V, dirL, DirLightColor * dirShadow);

    // 2. Native Skyrim point lights (up to 7 torches/candles/interior lights) with native point shadows
    int numLights       = min(int(NumLightNumShadowLight.x + 0.5), 7);
    int numShadowLights = min(int(NumLightNumShadowLight.y + 0.5), 4);
    [loop] for (int i = 0; i < numLights; ++i) {
        float3 toLight = PointLightPosition[i].xyz - input.WorldPosition.xyz;
        float radius   = max(PointLightPosition[i].w, 1.0);
        float distSq   = dot(toLight, toLight);
        float atten    = saturate(1.0 - distSq / (radius * radius));
        atten *= atten;
        if (atten > 0.001) {
            float ptShadow = 1.0;
            if (i < numShadowLights) {
                int sel = clamp(int(ShadowLightMaskSelect[i] + 0.5), 0, 3);
                ptShadow = saturate(shadowMask[sel]);
            }
            float3 pL = toLight * rsqrt(max(distSq, 1e-6));
            oilSpec += EvaluateDirectSpecular(N, T_rot, B_rot, sp, V, pL, PointLightColor[i].rgb * (atten * ptShadow));
        }
    }

    // 3. Scene-adaptive ambient silk sheen driven strictly by Skyrim's native DirectionalAmbient
    //    (No hardcoded neon floor in dark shadows/caves; tints naturally with warm/cool room lighting!)
    float3 ambientCol = max(mul(DirectionalAmbient, float4(N, 1.0)).rgb, 0.0.xxx);
    float3 upAmb      = max(mul(DirectionalAmbient, float4(0.0, 0.0, 1.0, 1.0)).rgb, 0.0.xxx);
    float  hasSun     = saturate(dot(DirLightColor, float3(0.33, 0.33, 0.33)) * 2.0);
    float  ambShadow  = lerp(1.0, lerp(0.50, 1.0, dirShadow), hasSun);
    float3 studioCol  = max(ambientCol, upAmb * 0.70) * (1.85 * ambShadow * max(OilFinish.w, 0.0));

    float3 camRight = SafeNormalize(cross(float3(0.0, 0.0, 1.0), V), float3(1.0, 0.0, 0.0));
    float3 camUp    = SafeNormalize(cross(V, camRight), float3(0.0, 0.0, 1.0));
    float3 keyL     = SafeNormalize(V * 0.78 + camUp * 0.52 + camRight * 0.34, V);
    float3 rimL     = SafeNormalize(V * 0.35 + camUp * 0.30 - camRight * 0.88, V);

    oilSpec += EvaluateDirectSpecular(N, T_rot, B_rot, sp, V, keyL, studioCol * 0.85);
    oilSpec += EvaluateDirectSpecular(N, T_rot, B_rot, sp, V, rimL, studioCol * 0.45);
    oilSpec += EvaluateAmbientSheen(N, T_rot, B_rot, V, ambientCol * ambShadow, diffuse.a) * 0.45;

    // 4. Beer-Lambert grazing-angle dark-edge contour + black dye + BaseGain + SuppressEmission
    float ndv        = saturate(abs(dot(geoN, V)));
    float edgeStr    = saturate(OilAngleOpacity.x) * saturate(OilOpacityControl.x);
    float edgePow    = clamp(OilAngleOpacity.y, 0.25, 8.0);
    float maxPath    = clamp(OilAngleOpacity.z, 1.0, 16.0);
    float frontScale = saturate(OilAngleOpacity.w);
    float baseOp     = saturate(OilOpacityControl.y);

    float invNdv     = min(1.0 / max(ndv, 1e-3), maxPath);
    float pathNorm   = saturate((invNdv - 1.0) / max(maxPath - 1.0, 1e-3));
    float optPath    = frontScale + pow(pathNorm, edgePow) * (maxPath - 1.0) * edgeStr;
    float sigma      = max(baseOp, 0.08) * 0.65;
    float beerDark   = saturate(1.0 - exp(-sigma * optPath)) * saturate(OilOpacityControl.x);

    float blackDye   = saturate(OilFinish.z) * 0.78;
    // Albedo-adaptive base contrast: gives light/white stockings enough contrast so the oil band pops
    float glossContrast = saturate(max(OilOptics.w, 0.0) * lerp(0.14, 0.26, albedoLuma));

    // BaseGain (< 1 darkens via alpha, > 1 lifts albedo softly under scene lighting)
    float baseGain   = clamp(OilSurface.z, 0.05, 2.0);
    float baseDark   = saturate(1.0 - baseGain);
    float3 sceneLight = ambientCol * ambShadow + DirLightColor * dirShadow * 0.45;
    float3 baseLift  = (baseGain > 1.0)
        ? (diffuse.rgb * (baseGain - 1.0) * sceneLight * 0.5)
        : 0.0.xxx;

    // Tint-preserving Beer-Lambert edge thickening: white/colored stockings thicken toward their own fiber color instead of muddy gray/black
    float tintPreserve = saturate(OilReserved.w);
    float3 fiberTint   = lerp(diffuse.rgb, diffuse.rgb * 0.15, saturate(OilFinish.z));
    float3 edgeTintAdd = fiberTint * sceneLight * (beerDark * tintPreserve * 0.85);

    // Soft-knee highlight compression prevents white/light stockings from clipping to flat white
    float knee = lerp(0.16, 0.52, albedoLuma);
    oilSpec = oilSpec / (1.0 + oilSpec * knee);

    // Approximate emission suppression in single overlay pass using cb2 EmitColor luminance
    float emitLuma   = dot(max(EmitColor, 0.0.xxx), float3(0.2126, 0.7152, 0.0722));
    float emitDark   = (OilFabric.w >= 0.5) ? saturate(emitLuma * 0.65) : 0.0;

    float darken     = saturate(1.0 - (1.0 - beerDark) * (1.0 - blackDye) * (1.0 - glossContrast) * (1.0 - baseDark) * (1.0 - emitDark));

    // Preserve crisp nylon/latex specular on sheer stockings while respecting lace alpha cutouts
    float mask       = saturate(pow(saturate(diffuse.a), max(OilSurface.w, 0.25)));
    float specMask   = smoothstep(0.02, 0.15, diffuse.a) * lerp(1.0, mask, saturate(OilFabric.y));
    float3 finalAdd  = oilSpec * specMask + (baseLift + edgeTintAdd) * mask;
    float  finalDark = darken * mask;

    return float4(finalAdd, finalDark);
}
