#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include "inventory_runtime.hpp"
#include <Windows.h>
#include <intrin.h>
#include <cstdio>
#include "native_phase.hpp"
#include "phase_forwarding.hpp"
#include "relocated_block.hpp"
#include "tail_native_contract.hpp"
#include "native_contract.hpp"

namespace soulsInventory::native {
namespace {
RelocatedBlock phase;
NativeFrameFence nativeFence;
bool inventoryPrototypeRequested{}; // Explicit InventoryUnpause=1 only; default-off.
std::uint64_t loggedClears{},loggedRollbacks{},loggedOpens{},loggedCloses{};
std::atomic<bool> prototypeReported{};
std::atomic<std::uint64_t> relocated{};
std::atomic<bool> normalFrame{};
std::uintptr_t base{};
DWORD loaderThread{};
bool requested{};
std::atomic<unsigned> installation{}, installationFault{};
std::atomic<std::uint64_t> normal{}, skipped{}, refused{}, outside{};
HANDLE logFile{INVALID_HANDLE_VALUE};
using Start = void(*)();
using Counter = void(*)(void*);
using Wait = DWORD(WINAPI*)(HANDLE,DWORD,BOOL);
using Tail = std::uintptr_t(*)(std::uint32_t);
Tail originalTail{};
thread_local std::array<UiTailToken,64> tailTokens{};
#ifdef SOULS_OWNED_FIXTURE
void (*afterOriginalTailForOwnedFixture)(){};
#endif
Start originalStart{};
Counter originalCounter{};
Wait originalWait{};
std::array<std::uintptr_t,5> relays{};
std::array<std::array<std::uint8_t,7>,5> patches{};
constexpr std::array<std::uintptr_t,5> sites{0x5BAE08,0x648FC4,0x57CBC9,0x5BB1D0,0x648FFB};
constexpr std::array<std::size_t,5> lengths{5,7,6,5,5};

template<class T> T read(std::uintptr_t address) noexcept {
    // These are inspected native singleton fields, not an SDK class overlay.
    return *reinterpret_cast<volatile const T*>(address);
}
void log(const char* event, const Result* r=nullptr) noexcept {
    if(logFile==INVALID_HANDLE_VALUE)return;
    const auto error=GetLastError();
    char line[512]{};
    const int size=std::snprintf(line,sizeof(line),
        "event=%s install=%u installFault=%u normal=%llu skipped=%llu refused=%llu outside=%llu epoch=%llu outcome=%u faults=%u main=%u producer=%u wait=%u gameplay=0 relocated=%llu healthy=%u\n",
        event,installation.load(),installationFault.load(),normal.load(),skipped.load(),refused.load(),outside.load(),
        r?r->epoch:0, r?static_cast<unsigned>(r->outcome):0, r?r->faults:0, r?r->mainThread:0,r?r->producerThread:0,r?r->waitResult:0xFFFFFFFFu,relocated.load(),phase.healthy()?1u:0u);
    if(size>0 && static_cast<std::size_t>(size)<sizeof(line)){DWORD written{};WriteFile(logFile,line,static_cast<DWORD>(size),&written,nullptr);}
    SetLastError(error);
}
void record(const Result& r) noexcept {
    std::uint64_t count{};
    switch(r.outcome){
    case Outcome::normalBlockObserved:count=++normal;break;
    case Outcome::nativeGateSkipped:count=++skipped;break;
    case Outcome::refused:count=++refused;break;
    default:++outside;return;
    }
    // Bounded startup/lifecycle evidence, not a per-frame trace.
    if(count==1 || count==1024)log("phase",&r);
}
__declspec(noinline) void startHook() {
    const auto error=GetLastError();
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto frame=reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
    const auto serving=read<std::uintptr_t>(base+0x2FEB130);
    const auto finish=serving?read<std::uintptr_t>(serving+0x68):0;
    const auto current=serving?read<std::uint32_t>(serving+0x74):~0u;
    const auto thread=GetCurrentThreadId();
    SetLastError(error);
    normalFrame=phase.begin(thread,frame,serving,finish,current)!=0;
    (void)nativeFence.begin(thread,frame,caller,serving,finish,current);
    SetLastError(error);
    originalStart();
}
__declspec(noinline) std::uint8_t gateHook() noexcept {
    const auto error=GetLastError();
    const auto cookie=reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
    const auto thread=GetCurrentThreadId();
    auto result=read<std::uint8_t>(base+0x1F83242);
    if(normalFrame.load()){
        const auto serving=read<std::uintptr_t>(base+0x2FEB130);
        const auto current=serving?read<std::uint32_t>(serving+0x74):~0u;
        result=phase.gate(thread,serving,current,result);
    }
    // Every physical gate is bound, including outside a valid normal ticket.
    const auto admission=phase.drain().enter(thread,cookie,result==0);
    if(admission.token){
        bool stored{};
        for(auto& entry:tailTokens)if(!entry){entry=admission.token;stored=true;break;}
        if(!stored)phase.drain().complete({},thread,cookie); // Unknown binding fails closed.
    }
    SetLastError(error);
    return admission.nativeBody?0:(result?result:1);
}
__declspec(noinline) std::uintptr_t tailHook(std::uint32_t slot) {
    const auto incoming=GetLastError();
    const auto cookie=reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
    const auto thread=GetCurrentThreadId();
    UiTailToken token{};
    for(auto& entry:tailTokens){
        if(entry && entry.producer==thread && entry.gateCookie+OwnedUiDrain<>::tailCookieDelta==cookie){
            token=entry;entry={};break;
        }
    }
    // Capture the exact token before the native SetEvent can wake Main. The
    // marker follows native return; raw RAX is opaque (null-group RET is legal).
    SetLastError(incoming);
    const auto raw=originalTail(slot);
    const auto outgoing=GetLastError();
#ifdef SOULS_OWNED_FIXTURE
    if(afterOriginalTailForOwnedFixture)afterOriginalTailForOwnedFixture();
#endif
    phase.drain().complete(token,thread,cookie);
    SetLastError(outgoing);return raw;
}
__declspec(noinline) DWORD WINAPI waitHook(HANDLE handle,DWORD milliseconds,BOOL alertable) {
    const auto error=GetLastError();const auto thread=GetCurrentThreadId();
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());SetLastError(error);
    const auto result=originalWait(handle,milliseconds,alertable);
    const auto outgoing=GetLastError();
    const auto serving=read<std::uintptr_t>(base+0x2FEB130);
    const auto finish=serving?read<std::uintptr_t>(serving+0x68):0;
    const auto mode=serving?read<std::uint32_t>(serving+0x74):~0u;
    nativeFence.waited(thread,caller,serving,finish,mode,reinterpret_cast<std::uintptr_t>(handle),milliseconds,alertable!=FALSE,result);
    phase.waited(thread,reinterpret_cast<std::uintptr_t>(handle),milliseconds,alertable!=FALSE,result);
    SetLastError(outgoing);return result;
}
__declspec(noinline) void inventoryTelemetry(InventoryRuntime& runtime,const NativeFenceTicket& ticket) noexcept {
    const auto error=GetLastError();
    const auto clears=runtime.clearCount(),rollbacks=runtime.rollbackCount(),opens=runtime.openCount(),closes=runtime.closeCount();
    if(runtime.requested() && ((clears && (!loggedClears || clears-loggedClears>=1024)) || rollbacks!=loggedRollbacks || opens!=loggedOpens || closes!=loggedCloses || (runtime.failed() && !prototypeReported.exchange(true)))){
        if(logFile!=INVALID_HANDLE_VALUE){char line[512]{};const int size=std::snprintf(line,sizeof(line),"event=inventory-runtime requested=1 faults=%u clears=%llu rollbacks=%llu before=%u after=%u fence=%llu opens=%llu openGen=%llu openIdentity=%llu openFence=%llu openFlags=%u uiHealthy=%u nativeValid=%u openWitness=%u closes=%llu closedGen=%llu\n",runtime.faults(),clears,rollbacks,runtime.beforeFlags(),runtime.afterFlags(),ticket.sequence,opens,runtime.openGeneration(),static_cast<unsigned long long>(runtime.openIdentity()),runtime.openFence(),runtime.openFlags(),phase.drain().state().healthy?1u:0u,ticket.valid?1u:0u,runtime.openWitness(),closes,runtime.closeGeneration());DWORD written{};if(size>0 && static_cast<std::size_t>(size)<sizeof(line))WriteFile(logFile,line,static_cast<DWORD>(size),&written,nullptr);}
        loggedClears=clears;loggedRollbacks=rollbacks;loggedOpens=opens;loggedCloses=closes;
    }
    SetLastError(error);
}
__declspec(noinline) void lateHook(void* argument) {
    const auto error=GetLastError();
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto frame=reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
    const auto thread=GetCurrentThreadId();SetLastError(error);
    originalCounter(argument);
    const auto outgoing=GetLastError();
    const auto expectedNormal=normalFrame.load();
    const auto ticket=nativeFence.takeAtLate(thread,frame,caller);
    auto& runtime=InventoryRuntime::resident();runtime.observeFence(ticket,expectedNormal);runtime.observeUi(phase.drain().state());
    const bool replay=!runtime.requested() || (ticket.valid && !runtime.failed());
    normalFrame=false;
    const auto result=[&]{
        try{return phase.late(thread,frame,replay,
        [&]()->bool{
            if(!runtime.beforeMessages(ticket,phase.drain()))return false;
            try{reinterpret_cast<void(*)(void*)>(base+0xF1A770)(reinterpret_cast<void*>(read<std::uintptr_t>(base+0x1F83200)));}
            catch(...){runtime.abortBody();throw;}
            return runtime.afterMessages();
        },
        []{reinterpret_cast<void(*)(void*)>(base+0xF1B430)(reinterpret_cast<void*>(read<std::uintptr_t>(base+0x1F83200)));},
        []{return reinterpret_cast<void*(*)()>(base+0x90E100)();},
        [](void* console){reinterpret_cast<void(*)(void*)>(base+0x90E1F0)(console);});
        }catch(...){runtime.abortBody();runtime.afterMain(ticket,phase.drain());inventoryTelemetry(runtime,ticket);log("relocation-exception");throw;}
    }();
    runtime.observeUi(phase.drain().state());runtime.afterMain(ticket,phase.drain());
    inventoryTelemetry(runtime,ticket);
    if(result.executed){
        const auto count=++relocated;
        if(count==1 || count==1024)log("relocated",&result.phase);
    }
    record(result.phase);SetLastError(outgoing);
}
bool equal(std::uintptr_t address,const std::uint8_t* bytes,std::size_t size) noexcept {
    return std::memcmp(reinterpret_cast<const void*>(address),bytes,size)==0;
}
bool mapped(std::uintptr_t rva,std::size_t size) noexcept {
    if(rva>contract::imageSize || size>contract::imageSize-rva)return false;
    auto address=base+rva;const auto end=address+size;
    while(address<end){
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<void*>(address),&region,sizeof(region)) || region.State!=MEM_COMMIT ||
           region.AllocationBase!=reinterpret_cast<void*>(base) || (region.Protect&(PAGE_GUARD|PAGE_NOACCESS)) ||
           !(region.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
        const auto next=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(next<=address)return false;address=next;
    }
    return true;
}
bool earlyRoute() noexcept {
    if(!base || GetCurrentThreadId()!=loaderThread)return false;
    if(!mapped(0,0x2000))return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<0 || dos->e_lfanew>0x1000)return false;
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    if(pe->Signature!=IMAGE_NT_SIGNATURE || pe->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64 ||
       pe->FileHeader.TimeDateStamp!=contract::timestamp || pe->OptionalHeader.SizeOfImage!=contract::imageSize)return false;
    // This exact normal initializer activation constructs the serving route and
    // registers the UI job only AFTER synchronous InputLoaded returns. Existing
    // pool threads do not by themselves make those not-yet-created routes live.
    std::array<void*,48> stack{};
    const auto count=CaptureStackBackTrace(0,static_cast<DWORD>(stack.size()),stack.data(),nullptr);
    constexpr std::array<std::uintptr_t,3> required{0x5B51DC,0x5B6240,0x5B42A7};
    std::size_t found{};
    for(unsigned i=0;i<count && found<required.size();++i)
        if(reinterpret_cast<std::uintptr_t>(stack[i])==base+required[found])++found;
    if(found!=required.size())return false;
    for(auto rva:{0x2FEB7A0u,0x2FEB130u,0x2FEB138u})
        if(!mapped(rva,8) || read<std::uintptr_t>(base+rva))return false;
    return true;
}
bool contracts() noexcept {
    for(const auto& c:contract::ranges)if(!mapped(c.rva,c.bytes.size()) || !equal(base+c.rva,c.bytes.data(),c.bytes.size()))return false;
    // Forward the actual counter function. Known stock and no-op Engine Fixes
    // entry contracts are allowed; no installed-tool version/hash ceiling.
    if(!mapped(0xC3EAE0,4) || !mapped(0x157F108,8))return false;
    const auto* counter=reinterpret_cast<const std::uint8_t*>(base+0xC3EAE0);
    constexpr std::array<std::uint8_t,4> stock{0xFF,0x41,0x78,0xC3};
    if(counter[0]!=0xC3 && !equal(base+0xC3EAE0,stock.data(),stock.size()))return false;
    const auto target=read<std::uintptr_t>(base+0x157F108);
    const auto resolved=reinterpret_cast<std::uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"WaitForSingleObjectEx"));
    if(!target || !resolved || target!=resolved)return false;
    if(!mapped(0xC7D260,tail_contract::signal.size()) || !equal(base+0xC7D260,tail_contract::signal.data(),tail_contract::signal.size()) || !mapped(0x157F0F8,8))return false;
    const auto setEvent=read<std::uintptr_t>(base+0x157F0F8);
    if(!setEvent || setEvent!=reinterpret_cast<std::uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"SetEvent")))return false;
    originalWait=reinterpret_cast<Wait>(target);
    return true;
}
bool prepare() {
    originalStart=reinterpret_cast<Start>(base+0x57CB10);
    originalCounter=reinterpret_cast<Counter>(base+0xC3EAE0);
    originalTail=reinterpret_cast<Tail>(base+0xC7D260);
    const std::array<std::uintptr_t,5> destinations{
        reinterpret_cast<std::uintptr_t>(&startHook),reinterpret_cast<std::uintptr_t>(&gateHook),
        reinterpret_cast<std::uintptr_t>(&waitHook),reinterpret_cast<std::uintptr_t>(&lateHook),reinterpret_cast<std::uintptr_t>(&tailHook)};
    auto& trampoline=SKSE::GetTrampoline();
    if(trampoline.free_size()<5*14)return false;
    for(std::size_t i=0;i<sites.size();++i){
        auto* relay=trampoline.allocate<std::array<std::uint8_t,14>>();
        *relay={0xFF,0x25,0,0,0,0};std::memcpy(relay->data()+6,&destinations[i],8);
        relays[i]=reinterpret_cast<std::uintptr_t>(relay);
        const auto offset=static_cast<std::int64_t>(relays[i])-static_cast<std::int64_t>(base+sites[i]+5);
        if(offset<INT32_MIN || offset>INT32_MAX)return false;
        auto& patch=patches[i];patch.fill(0x90);patch[0]=i==4?0xE9:0xE8;
        const auto displacement=static_cast<std::int32_t>(offset);std::memcpy(patch.data()+1,&displacement,4);
        if(i==1){patch[5]=0x84;patch[6]=0xC0;} // TEST AL,AL; original JNE follows.
        if(!FlushInstructionCache(GetCurrentProcess(),relay->data(),relay->size()))return false;
    }
    return true;
}
bool publish() noexcept {
    // All five originals/state/relays exist first. Any post-write refusal keeps
    // this DLL resident and forwarding; no unload or speculative hot rollback.
    for(std::size_t i=0;i<sites.size();++i){
        auto* at=reinterpret_cast<void*>(base+sites[i]);DWORD previous{};
        if(!VirtualProtect(at,lengths[i],PAGE_EXECUTE_READWRITE,&previous))return false;
        std::memcpy(at,patches[i].data(),lengths[i]);
        const bool flushed=FlushInstructionCache(GetCurrentProcess(),at,lengths[i])!=FALSE;
        DWORD replaced{};const bool restored=VirtualProtect(at,lengths[i],previous,&replaced)!=FALSE;
        if(!flushed || !restored || !equal(base+sites[i],patches[i].data(),lengths[i]))return false;
    }
    return true;
}
}
void configureInventory(bool enabled) noexcept {inventoryPrototypeRequested=enabled;}
void configure(bool observe) noexcept {
    requested=observe;loaderThread=GetCurrentThreadId();base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
}
void inputLoaded() noexcept {
    if(!requested)return;
    unsigned expected{};if(!installation.compare_exchange_strong(expected,1))return;
    try {
        if(!earlyRoute()){installationFault=2;installation=3;return;}
        if(!nativeFence.configure(base,loaderThread) || !InventoryRuntime::resident().configure(base,loaderThread,phase.drain(),inventoryPrototypeRequested)){installationFault=8;installation=3;return;}
        // SKSEPlugin_Load runs under loader lock on this VR route. Resolve the
        // shell log path only here, after the verified constructor callback.
        auto directory=SKSE::log::log_directory();
        if(directory){auto path=*directory/L"SkyrimSoulsVR-inventory.log";
            logFile=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);}
        if(logFile==INVALID_HANDLE_VALUE){installationFault=1;installation=3;return;}
        if(!contracts()){installationFault=3;installation=3;log("refused-native-contract");return;}
        if(!prepare()){installationFault=4;installation=3;log("refused-relay");return;}
        if(!earlyRoute() || !contracts()){installationFault=5;installation=3;log("refused-before-publication");return;}
        if(!publish()){phase.fail();installationFault=6;installation=3;log("refused-publication-resident");return;}
        installation=2;log(inventoryPrototypeRequested?"installed-inventory-unpause":"installed-relocation-no-unpause");
    }catch(...){phase.fail();installationFault=7;installation=3;log("refused-exception-resident");}
}
void lifecycle(std::uint32_t type) noexcept {
    if(type==SKSE::MessagingInterface::kInputLoaded)inputLoaded();
    if(type==SKSE::MessagingInterface::kDataLoaded || type==SKSE::MessagingInterface::kPostLoadGame ||
       type==SKSE::MessagingInterface::kNewGame)log("lifecycle");
}
}
