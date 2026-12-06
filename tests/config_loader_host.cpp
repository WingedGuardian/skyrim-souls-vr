// Typed owned SKSE proxy: invokes the actual loader exports and actual SDK Init.
#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include "loader.hpp"
#include "version.hpp"
#include <cstdio>

namespace {
std::string mode;
unsigned queries{},dispatchers{},registrationCalls{},handles{},releases{},pluginInfoCalls{},tasks{},pools{},otherRegistrations{};
std::size_t poolBytes{};
SKSE::MessagingInterface::EventCallback* listener{};
void submitted(void*){++tasks;}
void* pool(SKSE::PluginHandle,std::size_t size){++pools;poolBytes=size;return VirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);}
bool scaleform(const char*,void*){++otherRegistrations;return false;}
void inventory(void*){++otherRegistrations;}
bool papyrus(void*){++otherRegistrations;return false;}
void* dispatcher(std::uint32_t){++dispatchers;return nullptr;}
bool registration(SKSE::PluginHandle handle,const char* sender,void* callback){
    ++registrationCalls;
    if(handle!=17 || !sender || std::strcmp(sender,"SKSE") || !callback || mode=="registration-failure" || mode=="duplicate-failure")return false;
    listener=reinterpret_cast<SKSE::MessagingInterface::EventCallback*>(callback);return true;
}
SKSE::Impl::SKSEMessagingInterface messaging{2,registration,nullptr,dispatcher};
SKSE::Impl::SKSETaskInterface task{2,submitted,submitted};
SKSE::Impl::SKSETrampolineInterface trampoline{1,pool,pool};
SKSE::Impl::SKSEScaleformInterface scaleformApi{2,scaleform,inventory};
SKSE::Impl::SKSEPapyrusInterface papyrusApi{SKSE::PapyrusInterface::kVersion,papyrus};
SKSE::Impl::SKSESerializationInterface serialization{};
SKSE::Impl::SKSEObjectInterface object{}; // Only supplied as an explicitly malformed prefix contrast.
void* query(std::uint32_t id){
    ++queries;
    switch(id){
    case SKSE::LoadInterface::kMessaging:return mode=="missing-messaging"?nullptr:&messaging;
    case SKSE::LoadInterface::kTask:return &task;
    case SKSE::LoadInterface::kTrampoline:return &trampoline;
    case SKSE::LoadInterface::kScaleform:return &scaleformApi;
    case SKSE::LoadInterface::kPapyrus:return &papyrusApi;
    case SKSE::LoadInterface::kSerialization:return &serialization;
    case SKSE::LoadInterface::kObject:return mode=="bad-object-prefix"?&object:nullptr;
    default:return nullptr;
    }
}
SKSE::PluginHandle handle(){++handles;return mode=="invalid-handle"?static_cast<SKSE::PluginHandle>(-1):17;}
std::uint32_t release(){++releases;return 12;}
const void* pluginInfo(const char*){++pluginInfoCalls;return nullptr;}
void send(const char* sender,unsigned type,void* payload){
    SKSE::MessagingInterface::Message message{sender,type,0xFFFFFFFF,payload};listener(&message);
}
}
int wmain(int argc,wchar_t** argv){
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    if(argc!=3)return 10;
    for(const auto c:std::wstring_view(argv[1])){if(c>127)return 10;mode.push_back(static_cast<char>(c));}
    serialization.version=SKSE::SerializationInterface::kVersion;object.interfaceVersion=SKSE::ObjectInterface::kVersion;
    if(mode=="old-messaging")messaging.interfaceVersion=1;
    if(mode=="future-messaging")messaging.interfaceVersion=3;
    if(mode=="null-registration")messaging.RegisterListener=nullptr;
    if(mode=="null-dispatcher")messaging.GetEventDispatcher=nullptr;
    SKSE::Impl::SKSEInterface proxy{0x020000C0,0x010400F1,0,0,query,handle,release,pluginInfo};
    if(mode=="editor")proxy.isEditor=1;
    if(mode=="non-vr")proxy.runtimeVersion=0x01050610;
    if(mode=="old-vr")proxy.runtimeVersion=0x01030001;
    if(mode=="old-skse")proxy.skseVersion=0x020000B0;
    if(mode=="future-runtime")proxy.runtimeVersion=0x01040101;
    if(mode=="future-skse")proxy.skseVersion=0x02010000;
    if(mode=="null-query-function")proxy.QueryInterface=nullptr;
    if(mode=="null-handle-function")proxy.GetPluginHandle=nullptr;
    if(mode=="null-release-function")proxy.GetReleaseIndex=nullptr;
    if(mode=="null-plugininfo-function")proxy.GetPluginInfo=nullptr;
    const auto module=LoadLibraryW(argv[2]);if(!module)return 11;
    using Query=bool(*)(const SKSE::QueryInterface*,SKSE::PluginInfo*);
    using Load=bool(*)(const SKSE::LoadInterface*);
    using Status=bool(*)(soulsLoader::Snapshot*,std::uint32_t);
    const auto queryExport=reinterpret_cast<Query>(GetProcAddress(module,"SKSEPlugin_Query"));
    const auto loadExport=reinterpret_cast<Load>(GetProcAddress(module,"SKSEPlugin_Load"));
    const auto statusExport=reinterpret_cast<Status>(GetProcAddress(module,"SkyrimSoulsVRLoader_Status"));
    if(!queryExport || !loadExport || !statusExport)return 12;
    const auto api=mode=="null-api"?nullptr:reinterpret_cast<const SKSE::LoadInterface*>(&proxy);
    SKSE::PluginInfo info{};
    const bool queried=queryExport(api,mode=="null-info"?nullptr:&info);
    bool loaded{},second{};
    if(mode!="null-info")loaded=loadExport(api);
    if(mode=="duplicate-load" || mode=="duplicate-failure")second=loadExport(api);
    if(listener){
        // Deliberately reordered startup notifications; no cross-message order is claimed.
        send("SKSE",SKSE::MessagingInterface::kDataLoaded,reinterpret_cast<void*>(1));
        send("SKSE",SKSE::MessagingInterface::kPostLoad,reinterpret_cast<void*>(1));
        // Config-only actor: do not invoke native InputLoaded/log initialization.
        send("SKSE",SKSE::MessagingInterface::kPostPostLoad,reinterpret_cast<void*>(1));
        send("SKSE",SKSE::MessagingInterface::kDataLoaded,reinterpret_cast<void*>(1));
        listener(nullptr);send("Foreign",SKSE::MessagingInterface::kPostLoad,reinterpret_cast<void*>(1));
        send(nullptr,SKSE::MessagingInterface::kPostLoad,reinterpret_cast<void*>(1));
        send("SKSE",SKSE::MessagingInterface::kSaveGame,reinterpret_cast<void*>(1));
        send("SKSE",0xFFFFFFFF,reinterpret_cast<void*>(1));
    }
    soulsLoader::Snapshot state;
    if(!statusExport(&state,sizeof(state)))return 13;
    const bool statusRefusals=!statusExport(nullptr,sizeof(state)) && !statusExport(&state,sizeof(state)-1);
    std::printf("{\"query\":%u,\"load\":%u,\"second_load\":%u,\"info_valid\":%u,\"status_refusals\":%u,\"sdk_queries\":%u,\"sdk_dispatchers\":%u,\"registration_calls\":%u,\"get_handles\":%u,\"get_releases\":%u,\"get_plugininfo\":%u,\"tasks\":%u,\"pools\":%u,\"pool_bytes\":%zu,\"other_registrations\":%u,\"listener\":%u,\"packet_hex\":\"",
        queried,loaded,second,info.infoVersion==1 && info.name && std::strcmp(info.name,"SkyrimSoulsVRInventory")==0 && info.version==SOULS_VERSION_PACKED,statusRefusals,
        queries,dispatchers,registrationCalls,handles,releases,pluginInfoCalls,tasks,pools,poolBytes,otherRegistrations,listener!=nullptr);
    const auto* bytes=reinterpret_cast<const unsigned char*>(&state);
    for(std::size_t i=0;i<sizeof(state);++i)std::printf("%02x",bytes[i]);std::puts("\"}");return 0;
}
