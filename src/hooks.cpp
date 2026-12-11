#include <RE/Skyrim.h>
#include <REL/Relocation.h>
#include <SKSE/SKSE.h>

#include "hooks.h"
#include "config_store.h"
#include "ui_menu.h"
#include "smf_bridge.h"

#include "../external/minhook/include/MinHook.h"
#include "../external/imgui/imgui.h"
#include "../external/imgui/backends/imgui_impl_win32.h"
#include "../external/imgui/backends/imgui_impl_dx11.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include "oil_ps_dxbc.h"
#include <cstring>
#include <atomic>
#include <unordered_map>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace Hooks
{
    using FnPresent       = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
    using FnResizeBuffers = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
    using FnSetupGeometry = void(__fastcall*)(RE::BSLightingShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags);
    using FnDrawIndexed   = void(__stdcall*)(ID3D11DeviceContext*, UINT, UINT, INT);

    static FnPresent       oPresent       = nullptr;
    static FnResizeBuffers oResizeBuffers = nullptr;
    static REL::Relocation<FnSetupGeometry> oSetupGeometry;
    static FnDrawIndexed   oDrawIndexed   = nullptr;

    static bool            g_loggedBipedOnce = false;
    static void*           g_hookedDrawIndexedAddr = nullptr;

    static ID3D11Device*             g_device          = nullptr;
    static ID3D11DeviceContext*      g_context         = nullptr;
    static IDXGISwapChain*           g_swapChain       = nullptr;
    static ID3D11RenderTargetView*   g_rtv             = nullptr;
    static ID3D11PixelShader*        g_overlayPS       = nullptr;
    static ID3D11BlendState*         g_overlayBlend    = nullptr;
    static ID3D11DepthStencilState*  g_dssLessEqual    = nullptr;
    static ID3D11DepthStencilState*  g_dssGreaterEqual = nullptr;
    static ID3D11DepthStencilState*  g_dssAlways       = nullptr;
    static HWND                      g_hwnd            = nullptr;
    static WNDPROC                   g_origWndProc     = nullptr;
    static bool                      g_isUnicodeWnd    = false;

    static ID3D11Buffer*             g_cbDisabled = nullptr;
    static ID3D11Buffer*             g_cbActive   = nullptr;

    static thread_local OilCBuffer   g_lastUploadedCB{};
    static thread_local bool         g_hasUploadedCB = false;

    struct PendingDraw
    {
        bool      active             = false;
        bool      matched            = false;
        bool      highlighted        = false;
        bool      isModelSpaceNormal = false;
        OilPreset preset;
    };
    static thread_local PendingDraw  g_pendingDraw{};
    static std::atomic<int>          g_overlayDrawLogs{0};

    // RTV validation cache (invalidated on ResizeBuffers)
    static std::atomic<uint64_t>     g_rtvCacheEpoch{1};
    struct RtvCacheEntry
    {
        ID3D11RenderTargetView* rtv = nullptr;
        bool                    valid = false;
    };
    static thread_local uint64_t      g_tlRtvEpoch = 0;
    static thread_local RtvCacheEntry g_tlRtvCache[4]{};
    static thread_local uint32_t      g_tlRtvNextSlot = 0;

    // Geometry match cache for closed-UI gameplay hot path
    struct GeoCacheKey
    {
        const void* geom;
        const void* prop;
        bool operator==(const GeoCacheKey& o) const { return geom == o.geom && prop == o.prop; }
    };
    struct GeoCacheKeyHash
    {
        size_t operator()(const GeoCacheKey& k) const noexcept
        {
            uintptr_t a = reinterpret_cast<uintptr_t>(k.geom);
            uintptr_t b = reinterpret_cast<uintptr_t>(k.prop);
            return std::hash<uintptr_t>{}(a ^ (b * 0x9E3779B97F4A7C15ULL));
        }
    };
    struct GeoCacheValue
    {
        bool      matched            = false;
        bool      isModelSpaceNormal = false;
        OilPreset preset;
    };
    static thread_local std::unordered_map<GeoCacheKey, GeoCacheValue, GeoCacheKeyHash> g_tlGeoCache;
    static thread_local uint64_t g_tlGeoCacheFrame = 0;
    static thread_local size_t   g_tlGeoCacheRuleCount = 0;
    static thread_local bool     g_tlGeoCachePlayerOnly = false;

    static std::atomic<bool>       g_d3dReady{false};
    static std::atomic<bool>       g_fallbackImguiReady{false};
    static ULONGLONG               g_startTick = 0;
    static bool                    g_prevToggleDown = false;
    static bool                    g_prevReloadDown = false;
    static bool                    g_prevEscDown    = false;
    static std::atomic<int>        g_loggedGeoCount{0};
    static std::atomic<ULONGLONG>  g_lastGeoPollTick{0};

    // Pure-C POD struct for SEH-safe extraction from Skyrim engine pointers
    struct RawGeoInfo
    {
        char  shapeName[256];
        char  diffusePath[512];
        void* ancestors[6];
        int   ancestorCount;
        bool  isSkinned;
        bool  isBodyOrHair;
        bool  isModelSpaceNormal;
        bool  isPlayer;
        bool  valid;
    };

    struct RawBipedEntry
    {
        void* partClone;
        char  armorName[256];
    };

    static bool IsReadablePtr(const void* p)
    {
        uintptr_t v = reinterpret_cast<uintptr_t>(p);
        return v > 0x10000ULL && v < 0x00007FFFFFFFFFFFULL;
    }

    static void SafeCopyStr(char* dst, size_t dstSize, const char* src)
    {
        if (!dst || dstSize == 0) return;
        dst[0] = '\0';
        if (!IsReadablePtr(src)) return;
        size_t i = 0;
        for (; i + 1 < dstSize; ++i) {
            char c = src[i];
            if (c == '\0') break;
            if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) {
                if (static_cast<unsigned char>(c) < 0x80) break;
            }
            dst[i] = c;
        }
        dst[i] = '\0';
    }

    static int SafeScanBipedRaw(RE::BipedAnim* biped, RawBipedEntry* outEntries, int maxEntries)
    {
        int count = 0;
        __try {
            if (!IsReadablePtr(biped)) return 0;

            for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kTotal && count < maxEntries; ++i) {
                auto& obj = biped->objects[i];
                auto* item = obj.item;
                auto* partClone = obj.partClone.get();
                if (!IsReadablePtr(item) || !IsReadablePtr(partClone)) continue;

                if (item->GetFormType() != RE::FormType::Armor) continue;
                auto* armor = item->As<RE::TESObjectARMO>();
                if (!IsReadablePtr(armor)) continue;

                const char* fullName = armor->GetFullName();
                if (!IsReadablePtr(fullName) || fullName[0] == '\0') continue;

                outEntries[count].partClone = partClone;
                SafeCopyStr(outEntries[count].armorName, sizeof(outEntries[count].armorName), fullName);
                if (outEntries[count].armorName[0] != '\0') {
                    ++count;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return count;
        }
        return count;
    }

    static int SafeScanPlayerBiped(RawBipedEntry* outEntries, int maxEntries)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!IsReadablePtr(player)) return 0;

        auto biped = player->GetBiped2();
        if (!biped) return 0;
        return SafeScanBipedRaw(biped.get(), outEntries, maxEntries);
    }

    static void RefreshPlayerBipedAndPrune()
    {
        auto& store = ConfigStore::Get();

        // Refresh player's equipped BipedAnim -> ESP armor name map every 30 frames while scanner is active
        if ((store.currentFrame % 30) == 0 && (UIMenu::IsOpen() || SMFBridge::IsScannerActive())) {
            RawBipedEntry entries[42]{};
            int n = SafeScanPlayerBiped(entries, 42);
            std::lock_guard<std::mutex> lock(store.Mutex());
            store.bipedPartToArmorName.clear();
            for (int i = 0; i < n; ++i) {
                std::string clean = ConfigStore::SanitizeUtf8(entries[i].armorName);
                if (!clean.empty()) {
                    store.bipedPartToArmorName[entries[i].partClone] = clean;
                }
            }
            if (!g_loggedBipedOnce && n > 0) {
                g_loggedBipedOnce = true;
                store.Log("BipedAnim scan found %d equipped player armors (first: '%s').",
                    n, ConfigStore::SanitizeUtf8(entries[0].armorName).c_str());
            }
        }

        // Auto-prune stale observedParts every 60 frames so switching outfits auto-refreshes without clicking Clear
        if ((store.currentFrame % 60) == 0) {
            std::lock_guard<std::mutex> lock(store.Mutex());
            uint64_t cur = store.currentFrame;
            for (auto it = store.observedParts.begin(); it != store.observedParts.end(); ) {
                if (cur > it->second.lastSeenFrame + 180) {
                    it = store.observedParts.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }

    static void SafeExtractDiffuse(RE::BSShaderProperty* prop, RawGeoInfo* out)
    {
        __try {
            if (!IsReadablePtr(prop)) return;
            using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
            out->isSkinned = prop->flags.any(Flag::kSkinned);
            out->isModelSpaceNormal = prop->flags.any(Flag::kModelSpaceNormals);
            out->isBodyOrHair = prop->flags.any(
                Flag::kFace, Flag::kModelSpaceNormals, Flag::kHairTint, Flag::kFaceGenRGBTint) ||
                ((prop->flags.underlying() & (1ULL << 17)) != 0);

            auto* mat = prop->material;
            if (IsReadablePtr(mat)) {
                auto* lightingMat = static_cast<RE::BSLightingShaderMaterialBase*>(mat);
                auto* diffTex = lightingMat->diffuseTexture.get();
                if (IsReadablePtr(diffTex)) {
                    SafeCopyStr(out->diffusePath, sizeof(out->diffusePath), diffTex->name.c_str());
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out->diffusePath[0] = '\0';
        }
    }

    static void SafeExtractOwnerAndArmor(RE::BSGeometry* geom, RawGeoInfo* out)
    {
        out->ancestorCount = 0;
        __try {
            auto* player = RE::PlayerCharacter::GetSingleton();
            RE::NiAVObject* cur = geom;
            for (int depth = 0; depth < 6 && IsReadablePtr(cur); ++depth) {
                out->ancestors[out->ancestorCount++] = cur;
                if (!out->isPlayer && player != nullptr) {
                    if (cur->GetUserData() == player) {
                        out->isPlayer = true;
                    }
                }
                cur = cur->parent;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            // Keep whatever was already extracted
        }
    }

    static void SafeExtractGeometryInfo(RE::BSRenderPass* a_pass, RawGeoInfo* out)
    {
        out->shapeName[0]   = '\0';
        out->diffusePath[0] = '\0';
        out->ancestorCount  = 0;
        out->isSkinned      = false;
        out->isBodyOrHair   = false;
        out->isModelSpaceNormal = false;
        out->isPlayer       = false;
        out->valid          = false;

        RE::BSGeometry* geom = nullptr;
        RE::BSShaderProperty* prop = nullptr;
        __try {
            if (!IsReadablePtr(a_pass)) return;

            geom = a_pass->geometry;
            prop = a_pass->shaderProperty;

            if (IsReadablePtr(geom)) {
                SafeCopyStr(out->shapeName, sizeof(out->shapeName), geom->name.c_str());
                out->valid = (out->shapeName[0] != '\0');
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out->valid = false;
            return;
        }

        if (out->valid) {
            if (prop) SafeExtractDiffuse(prop, out);
            if (geom) SafeExtractOwnerAndArmor(geom, out);
        }
    }

    static void CreateRenderTarget(IDXGISwapChain* sc)
    {
        if (g_rtv || !g_device || !sc) return;
        ID3D11Texture2D* backBuf = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf))) && backBuf) {
            g_device->CreateRenderTargetView(backBuf, nullptr, &g_rtv);
            backBuf->Release();
        }
    }

    static void ReleaseRenderTarget()
    {
        if (g_rtv) {
            g_rtv->Release();
            g_rtv = nullptr;
        }
    }

    static void CreateConstantBuffers()
    {
        if (!g_device) return;

        if (!g_cbDisabled) {
            OilCBuffer zeroCB{};
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = sizeof(OilCBuffer);
            bd.Usage     = D3D11_USAGE_IMMUTABLE;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA init{};
            init.pSysMem = &zeroCB;
            HRESULT hr = g_device->CreateBuffer(&bd, &init, &g_cbDisabled);
            if (FAILED(hr)) {
                ConfigStore::Get().Log("ERROR CreateBuffer(cbDisabled) failed: 0x%08X", (unsigned)hr);
            }
        }

        if (!g_cbActive) {
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth      = sizeof(OilCBuffer);
            bd.Usage          = D3D11_USAGE_DYNAMIC;
            bd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            HRESULT hr = g_device->CreateBuffer(&bd, nullptr, &g_cbActive);
            if (FAILED(hr)) {
                ConfigStore::Get().Log("ERROR CreateBuffer(cbActive) failed: 0x%08X", (unsigned)hr);
            }
        }
    }

    static LRESULT CALLBACK hkWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
    {
        if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
            if (UIMenu::IsWaitingForKeyBind() && (lParam & (1 << 30)) == 0) {
                if (wParam != VK_SHIFT && wParam != VK_CONTROL && wParam != VK_MENU) {
                    UIMenu::OnKeyBindCaptured(static_cast<int>(wParam));
                }
                return 0;
            }
            int toggleKey = ConfigStore::Get().toggleKey;
            if (toggleKey != 0 && static_cast<int>(wParam) == toggleKey && (lParam & (1 << 30)) == 0) {
                UIMenu::Toggle();
                return 0;
            }
            if (wParam == VK_ESCAPE && UIMenu::IsOpen()) {
                UIMenu::SetOpen(false);
                return 0;
            }
        }

        if (UIMenu::IsOpen() && g_fallbackImguiReady.load()) {
            ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);
            switch (uMsg) {
                case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
                case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
                case WM_MBUTTONDOWN: case WM_MBUTTONUP:
                case WM_MOUSEWHEEL:  case WM_MOUSEHWHEEL:
                case WM_MOUSEMOVE:
                case WM_KEYDOWN:     case WM_KEYUP:     case WM_CHAR:
                case WM_SYSKEYDOWN:  case WM_SYSKEYUP:
                    return 0;
            }
        }

        if (g_isUnicodeWnd) {
            return CallWindowProcW(g_origWndProc, hWnd, uMsg, wParam, lParam);
        }
        return CallWindowProcA(g_origWndProc, hWnd, uMsg, wParam, lParam);
    }

    static bool IsMainColorRTVUncached(ID3D11RenderTargetView* rtv)
    {
        if (!rtv) return false;
        ID3D11Resource* res = nullptr;
        rtv->GetResource(&res);
        if (!res) return false;

        bool ok = false;
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
            D3D11_TEXTURE2D_DESC td{};
            tex->GetDesc(&td);
            if (td.Width >= 640 && td.Height >= 360) {
                switch (td.Format) {
                    case DXGI_FORMAT_R16G16B16A16_FLOAT:
                    case DXGI_FORMAT_R11G11B10_FLOAT:
                    case DXGI_FORMAT_R8G8B8A8_UNORM:
                    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
                    case DXGI_FORMAT_B8G8R8A8_UNORM:
                    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
                    case DXGI_FORMAT_R10G10B10A2_UNORM:
                    case DXGI_FORMAT_R32G32B32A32_FLOAT:
                        ok = true;
                        break;
                    default:
                        break;
                }
            }
            tex->Release();
        }
        res->Release();
        return ok;
    }

    static bool IsMainColorRTV(ID3D11RenderTargetView* rtv)
    {
        if (!rtv) return false;
        uint64_t epoch = g_rtvCacheEpoch.load(std::memory_order_acquire);
        if (g_tlRtvEpoch != epoch) {
            g_tlRtvEpoch = epoch;
            for (auto& e : g_tlRtvCache) e.rtv = nullptr;
            g_tlRtvNextSlot = 0;
        }
        for (const auto& e : g_tlRtvCache) {
            if (e.rtv == rtv) return e.valid;
        }
        bool ok = IsMainColorRTVUncached(rtv);
        g_tlRtvCache[g_tlRtvNextSlot & 3] = { rtv, ok };
        g_tlRtvNextSlot++;
        return ok;
    }

    static void __stdcall hkDrawIndexed(ID3D11DeviceContext* ctx, UINT IndexCount, UINT StartIndexLocation, INT BaseVertexLocation)
    {
        oDrawIndexed(ctx, IndexCount, StartIndexLocation, BaseVertexLocation);

        if (!g_pendingDraw.active || ctx != g_context || !g_overlayPS || !g_overlayBlend || !g_cbActive) {
            return;
        }
        PendingDraw d = g_pendingDraw;
        g_pendingDraw.active = false;

        // Skip depth-only / shadow passes
        ID3D11PixelShader* prevPS = nullptr;
        ctx->PSGetShader(&prevPS, nullptr, nullptr);
        if (!prevPS) {
            return;
        }

        ID3D11RenderTargetView* rtv0 = nullptr;
        ID3D11DepthStencilView* dsv  = nullptr;
        ctx->OMGetRenderTargets(1, &rtv0, &dsv);
        bool validTarget = IsMainColorRTV(rtv0);
        if (rtv0) rtv0->Release();
        if (dsv)  dsv->Release();

        if (!validTarget) {
            prevPS->Release();
            return;
        }

        // Save states we touch
        ID3D11BlendState* prevBlend = nullptr;
        FLOAT prevBlendFactor[4] = {};
        UINT  prevSampleMask = 0xFFFFFFFF;
        ctx->OMGetBlendState(&prevBlend, prevBlendFactor, &prevSampleMask);

        ID3D11DepthStencilState* prevDSS = nullptr;
        UINT prevStencilRef = 0;
        ctx->OMGetDepthStencilState(&prevDSS, &prevStencilRef);

        ID3D11Buffer* prevCB13 = nullptr;
        ctx->PSGetConstantBuffers(13, 1, &prevCB13);

        // Choose depth state matching current Standard-Z or Reverse-Z pass with DepthWrite OFF
        ID3D11DepthStencilState* useDSS = g_dssLessEqual;
        if (prevDSS) {
            D3D11_DEPTH_STENCIL_DESC desc{};
            prevDSS->GetDesc(&desc);
            if (!desc.DepthEnable) {
                useDSS = g_dssAlways;
            } else if (desc.DepthFunc == D3D11_COMPARISON_GREATER || desc.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL) {
                useDSS = g_dssGreaterEqual;
            } else {
                useDSS = g_dssLessEqual;
            }
        }

        // Only animate timeSec when hover-highlighted so static presets hit the memcmp CBuffer cache
        float timeSec = d.highlighted ? static_cast<float>(GetTickCount64() - g_startTick) * 0.001f : 0.0f;
        OilCBuffer cb = PackOilCBuffer(d.preset, d.matched, d.highlighted ? 1.0f : 0.0f, timeSec);
        cb.reserved[0] = d.isModelSpaceNormal ? 1.0f : 0.0f;

        if (!g_hasUploadedCB || std::memcmp(&cb, &g_lastUploadedCB, sizeof(OilCBuffer)) != 0) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(ctx->Map(g_cbActive, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &cb, sizeof(OilCBuffer));
                ctx->Unmap(g_cbActive, 0);
                g_lastUploadedCB = cb;
                g_hasUploadedCB  = true;
            }
        }

        const FLOAT zeroFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->PSSetShader(g_overlayPS, nullptr, 0);
        ctx->PSSetConstantBuffers(13, 1, &g_cbActive);
        ctx->OMSetBlendState(g_overlayBlend, zeroFactor, 0xFFFFFFFF);
        if (useDSS) {
            ctx->OMSetDepthStencilState(useDSS, prevStencilRef);
        }

        oDrawIndexed(ctx, IndexCount, StartIndexLocation, BaseVertexLocation);

        int lcnt = g_overlayDrawLogs.load(std::memory_order_relaxed);
        if (lcnt < 3 && g_overlayDrawLogs.compare_exchange_strong(lcnt, lcnt + 1)) {
            ConfigStore::Get().Log("[CommonLibSSE-NG] Rendered overlay pass #%d (IndexCount=%u, matched=%d, highlight=%d, msn=%d)",
                lcnt + 1, IndexCount, d.matched ? 1 : 0, d.highlighted ? 1 : 0, d.isModelSpaceNormal ? 1 : 0);
        }

        // Restore all D3D11 state cleanly
        ctx->PSSetShader(prevPS, nullptr, 0);
        ctx->PSSetConstantBuffers(13, 1, &prevCB13);
        ctx->OMSetBlendState(prevBlend, prevBlendFactor, prevSampleMask);
        ctx->OMSetDepthStencilState(prevDSS, prevStencilRef);

        prevPS->Release();
        if (prevCB13)  prevCB13->Release();
        if (prevBlend) prevBlend->Release();
        if (prevDSS)   prevDSS->Release();
    }

    static void CreateOverlayResources()
    {
        if (!g_device) return;
        if (g_overlayPS)       { g_overlayPS->Release();       g_overlayPS       = nullptr; }
        if (g_overlayBlend)    { g_overlayBlend->Release();    g_overlayBlend    = nullptr; }
        if (g_dssLessEqual)    { g_dssLessEqual->Release();    g_dssLessEqual    = nullptr; }
        if (g_dssGreaterEqual) { g_dssGreaterEqual->Release(); g_dssGreaterEqual = nullptr; }
        if (g_dssAlways)       { g_dssAlways->Release();       g_dssAlways       = nullptr; }

        HRESULT hr = g_device->CreatePixelShader(
            g_StockingOilOverlayPS_DXBC, sizeof(g_StockingOilOverlayPS_DXBC), nullptr, &g_overlayPS);
        if (FAILED(hr)) {
            ConfigStore::Get().Log("ERROR: CreatePixelShader(StockingOilOverlay) failed: 0x%08X", (unsigned)hr);
        }

        // Premultiplied-style blend on RTV[0] ONLY (RTV[1..7] write-masked OFF so CS GBuffer is untouched!)
        D3D11_BLEND_DESC bd{};
        bd.AlphaToCoverageEnable  = FALSE;
        bd.IndependentBlendEnable = TRUE;
        bd.RenderTarget[0].BlendEnable           = TRUE;
        bd.RenderTarget[0].SrcBlend              = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_ONE;
        bd.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        for (int i = 1; i < 8; ++i) {
            bd.RenderTarget[i].BlendEnable           = FALSE;
            bd.RenderTarget[i].RenderTargetWriteMask = 0;
        }
        g_device->CreateBlendState(&bd, &g_overlayBlend);

        auto makeDSS = [&](BOOL depthEn, D3D11_COMPARISON_FUNC func, ID3D11DepthStencilState** out) {
            D3D11_DEPTH_STENCIL_DESC d{};
            d.DepthEnable    = depthEn;
            d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            d.DepthFunc      = func;
            d.StencilEnable  = FALSE;
            g_device->CreateDepthStencilState(&d, out);
        };
        makeDSS(TRUE,  D3D11_COMPARISON_LESS_EQUAL,    &g_dssLessEqual);
        makeDSS(TRUE,  D3D11_COMPARISON_GREATER_EQUAL, &g_dssGreaterEqual);
        makeDSS(FALSE, D3D11_COMPARISON_ALWAYS,        &g_dssAlways);
    }

    static void HookContextDrawIndexed(ID3D11DeviceContext* ctx)
    {
        if (!ctx) return;
        void** vtbl = *reinterpret_cast<void***>(ctx);
        void* pDrawIndexed = vtbl[12]; // ID3D11DeviceContext::DrawIndexed
        if (!pDrawIndexed || pDrawIndexed == g_hookedDrawIndexedAddr) return;

        MH_STATUS st = MH_Initialize();
        if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) return;

        if (MH_CreateHook(pDrawIndexed, reinterpret_cast<void*>(&hkDrawIndexed), reinterpret_cast<void**>(&oDrawIndexed)) == MH_OK &&
            MH_EnableHook(pDrawIndexed) == MH_OK) {
            g_hookedDrawIndexedAddr = pDrawIndexed;
            ConfigStore::Get().Log("[CommonLibSSE-NG] Hooked ID3D11DeviceContext::DrawIndexed at %p!", pDrawIndexed);
        }
    }

    static void CaptureRealD3D11Device(ID3D11Device* dev, ID3D11DeviceContext* ctx, const char* source, bool forceReplace = false)
    {
        if (!dev) return;
        if (g_device == dev && g_cbDisabled && g_cbActive && g_overlayPS) return;
        if (g_device && !forceReplace) return;

        if (g_cbDisabled) { g_cbDisabled->Release(); g_cbDisabled = nullptr; }
        if (g_cbActive)   { g_cbActive->Release();   g_cbActive   = nullptr; }
        if (g_context)    { g_context->Release();    g_context    = nullptr; }
        if (g_device)     { g_device->Release();     g_device     = nullptr; }
        g_hasUploadedCB = false;

        g_device = dev;
        g_device->AddRef();
        if (ctx) {
            g_context = ctx;
            g_context->AddRef();
        } else {
            g_device->GetImmediateContext(&g_context);
        }
        if (g_startTick == 0) g_startTick = GetTickCount64();
        CreateConstantBuffers();
        CreateOverlayResources();
        HookContextDrawIndexed(g_context);
        ConfigStore::Get().Log("Captured real D3D11 device via %s (Device=%p, Context=%p, overlayPS=%p, blend=%p).",
            source, g_device, g_context, g_overlayPS, g_overlayBlend);
    }

    static void SafeBindFromGameRenderer()
    {
        ID3D11Device*        realDev = nullptr;
        ID3D11DeviceContext* realCtx = nullptr;
        __try {
            auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
            if (IsReadablePtr(renderer)) {
                auto& data = renderer->GetRuntimeData();
                auto* devPtr = reinterpret_cast<ID3D11Device*>(data.forwarder);
                auto* ctxPtr = reinterpret_cast<ID3D11DeviceContext*>(data.context);
                if (IsReadablePtr(devPtr) && IsReadablePtr(ctxPtr)) {
                    realDev = devPtr;
                    realCtx = ctxPtr;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            realDev = nullptr;
            realCtx = nullptr;
        }
        if (realDev && realCtx) {
            CaptureRealD3D11Device(realDev, realCtx, "RE::BSGraphics::Renderer", true);
        }
    }

    static void InitD3DResources(IDXGISwapChain* sc)
    {
        if (g_d3dReady.load()) return;

        g_swapChain = sc;
        if (g_startTick == 0) g_startTick = GetTickCount64();

        DXGI_SWAP_CHAIN_DESC sd{};
        if (SUCCEEDED(sc->GetDesc(&sd)) && sd.OutputWindow) {
            g_hwnd = sd.OutputWindow;
        }

        if (!g_device) {
            ID3D11Device* scDev = nullptr;
            if (SUCCEEDED(sc->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&scDev))) && scDev) {
                CaptureRealD3D11Device(scDev, nullptr, "SwapChain::GetDevice");
                scDev->Release();
            } else {
                ConfigStore::Get().Log("Note: SwapChain is non-D3D11 (e.g. DX12 FrameGen); relying on BSGraphics::Renderer (Device=%p, HWND=%p).", g_device, g_hwnd);
            }
        }

        g_d3dReady.store(true);

        if (SMFBridge::IsAvailable()) {
            ConfigStore::Get().Log("Overlay ready (using SKSE Menu Framework native floating window; HWND=%p, Device=%p).", g_hwnd, g_device);
            return;
        }

        if (!g_device || !g_context) return;

        CreateRenderTarget(sc);
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        UIMenu::InitializeFonts();
        ImGui_ImplWin32_Init(g_hwnd);
        ImGui_ImplDX11_Init(g_device, g_context);

        if (g_hwnd && !g_origWndProc) {
            g_isUnicodeWnd = (IsWindowUnicode(g_hwnd) != FALSE);
            if (g_isUnicodeWnd) {
                g_origWndProc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hkWndProc)));
            } else {
                g_origWndProc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hkWndProc)));
            }
        }
        g_fallbackImguiReady.store(true);
        ConfigStore::Get().Log("D3D11 fallback standalone overlay initialized.");
    }

    static void PollSMFHotkeys()
    {
        if (!g_hwnd) {
            g_hwnd = FindWindowA("Skyrim Special Edition", nullptr);
        }
        if (!g_hwnd || GetForegroundWindow() != g_hwnd) return;
        if (SMFBridge::IsWaitingForKeyBind()) {
            g_prevToggleDown = true;
            return;
        }

        int toggleKey = ConfigStore::Get().toggleKey;
        if (toggleKey != 0) {
            bool down = (GetAsyncKeyState(toggleKey) & 0x8000) != 0;
            if (down && !g_prevToggleDown) {
                SMFBridge::ToggleFloatingWindow();
            }
            g_prevToggleDown = down;
        }

        bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool f8Down   = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
        bool reloadDown = ctrlDown && f8Down;
        if (reloadDown && !g_prevReloadDown) {
            ConfigStore::Get().Load();
        }
        g_prevReloadDown = reloadDown;

        bool escDown = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        if (escDown && !g_prevEscDown && SMFBridge::IsFloatingWindowOpen()) {
            SMFBridge::SetFloatingWindowOpen(false);
        }
        g_prevEscDown = escDown;
    }

    static HRESULT __stdcall hkPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags)
    {
        if (!g_d3dReady.load()) {
            InitD3DResources(pSwapChain);
        }

        ConfigStore::Get().currentFrame++;
        RefreshPlayerBipedAndPrune();

        if (SMFBridge::IsAvailable()) {
            PollSMFHotkeys();
        } else if (g_fallbackImguiReady.load() && UIMenu::IsOpen()) {
            if (!g_rtv) CreateRenderTarget(pSwapChain);
            if (g_rtv && g_context) {
                ID3D11RenderTargetView* prevRTVs[8] = {};
                ID3D11DepthStencilView* prevDSV     = nullptr;
                g_context->OMGetRenderTargets(8, prevRTVs, &prevDSV);

                ImGui::GetIO().MouseDrawCursor = true;
                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();
                UIMenu::Render();
                ImGui::Render();

                g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

                g_context->OMSetRenderTargets(8, prevRTVs, prevDSV);
                for (int i = 0; i < 8; ++i) {
                    if (prevRTVs[i]) prevRTVs[i]->Release();
                }
                if (prevDSV) prevDSV->Release();
            }
        } else if (g_fallbackImguiReady.load()) {
            ImGui::GetIO().MouseDrawCursor = false;
        }

        return oPresent(pSwapChain, SyncInterval, Flags);
    }

    static HRESULT __stdcall hkResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags)
    {
        ReleaseRenderTarget();
        g_rtvCacheEpoch.fetch_add(1, std::memory_order_release);
        HRESULT hr = oResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
        if (SUCCEEDED(hr) && g_fallbackImguiReady.load()) {
            CreateRenderTarget(pSwapChain);
        }
        return hr;
    }

    static void __fastcall hkSetupGeometry(RE::BSLightingShader* a_shader, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
    {
        g_pendingDraw.active = false;
        oSetupGeometry(a_shader, a_pass, a_flags);

        // Drive per-frame hotkey polling & biped scan even when Present hook is skipped (e.g. under ENB)
        ULONGLONG now = GetTickCount64();
        ULONGLONG prevPoll = g_lastGeoPollTick.load(std::memory_order_relaxed);
        if (now - prevPoll >= 16ULL && g_lastGeoPollTick.compare_exchange_strong(prevPoll, now)) {
            if (!oPresent) {
                ConfigStore::Get().currentFrame++;
                RefreshPlayerBipedAndPrune();
                if (SMFBridge::IsAvailable()) {
                    PollSMFHotkeys();
                }
            }
        }

        if (!g_context || !g_cbDisabled || !g_cbActive || !a_pass) {
            return;
        }

        auto& store = ConfigStore::Get();
        const bool uiActive = UIMenu::IsOpen() || SMFBridge::IsScannerActive();

        // Fast early exit when effect is globally disabled and UI is closed
        if (!uiActive && (!store.globalEnabled || store.previewCompareDisable)) {
            return;
        }

        // Fast pointer-keyed cache during normal gameplay (UI closed)
        if (!uiActive) {
            if (store.currentFrame > g_tlGeoCacheFrame + 300 ||
                g_tlGeoCache.size() > 2048 ||
                g_tlGeoCacheRuleCount != store.rules.size() ||
                g_tlGeoCachePlayerOnly != store.playerOnlyEffect) {
                g_tlGeoCache.clear();
                g_tlGeoCacheFrame = store.currentFrame;
                g_tlGeoCacheRuleCount = store.rules.size();
                g_tlGeoCachePlayerOnly = store.playerOnlyEffect;
            }

            GeoCacheKey ck{ a_pass->geometry, a_pass->shaderProperty };
            auto cit = g_tlGeoCache.find(ck);
            if (cit != g_tlGeoCache.end()) {
                if (cit->second.matched) {
                    g_pendingDraw.active             = true;
                    g_pendingDraw.matched            = true;
                    g_pendingDraw.highlighted        = false;
                    g_pendingDraw.isModelSpaceNormal = cit->second.isModelSpaceNormal;
                    g_pendingDraw.preset             = cit->second.preset;
                }
                return;
            }
        } else if (!g_tlGeoCache.empty()) {
            // Invalidate cache while UI is open so live edits take effect immediately
            g_tlGeoCache.clear();
        }

        RawGeoInfo info{};
        SafeExtractGeometryInfo(a_pass, &info);

        if (!info.valid) {
            return;
        }

        int cnt = g_loggedGeoCount.load(std::memory_order_relaxed);
        if (cnt < 8 && g_loggedGeoCount.compare_exchange_strong(cnt, cnt + 1)) {
            store.Log("SetupGeometry sample #%d: shape='%s' skinned=%d diffuse='%s'",
                cnt + 1, info.shapeName, info.isSkinned ? 1 : 0, info.diffusePath);
        }

        bool matched = false;
        bool highlighted = false;
        OilPreset presetCopy;

        {
            std::lock_guard<std::mutex> lock(store.Mutex());

            if (uiActive) {
                std::string armorName;
                if (!store.bipedPartToArmorName.empty()) {
                    for (int a = 0; a < info.ancestorCount; ++a) {
                        auto bit = store.bipedPartToArmorName.find(info.ancestors[a]);
                        if (bit != store.bipedPartToArmorName.end()) {
                            armorName = bit->second;
                            break;
                        }
                    }
                }

                std::string file = ConfigStore::ExtractFileName(info.diffusePath);
                std::string key  = ConfigStore::ToLowerAscii(std::string(info.shapeName) + "|" + file);
                auto it = store.observedParts.find(key);
                if (it != store.observedParts.end()) {
                    it->second.lastSeenFrame = store.currentFrame;
                    it->second.isSkinned     = info.isSkinned;
                    it->second.isBodyOrHair  = info.isBodyOrHair;
                    if (info.isPlayer) it->second.isPlayer = true;
                    if (!armorName.empty()) {
                        it->second.armorName = armorName;
                    }
                } else if (info.isSkinned || store.observedParts.size() < 256) {
                    ObservedPart op;
                    op.shapeName     = info.shapeName;
                    op.armorName     = armorName;
                    op.diffusePath   = info.diffusePath;
                    op.diffuseFile   = file;
                    op.isSkinned     = info.isSkinned;
                    op.isBodyOrHair  = info.isBodyOrHair;
                    op.isPlayer      = info.isPlayer;
                    op.lastSeenFrame = store.currentFrame;
                    store.observedParts.emplace(std::move(key), std::move(op));
                }
            }

            if (!store.rules.empty() || !store.highlightShape.empty()) {
                const OilPreset* p = store.MatchRuleAndPreset(info.shapeName, info.diffusePath, info.isPlayer, highlighted);
                if (p) {
                    presetCopy = *p;
                    matched    = true;
                }
            }
        }

        if (!uiActive) {
            GeoCacheKey ck{ a_pass->geometry, a_pass->shaderProperty };
            g_tlGeoCache.emplace(ck, GeoCacheValue{ matched, info.isModelSpaceNormal, presetCopy });
        }

        if (matched || highlighted) {
            g_pendingDraw.active             = true;
            g_pendingDraw.matched            = matched;
            g_pendingDraw.highlighted        = highlighted;
            g_pendingDraw.isModelSpaceNormal = info.isModelSpaceNormal;
            g_pendingDraw.preset             = presetCopy;
        } else {
            g_pendingDraw.active = false;
        }
    }

    bool InstallD3D11Hooks()
    {
        MH_STATUS mhSt = MH_Initialize();
        if (mhSt != MH_OK && mhSt != MH_ERROR_ALREADY_INITIALIZED) {
            ConfigStore::Get().Log("ERROR MH_Initialize failed (%d).", static_cast<int>(mhSt));
            return false;
        }

        // Detect ENB proxy d3d11.dll (lives in Skyrim game dir, not System32).
        if (HMODULE hD3D11 = GetModuleHandleA("d3d11.dll")) {
            char modPath[MAX_PATH] = {};
            if (GetModuleFileNameA(hD3D11, modPath, MAX_PATH) > 0) {
                std::string pLow = ConfigStore::ToLowerAscii(modPath);
                if (pLow.find("\\windows\\") == std::string::npos) {
                    ConfigStore::Get().Log("[CommonLibSSE-NG] ENB / proxy d3d11.dll detected (%s): skipping Present hook for ENB stability!", modPath);
                    return true;
                }
            }
        }

        WNDCLASSEXA wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_CLASSDC;
        wc.lpfnWndProc   = DefWindowProcA;
        wc.hInstance     = GetModuleHandleA(nullptr);
        wc.lpszClassName = "StockingOilDummyWnd";
        RegisterClassExA(&wc);

        HWND dummyWnd = CreateWindowExA(0, wc.lpszClassName, "", WS_OVERLAPPEDWINDOW,
            0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount       = 1;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow      = dummyWnd;
        sd.SampleDesc.Count  = 1;
        sd.Windowed          = TRUE;
        sd.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;

        IDXGISwapChain*      dummySC  = nullptr;
        ID3D11Device*        dummyDev = nullptr;
        ID3D11DeviceContext* dummyCtx = nullptr;
        D3D_FEATURE_LEVEL    fl{};

        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
            nullptr, 0, D3D11_SDK_VERSION,
            &sd, &dummySC, &dummyDev, &fl, &dummyCtx);

        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                nullptr, 0, D3D11_SDK_VERSION,
                &sd, &dummySC, &dummyDev, &fl, &dummyCtx);
        }

        bool ok = false;
        if (SUCCEEDED(hr) && dummySC) {
            void** vtbl = *reinterpret_cast<void***>(dummySC);
            void* pPresent       = vtbl[8];
            void* pResizeBuffers = vtbl[13];

            if (MH_CreateHook(pPresent, &hkPresent, reinterpret_cast<void**>(&oPresent)) == MH_OK &&
                MH_CreateHook(pResizeBuffers, &hkResizeBuffers, reinterpret_cast<void**>(&oResizeBuffers)) == MH_OK) {
                MH_EnableHook(pPresent);
                MH_EnableHook(pResizeBuffers);
                ok = true;
                ConfigStore::Get().Log("Installed DXGI Present (%p) and ResizeBuffers (%p) hooks.", pPresent, pResizeBuffers);
            } else {
                ConfigStore::Get().Log("ERROR MH_CreateHook on DXGI SwapChain failed.");
            }
        } else {
            ConfigStore::Get().Log("ERROR dummy D3D11CreateDeviceAndSwapChain failed: 0x%08X", (unsigned)hr);
        }

        if (dummyCtx) dummyCtx->Release();
        if (dummyDev) dummyDev->Release();
        if (dummySC)  dummySC->Release();
        if (dummyWnd) DestroyWindow(dummyWnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);

        return ok;
    }

    bool InstallGameHooks()
    {
        SafeBindFromGameRenderer();

        REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSLightingShader[0] };
        oSetupGeometry = vtbl.write_vfunc(0x6, hkSetupGeometry);

        ConfigStore::Get().Log("Hooked RE::BSLightingShader::SetupGeometry vtable[6] via CommonLibSSE-NG (vtbl=%p, orig=%p).",
            reinterpret_cast<void*>(vtbl.address()), reinterpret_cast<void*>(oSetupGeometry.address()));
        return true;
    }
}
