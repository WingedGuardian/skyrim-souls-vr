// Actual isolated product wrappers and copied 64-byte job in owned executable
// memory. Native callees below are authored actors, never fabricated SDK menus.
#define SOULS_OWNED_FIXTURE 1
#include "native.cpp"
#include <new>
#include <stdexcept>
using namespace soulsInventory;
using namespace soulsInventory::native;
namespace {
std::atomic<unsigned> checks{},messages{},movies{},getters{},consoles{},tails{},starts{},counters{};
std::atomic<bool> throwMessage{},claimAndFault{},requireMainBody{true};
std::atomic<std::uintptr_t> nativeRaw{0xFEDCBA9876543210ull},workerRaw{};
std::atomic<DWORD> incomingTailError{},workerError{};
UiOwnerToken authoredOwner{};
std::uintptr_t servingAddress{};
HANDLE finishEvent{},markerArrived{},releaseMarker{},worker{};
void check(bool value,const char* name){++checks;if(!value)throw std::runtime_error(name);}
void write(std::uintptr_t at,const void* value,std::size_t size){std::memcpy(reinterpret_cast<void*>(at),value,size);}
template<class T> void put(std::uintptr_t at,T value){write(at,&value,sizeof(value));}
void jump(std::uintptr_t at,std::uintptr_t target){std::array<std::uint8_t,14> bytes{0xFF,0x25};std::memcpy(bytes.data()+6,&target,8);write(at,bytes.data(),bytes.size());}
void messageActor(void* ui){
    check(phase.drain().state().mainActive==requireMainBody.load(),"actual message body Main guard state");
    if(throwMessage.exchange(false)){SetLastError(6789);throw std::runtime_error("authored callback exception");}
    check(ui==reinterpret_cast<void*>(0x1234),"messages exact original UI argument");++messages;
    if(claimAndFault.exchange(false)){
        // Authored scalar ownership marker only; no menu or pause flag exists.
        authoredOwner=phase.drain().claim(0xABCD,GetCurrentThreadId());
        check(static_cast<bool>(authoredOwner),"claim only during admitted actual Main body");phase.fail();
    }
}
void movieActor(void* ui){check(phase.drain().state().mainActive==requireMainBody.load(),"movies within same Main guard");check(ui==reinterpret_cast<void*>(0x1234),"movies exact UI");check(messages==movies+1,"messages before movies");++movies;}
void* getterActor(){check(phase.drain().state().mainActive==requireMainBody.load(),"getter within same Main guard");++getters;return reinterpret_cast<void*>(0x5678);}
void consoleActor(void* value){check(phase.drain().state().mainActive==requireMainBody.load(),"execute within same Main guard");check(value==reinterpret_cast<void*>(0x5678),"console exact returned singleton");check(getters==consoles+1,"getter precedes execute");++consoles;}
std::uintptr_t tailActor(std::uint32_t slot){incomingTailError=GetLastError();check(slot==2,"tail forwards original slot exactly");++tails;SetEvent(finishEvent);SetLastError(2468);return nativeRaw.load();}
void startActor(){++starts;put(servingAddress+0x74,std::uint32_t{1});}
void counterActor(void* argument){check(argument==reinterpret_cast<void*>(0x9ABC),"counter exact original argument");++counters;SetLastError(4321);}
void delayedMarker(){SetEvent(markerArrived);check(WaitForSingleObject(releaseMarker,5000)==WAIT_OBJECT_0,"owned delayed-marker release");}
void finishWorker(){
    SetEvent(releaseMarker);check(WaitForSingleObject(worker,5000)==WAIT_OBJECT_0,"worker exits after Main was already allowed to run");
    CloseHandle(worker);worker=nullptr;
    check(workerRaw==nativeRaw,"64-byte job returns opaque native raw RAX unchanged");check(workerError==2468,"tail restores outgoing LastError after completion bookkeeping/delay");
    const auto state=phase.drain().state();check(!state.pending && !state.nativeBodies,"actual TLS/cookie tail completes exact pending token");
}
__declspec(noinline) void cycle(std::uint8_t gate,bool forwardingAfterFault=false){
    put(servingAddress+0x74,std::uint32_t{0});put(base+0x1F83242,gate);
    ResetEvent(finishEvent);ResetEvent(markerArrived);ResetEvent(releaseMarker);
    const auto before=messages.load();SetLastError(987);startHook();check(GetLastError()==987,"start preserves incoming LastError");
    afterOriginalTailForOwnedFixture=delayedMarker;
    DWORD id{};worker=CreateThread(nullptr,0,[](void* target)->DWORD{
        SetLastError(1357);workerRaw=reinterpret_cast<std::uintptr_t(*)()>(target)();workerError=GetLastError();return 0;
    },reinterpret_cast<void*>(base+0x648FC0),0,&id);
    check(worker && id!=GetCurrentThreadId(),"separate physical UI worker");
    check(waitHook(finishEvent,INFINITE,FALSE)==WAIT_OBJECT_0,"actual existing successful wait forwarded");
    check(WaitForSingleObject(markerArrived,5000)==WAIT_OBJECT_0,"native tail signalled before delayed component marker");
    check(WaitForSingleObject(worker,0)==WAIT_TIMEOUT,"worker NOT joined before Main late");
    auto state=phase.drain().state();check(state.pending==1 && state.nativeBodies==(forwardingAfterFault?1u:0u) && !state.mainActive,"pending marker retains exact native-body admission");
    check(incomingTailError==1357,"native tail sees incoming worker LastError");check(messages==before+(forwardingAfterFault?1:0),"native UI body follows inactive-fault forwarding or healthy relocation");
    try{
        lateHook(reinterpret_cast<void*>(0x9ABC));check(GetLastError()==4321,"late preserves counter LastError");
        check(messages==before+(gate==0?1:0),"validated Main body runs despite pending suppressed tail");
        if(forwardingAfterFault)check(relocated==0,"drain-only fault forwards worker body instead of deferring then discarding it");
        state=phase.drain().state();check(state.pending==1 && !state.mainActive,"Main body ends while delayed marker still pending");
    }catch(...){const auto error=GetLastError();finishWorker();afterOriginalTailForOwnedFixture=nullptr;SetLastError(error);throw;}
    finishWorker();afterOriginalTailForOwnedFixture=nullptr;
}
void reset(){phase.~RelocatedBlock();new(&phase) RelocatedBlock();tailTokens={};normalFrame=false;relocated=0;normal=0;skipped=0;refused=0;outside=0;}
}
int main(int argc,char** argv){
    void* owned{};
    try{
        logFile=CreateFileA(argc==2?argv[1]:"native-tail-owned.log",GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        check(logFile!=INVALID_HANDLE_VALUE,"owned log opened");
        auto& disabledRuntime=InventoryRuntime::resident();
        check(!inventoryPrototypeRequested && !disabledRuntime.requested(),"actual wrapper/default inventory opt-in is off");
        check(disabledRuntime.beforeMessages({},phase.drain()) && disabledRuntime.afterMessages(),"default-off bypasses native UI with no bound image/menu");
        check(!disabledRuntime.clearCount() && !disabledRuntime.openCount() && !disabledRuntime.failed(),"default-off performs no owned flag mutation/admission");
        owned=VirtualAlloc(nullptr,contract::imageSize,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE);check(owned!=nullptr,"owned executable allocation");base=reinterpret_cast<std::uintptr_t>(owned);
        for(const auto& r:contract::ranges)write(base+r.rva,r.bytes.data(),r.bytes.size());
        write(base+0xC7D260,tail_contract::signal.data(),tail_contract::signal.size());
        put(base+0x157F108,reinterpret_cast<std::uintptr_t>(&WaitForSingleObjectEx));put(base+0x157F0F8,reinterpret_cast<std::uintptr_t>(&SetEvent));
        constexpr std::array<std::uint8_t,4> counter{0xFF,0x41,0x78,0xC3};write(base+0xC3EAE0,counter.data(),counter.size());
        check(contracts(),"actual runtime guard accepts copied complete job/signal contracts");
        put(base+0xC7D260,std::uint8_t{0x90});check(!contracts(),"changed native signal body refuses before publication");put(base+0xC7D260,tail_contract::signal[0]);
        put(base+0x157F0F8,std::uintptr_t{});check(!contracts(),"missing native SetEvent IAT refuses");put(base+0x157F0F8,reinterpret_cast<std::uintptr_t>(&SetEvent));
        check(contracts(),"signal and IAT contract restored");check(!earlyRoute(),"authored process cannot claim native loader route");
        SKSE::GetTrampoline().create(128,reinterpret_cast<void*>(base+contract::imageSize));check(prepare(),"actual five-relay preparation");
        for(std::size_t i=0;i<sites.size();++i){
            check(read<std::uint8_t>(base+sites[i])==std::array<std::uint8_t,5>{0xE8,0x80,0xFF,0xE8,0xE9}[i],"preparation leaves native sites intact");
            const auto displacement=read<std::int32_t>(reinterpret_cast<std::uintptr_t>(patches[i].data()+1));check(base+sites[i]+5+displacement==relays[i],"actual rel32 relay targets");
        }
        check(publish(),"actual five-site publication");
        for(std::size_t i=0;i<sites.size();++i)check(equal(base+sites[i],patches[i].data(),lengths[i]),"exact published bytes");
        check(patches[4][0]==0xE9,"local completion seam remains JMP not CALL");
        check(read<std::uint8_t>(base+0x648FCB)==0x75 && read<std::uint8_t>(base+0x648FCC)==0x25,"native conditional branch preserved");
        check(equal(base+0x648FCD,contract::uiJob.data()+13,0x2E),"native four-call body and stack restoration preserved");
        jump(base+0xF1A770,reinterpret_cast<std::uintptr_t>(&messageActor));jump(base+0xF1B430,reinterpret_cast<std::uintptr_t>(&movieActor));
        jump(base+0x90E100,reinterpret_cast<std::uintptr_t>(&getterActor));jump(base+0x90E1F0,reinterpret_cast<std::uintptr_t>(&consoleActor));jump(base+0xC7D260,reinterpret_cast<std::uintptr_t>(&tailActor));
        check(FlushInstructionCache(GetCurrentProcess(),owned,contract::imageSize)!=FALSE,"owned job cache flushed");
        finishEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);markerArrived=CreateEventW(nullptr,TRUE,FALSE,nullptr);releaseMarker=CreateEventW(nullptr,TRUE,FALSE,nullptr);check(finishEvent && markerArrived && releaseMarker,"real owned events");
        servingAddress=base+0x1000;put(base+0x2FEB130,servingAddress);put(servingAddress+0x68,reinterpret_cast<std::uintptr_t>(finishEvent));put(base+0x1F83200,std::uintptr_t{0x1234});
        originalStart=startActor;originalCounter=counterActor;reset();
        cycle(0);cycle(1);cycle(255);
        check(normal==1 && skipped==2 && refused==0 && phase.healthy(),"phase and physical completion independently healthy");
        check(messages==1 && movies==1 && getters==1 && consoles==1 && tails==3,"one Main four-call block and all native tails");
        check(phase.drain().state().issued==3,"one scalar token issued at each physical gate");
        // Outside epoch must not dereference the deliberately invalid Serving.
        put(base+0x2FEB130,std::uintptr_t{1});put(base+0x1F83242,std::uint8_t{1});nativeRaw=0x1234567800000000ull;SetLastError(1357);
        const auto raw=reinterpret_cast<std::uintptr_t(*)()>(base+0x648FC0)();check(raw==nativeRaw && GetLastError()==2468 && incomingTailError==1357,"opaque zero-low-word return and both LastErrors survive actual job");
        check(!phase.drain().state().pending && phase.drain().state().issued==4,"outside-normal physical gate also exactly bound");
        requireMainBody=false;put(base+0x1F83242,std::uint8_t{0});const auto beforeNative=messages.load();
        reinterpret_cast<std::uintptr_t(*)()>(base+0x648FC0)();
        check(messages==beforeNative+1 && !phase.drain().state().nativeBodies && phase.healthy(),"inactive outside gate0 retains original native four-call body and completes tail");
        requireMainBody=true;
        put(base+0x2FEB130,servingAddress);throwMessage=true;bool threw{};
        try{cycle(0);}catch(const std::runtime_error& e){threw=std::strcmp(e.what(),"authored callback exception")==0;}
        check(threw && GetLastError()==6789,"callback exception forwarded with original LastError");
        check(!phase.drain().state().mainActive && !normalFrame && !phase.healthy(),"exception clears actual Main guard/frame and latches fault");
        reset();claimAndFault=true;cycle(0);
        check(phase.drain().state().forceSuppression && !phase.healthy(),"authored owner retains forced suppression after Main fault");
        put(base+0x2FEB130,std::uintptr_t{1});put(base+0x1F83242,std::uint8_t{0});const auto before=messages.load();
        reinterpret_cast<std::uintptr_t(*)()>(base+0x648FC0)();
        check(messages==before && !phase.drain().state().pending,"outside refused phase cannot release owned/faulted UI body; native tail still completes");
        check(phase.drain().confirmSafe(authoredOwner,SafeMenuState::pausedOffStack,0,GetCurrentThreadId()),"authored scalar safe witness only, no engine menu constructed");
        check(!phase.drain().state().forceSuppression,"suppression releases only after scalar owner/tails/Main cleared");
        reset();const auto beforeTail=tails.load();SetLastError(1357);const auto unsupported=tailHook(2);
        check(tails==beforeTail+1 && unsupported==nativeRaw && GetLastError()==2468,"unsupported tail route still forwards original once/raw/LE");
        check(!phase.drain().state().healthy && phase.drain().state().untracked,"unsupported provenance does not fabricate completion");
        // A drain-only route fault must gate the NEXT normal ticket too. There
        // is no owner/Main suppression here: keep the original worker body.
        put(base+0x2FEB130,servingAddress);requireMainBody=false;cycle(0,true);requireMainBody=true;
        check(!phase.drain().state().mainActive && !phase.drain().state().forceSuppression,"inactive drain fault does not invent owned suppression");
        // Existing partial-publication refusal behavior remains resident.
        for(const auto& r:contract::ranges)write(base+r.rva,r.bytes.data(),r.bytes.size());
        check(VirtualFree(reinterpret_cast<void*>((base+0x57CBC9)&~std::uintptr_t{0xFFF}),4096,MEM_DECOMMIT)!=FALSE,"owned refusal wait page");
        check(!publish(),"partial five-site publication refuses");check(equal(base+sites[0],patches[0].data(),lengths[0]),"first relay retained");
        check(equal(base+sites[1],patches[1].data(),lengths[1]),"second published gate retained before wait-site refusal");
        check(equal(base+0x648FFB,contract::uiJob.data()+0x3B,5),"later tail untouched after preceding publication failure");
        log("test-final");CloseHandle(logFile);logFile=INVALID_HANDLE_VALUE;
        for(auto event:{finishEvent,markerArrived,releaseMarker})CloseHandle(event);finishEvent=markerArrived=releaseMarker=nullptr;
        VirtualFree(owned,0,MEM_RELEASE);owned=nullptr;
        std::printf("{\"passed\":true,\"checks\":%u,\"actual_job_bytes\":64,\"delayed_marker_before_main\":true,\"native_qualified\":false,\"game_launched\":false}\n",checks.load());return 0;
    }catch(const std::exception& error){
        std::fprintf(stderr,"FAILED: %s\n",error.what());if(releaseMarker)SetEvent(releaseMarker);if(worker){WaitForSingleObject(worker,6000);CloseHandle(worker);}if(logFile!=INVALID_HANDLE_VALUE)CloseHandle(logFile);
        for(auto event:{finishEvent,markerArrived,releaseMarker})if(event)CloseHandle(event);if(owned)VirtualFree(owned,0,MEM_RELEASE);return 1;
    }
}
