#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include "config_store.h"
#include "hooks.h"
#include "smf_bridge.h"

#include <Windows.h>
#include <string_view>

using namespace std::literals;

// Compile-time verification that CommonLibSSE-NG has built-in RUNTIME_SSE_1_7_104 support
static_assert(SKSE::RUNTIME_SSE_1_7_104 == REL::Version(1, 7, 104, 0),
    "CommonLibSSE-NG must provide built-in SKSE::RUNTIME_SSE_1_7_104");

SKSEPluginInfo(
    .Version = { 2, 0, 0, 0 },
    .Name = "StockingOil"sv,
    .Author = "StockingOil"sv,
    .SupportEmail = ""sv,
    .StructCompatibility = SKSE::StructCompatibility::Independent,
    .RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary
)

static void OnSKSEMessage(SKSE::MessagingInterface::Message* msg)
{
    if (!msg) return;

    if (msg->type == SKSE::MessagingInterface::kPostLoad) {
        ConfigStore::Get().Log("SKSE kPostLoad received. Registering SKSE Menu Framework...");
        SMFBridge::Register();
    } else if (msg->type == SKSE::MessagingInterface::kDataLoaded) {
        ConfigStore::Get().Log("SKSE kDataLoaded received. Installing CommonLibSSE-NG BSLightingShader + DrawIndexed hooks...");
        Hooks::InstallGameHooks();
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);

    auto& store = ConfigStore::Get();
    store.InitPaths();

    const auto ver = a_skse->RuntimeVersion();
    const bool is17104OrNewer = (ver >= SKSE::RUNTIME_SSE_1_7_104);
    store.Log("StockingOil 2.0 (CommonLibSSE-NG, SE/AE/1.7.104/VR Universal) loading...");
    store.Log("Detected Skyrim runtime version: %u.%u.%u.%u (AE=%d, VR=%d, >=1.7.104=%d)",
        ver.major(), ver.minor(), ver.patch(), ver.build(),
        REL::Module::IsAE() ? 1 : 0,
        REL::Module::IsVR() ? 1 : 0,
        is17104OrNewer ? 1 : 0);

    store.Load();

    if (!Hooks::InstallD3D11Hooks()) {
        store.Log("WARNING: D3D11 hooks failed.");
    }

    if (auto* messaging = SKSE::GetMessagingInterface()) {
        messaging->RegisterListener("SKSE", OnSKSEMessage);
    }

    return true;
}
