#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <charconv>
#include <SimpleIni.h>
#include "loader.hpp"
#include "version.hpp"
#include "menu_policy.hpp"
#include "native_phase.hpp"

namespace soulsInventory::native {void configureInventory(bool enabled) noexcept;}
namespace controllerMenus {void install(MenuSettings settings, bool chainForeign) noexcept; bool isActive() noexcept;}
namespace skyuiGate {bool install(unsigned long startupThreadId) noexcept; void warnPlayer() noexcept;}
namespace soulsLoader {namespace {
controllerMenus::MenuSettings menus{};
bool skyuiControllerGate{}, gateWarning{}, chainForeignHandlers{};
unsigned long startupThreadId{};
bool observeNormalPhase{},inventoryUnpause{};
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
std::atomic<std::uint32_t> phase{},why{},queries{},loads{},registrations{},mask{},events{},ignored{},duplicates{},configPresent{},runtime{},skse{};
constexpr std::uint32_t skseFloor=(2u<<24)|(12u<<4),runtimeFloor=(1u<<24)|(4u<<16)|(15u<<4);
Why valid(const SKSE::QueryInterface* api) noexcept {
    if(!api)return Why::argument;
    if(api->IsEditor())return Why::editor;
    const auto& raw=*reinterpret_cast<const SKSE::Impl::SKSEInterface*>(api);
#ifndef SOULS_OMIT_RUNTIME_CHECK
    if((raw.runtimeVersion&0xFu)!=1 || (raw.runtimeVersion&~0xFu)<runtimeFloor)return Why::runtime;
#endif
    if(raw.skseVersion<skseFloor)return Why::skse;
    return Why::none;
}
bool pointerPrefix(const SKSE::LoadInterface* api) noexcept {
    const auto& raw=*reinterpret_cast<const SKSE::Impl::SKSEInterface*>(api);
    return raw.QueryInterface && raw.GetPluginHandle && raw.GetReleaseIndex && raw.GetPluginInfo;
}
void message(SKSE::MessagingInterface::Message* msg) noexcept {
    if(!msg || !msg->sender || std::strcmp(msg->sender,"SKSE")){++ignored;return;}
    if (menus.any() && skyuiControllerGate && msg->type == SKSE::MessagingInterface::kPostLoad)
        gateWarning = skyuiGate::install(startupThreadId);
    if ((menus.any() || menus.journalInputTrace || menus.menuDiagnostics) && msg->type == SKSE::MessagingInterface::kDataLoaded) {
        controllerMenus::install(menus, chainForeignHandlers);
        // SkyUI VR is loaded but the gate could not install, and the menus are unpaused: tell the player.
        if (gateWarning && controllerMenus::isActive()) skyuiGate::warnPlayer();
    }
    soulsInventory::native::lifecycle(msg->type);
    unsigned bit{};
    switch(msg->type){
    case SKSE::MessagingInterface::kPostLoad:bit=1;break;
    case SKSE::MessagingInterface::kPostPostLoad:bit=2;break;
    case SKSE::MessagingInterface::kInputLoaded:bit=4;break;
    case SKSE::MessagingInterface::kDataLoaded:bit=8;break;
    default:++ignored;return;
    }
    ++events;if(mask.fetch_or(bit)&bit)++duplicates;
}
Why config(){
    HMODULE self{};std::array<wchar_t,1024> path{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&config),&self))return Why::configIo;
    const auto size=GetModuleFileNameW(self,path.data(),static_cast<DWORD>(path.size()));
    if(!size || size>=path.size())return Why::configIo;
    auto iniPath=std::filesystem::path(path.data());iniPath.replace_extension(L".ini");
    const auto file=CreateFileW(iniPath.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE){const auto error=GetLastError();return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND?Why::none:Why::configIo;}
    struct Close {HANDLE file;~Close(){CloseHandle(file);}} close{file};
    configPresent=1;LARGE_INTEGER length{};
    if(!GetFileSizeEx(file,&length) || length.QuadPart<0 || length.QuadPart>4096)return Why::configIo;
    std::array<char,4097> bytes{};DWORD read{};
    if(!ReadFile(file,bytes.data(),static_cast<DWORD>(length.QuadPart),&read,nullptr) || read!=static_cast<DWORD>(length.QuadPart))return Why::configIo;
    if(std::memchr(bytes.data(),0,read))return Why::configValue;
    CSimpleIniA ini;
    if(ini.LoadData(bytes.data(),read)<0)return Why::configValue;
#ifdef SOULS_EXPERIMENTAL_INVENTORY
    // Experimental inventory runtime (not in release builds; release builds ignore these keys).
    const auto* value=ini.GetValue("General","GameplayEnabled","0");
    if(std::strcmp(value,"0"))return !std::strcmp(value,"1")?Why::unsupportedGameplay:Why::configValue;
    {
        const auto* observe=ini.GetValue("General","RelocateNormalPhase","0");
        if(std::strcmp(observe,"0") && std::strcmp(observe,"1"))return Why::configValue;
        const auto* unpause=ini.GetValue("General","InventoryUnpause","0");
        if(std::strcmp(unpause,"0") && std::strcmp(unpause,"1"))return Why::configValue;
        observeNormalPhase=!std::strcmp(observe,"1");inventoryUnpause=!std::strcmp(unpause,"1");
    }
#endif
    {
        const auto readSwitch = [&](const char* key, bool fallback, bool& result) {
            const auto* value = ini.GetValue("General", key, fallback ? "1" : "0");
            if (std::strcmp(value, "0") && std::strcmp(value, "1")) return false;
            result = !std::strcmp(value, "1");
            return true;
        };
#ifdef SOULS_RELEASE_BUILD
        constexpr bool priorityDefault = true;
#else
        constexpr bool priorityDefault = false;
#endif
        bool enabled{}, legacyMagic{}, legacyStickGuard{};
        if (!readSwitch("ControllerMenus", false, enabled) ||
            !readSwitch("MagicUnpause", false, legacyMagic) ||
            !readSwitch("TweenMenu", true, menus.selector) ||
            !readSwitch("InventoryMenu", true, menus.inventory) ||
            !readSwitch("MagicMenu", legacyMagic, menus.magic) ||
            !readSwitch("FavoritesMenu", true, menus.favorites) ||
            !readSwitch("ContainerMenu", true, menus.container) ||
            !readSwitch("BarterMenu", true, menus.barter) ||
            !readSwitch("GiftMenu", true, menus.gift) ||
            !readSwitch("Pickpocket", true, menus.pickpocket) ||
            !readSwitch("FollowerGear", true, menus.followerGear) ||
            !readSwitch("BookMenu", false, menus.book) ||
            !readSwitch("LockpickingMenu", false, menus.lockpicking) ||
#ifdef SOULS_RELEASE_BUILD
            !readSwitch("JournalMenu", false, menus.journalBrowseExperiment) ||
#else
            !readSwitch("BookDeferredUnpause", false, menus.bookDeferredUnpause) ||
            !readSwitch("TrainingMenu", false, menus.training) ||
            !readSwitch("JournalBrowseExperiment", false, menus.journalBrowseExperiment) ||
            !readSwitch("JournalInputTrace", false, menus.journalInputTrace) ||
            !readSwitch("MenuDiagnostics", false, menus.menuDiagnostics) ||
            !readSwitch("NativeTradeDialogue", false, menus.nativeTradeDialogue) ||
#endif
            !readSwitch("SuppressJumpAndCrouchInMenus", priorityDefault, legacyStickGuard) ||
            !readSwitch("MenuControllerPriority", legacyStickGuard, menus.menuControllerPriority) ||
            !readSwitch("SkyUIControllerGate", true, skyuiControllerGate) ||
            !readSwitch("ChainForeignHandlers", true, chainForeignHandlers))
            return Why::configValue;
        const auto* distance = ini.GetValue("General", "AutoCloseDistance", "3.0");
        const auto* end = distance + std::strlen(distance);
        const auto parsed = std::from_chars(distance, end, menus.autoCloseDistance, std::chars_format::general);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(menus.autoCloseDistance) ||
            menus.autoCloseDistance < 0)
            return Why::configValue;
        // Preserve the legacy contradiction check when no explicit MagicMenu replaces it.
        if (!enabled && legacyMagic && !ini.GetValue("General", "MagicMenu", nullptr))
            return Why::configValue;
#ifdef SOULS_RELEASE_BUILD
        menus.bookDeferredUnpause = menus.book;
        menus.nativeTradeDialogue = menus.followerGear || menus.barter;
#endif
        if (!enabled) menus = {};
#ifdef SOULS_EXPERIMENTAL_INVENTORY
        if(menus.any() && (inventoryUnpause || observeNormalPhase))return Why::configValue;
        if(inventoryUnpause && !observeNormalPhase)return Why::configValue;
#endif
        return Why::none;
    }
}
bool refuse(Why reason) noexcept {why=static_cast<std::uint32_t>(reason);phase=static_cast<std::uint32_t>(Phase::refused);return false;}
}}
extern "C" __declspec(dllexport) bool SKSEPlugin_Query(const SKSE::QueryInterface* api,SKSE::PluginInfo* info) noexcept {
    ++soulsLoader::queries;
    if(!info)return false;
    info->infoVersion=SKSE::PluginInfo::kVersion;info->name="SkyrimSoulsVRInventory";info->version=SOULS_VERSION_PACKED;
    return soulsLoader::valid(api)==soulsLoader::Why::none;
}
extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const SKSE::LoadInterface* api) noexcept {
    using namespace soulsLoader;++loads;
    startupThreadId=GetCurrentThreadId();  // the thread SKSE loads plugins on (telemetry only)
    std::uint32_t expected=static_cast<std::uint32_t>(Phase::fresh);
    if(!phase.compare_exchange_strong(expected,static_cast<std::uint32_t>(Phase::loading)))return expected==static_cast<std::uint32_t>(Phase::loaded);
    const auto preflight=valid(api);if(preflight!=Why::none)return refuse(preflight);
    if(!pointerPrefix(api))return refuse(Why::interfacePointer);
    const auto& raw=*reinterpret_cast<const SKSE::Impl::SKSEInterface*>(api);runtime=raw.runtimeVersion;skse=raw.skseVersion;
    try{
        const auto parsed=config();if(parsed!=Why::none)return refuse(parsed);
        const auto messaging=api->QueryInterface<SKSE::MessagingInterface>(SKSE::LoadInterface::kMessaging);
        const auto* proxy=reinterpret_cast<const SKSE::Impl::SKSEMessagingInterface*>(messaging);
        if(!proxy || proxy->interfaceVersion<2 || !proxy->RegisterListener || !proxy->GetEventDispatcher || api->GetPluginHandle()==static_cast<SKSE::PluginHandle>(-1))return refuse(Why::messaging);
        const auto object=api->QueryInterface<SKSE::ObjectInterface>(SKSE::LoadInterface::kObject);
        const auto* objects=reinterpret_cast<const SKSE::Impl::SKSEObjectInterface*>(object);
        if(objects && (!objects->GetDelayFunctorManager || !objects->GetObjectRegistry || !objects->GetPersistentObjectStorage))return refuse(Why::interfacePointer);
        const auto trampolineSize = (menus.menuControllerPriority ? 192u : 128u) +
            (menus.lockpicking ? 32u : 0u) + (menus.nativeTradeDialogue ? 96u : 0u) +
            (menus.nativeTradeDialogue && menus.followerGear ? 16u : 0u);
        SKSE::Init(api,{.log=false,.trampoline=observeNormalPhase || menus.any(),.trampolineSize=trampolineSize});
        if(SKSE::GetMessagingInterface()!=messaging)return refuse(Why::messaging);
        soulsInventory::native::configure(observeNormalPhase);
        soulsInventory::native::configureInventory(inventoryUnpause);
        const bool registered=messaging->RegisterListener("SKSE",message);
#ifndef SOULS_OMIT_REGISTRATION_GUARD
        if(!registered)return refuse(Why::registration);
#else
        (void)registered;
#endif
        // SKSE retains this callback for process lifetime. Nothing fallible follows.
        ++registrations;phase=static_cast<std::uint32_t>(Phase::loaded);return true;
    }catch(...){return refuse(Why::exception);}
}
extern "C" __declspec(dllexport) bool SkyrimSoulsVRLoader_Status(soulsLoader::Snapshot* out,std::uint32_t bytes) noexcept {
    if(!out || bytes!=sizeof(*out))return false;
    using namespace soulsLoader;
    *out={sizeof(*out),1,phase.load(),why.load(),queries.load(),loads.load(),registrations.load(),mask.load(),events.load(),ignored.load(),duplicates.load(),configPresent.load(),runtime.load(),skse.load()};
    return true;
}
