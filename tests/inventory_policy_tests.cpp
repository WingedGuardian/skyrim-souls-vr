#include "inventory_runtime_policy.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>
using namespace soulsInventory::native;
namespace {
unsigned checks{};
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
using Creator=std::uintptr_t(*)();
std::atomic<Creator> saved{};
std::uintptr_t original(){return 0x123456789ABCDEF0ull;}
std::uintptr_t other(){return 0xDEAD;}
std::uintptr_t wrapper(){const auto original=saved.load(std::memory_order_acquire);return original?original():0;}
struct Transaction {
    bool owned{},extra{},cancelled{};
    std::uint32_t flags{0x4A583};
    std::string order;
    int failAt{}; //1 claim;2 arm;3 clear throws after actual change;4 record false;
                 //5 record throws;6 rollback false;7 rollback throws;8 cancel throws.
    PauseClearResult run(bool requested=true,bool eligible=true){
        return attemptInventoryClear(requested,eligible,
            [&]{order+='C';if(failAt==1)return false;owned=true;return true;},
            [&]{order+='A';if(failAt==2)return false;extra=true;return true;},
            [&](bool& changed){order+='B';changed=true;flags&=~1u;if(failAt==3)throw 3;},
            [&]{order+='R';if(failAt==5)throw 5;return !(failAt>=4);},
            [&]{order+='P';if(failAt==7)throw 7;if(failAt==6)return false;flags|=1u;return true;},
            [&]{order+='X';check((flags&1)!=0,"cancel cannot release cleared ownership");if(failAt==8)throw 8;owned=false;cancelled=true;return true;});
    }
};
}
int main(){try{
    Creator slot=original;bool attempted=false;
    check(publishInventoryFactory(false,&original,&wrapper,slot,saved,attempted)==FactoryPublication::off,"off publication");
    check(slot==original && !saved && !attempted,"off performs no factory/saved write");
    slot=other;
    check(publishInventoryFactory(true,&original,&wrapper,slot,saved,attempted)==FactoryPublication::foreign,"foreign factory refused");
    check(slot==other && !saved && !attempted,"foreign never overwritten");
    slot=original;
    check(publishInventoryFactory(true,&original,&wrapper,slot,saved,attempted)==FactoryPublication::installed,"stock conditional publication");
    check(slot==wrapper && attempted && saved==original && slot()==original(),"original saved before wrapper invocation/pointer unchanged");
    check(publishInventoryFactory(true,&original,&wrapper,slot,saved,attempted)==FactoryPublication::refused,"no second publication");
    for(const auto enabled:{false,true}){
        Transaction t;const auto r=t.run(enabled,false);
        check(t.order.empty() && !r.claimed && t.flags==0x4A583,"ineligible/off no claim/native arm/bit mutation");
    }
    Transaction disabled;const auto disabledResult=disabled.run(false,true);
    check(disabled.order.empty() && !disabledResult.claimed && disabled.flags==0x4A583,"requested-off rejects even otherwise eligible clear");
    Transaction good;auto r=good.run();
    check(r.claimed && r.armed && r.changed && r.committed && !r.rolledBack && !r.cancelled,"committed shared production transaction");
    check(good.order=="CABR" && good.owned && good.extra && good.flags==0x4A582,"claim before extra arm/clear/record; only bit1 cleared");
    for(const int failure:{1,2,3,4,5,8}){
        Transaction t;t.failAt=failure;r=t.run();
        check(!r.committed && (t.flags&1)!=0,"failure restores original pause bit before return");
        check((t.flags&~1u)==(0x4A583&~1u),"rollback preserves unrelated flags");
        if(failure==1)check(t.order=="C" && !t.owned && !t.extra,"claim refusal untouched");
        else if(failure==2)check(t.order=="CAX" && r.cancelled && !t.owned && !t.extra,"arm refusal cancels still paused scalar owner");
        else {
            check(t.order.find('P')<t.order.find('X') && r.rolledBack,"rollback precedes cancellation even after caught clear/record exception");
            check(failure==8?r.exception && !r.cancelled && t.owned:r.cancelled && !t.owned,"cancel failure remains owned; success only after paused proof");
            check(t.extra,"rollback staging retains extra ref for later qualified native drain");
        }
    }
    for(const int failure:{6,7}){
        Transaction t;t.failAt=failure;r=t.run();
        check(r.changed && !r.committed && !r.rolledBack && !r.cancelled,"failed/thrown rollback never claims restoration/cancellation");
        check(t.owned && t.extra && !t.cancelled && t.order=="CABRP" && !(t.flags&1),"failed rollback keeps owner/suppression and retained ref; no cancel call");
    }
    check(acknowledgesPausedReopen(true,true,true,true,true,1,true,false),"same-generation closed event + native paused reopen acknowledged");
    check(acknowledgesPausedReopen(true,true,true,true,true,2,false,true),"same-generation Main restoration + native paused reopen acknowledged");
    check(!acknowledgesPausedReopen(true,true,true,true,true,1,false,false),"unknown on-stack pause is not an acknowledged restore");
    check(!acknowledgesPausedReopen(false,true,true,true,true,1,true,true),"foreign retained identity refused");
    check(!acknowledgesPausedReopen(true,false,true,true,true,1,true,true),"foreign map refused");
    check(!acknowledgesPausedReopen(true,true,false,true,true,1,true,true),"flag/stack mismatch refused");
    check(!acknowledgesPausedReopen(true,true,true,false,true,1,true,true),"stack/flag mismatch refused");
    check(!acknowledgesPausedReopen(true,true,true,true,false,1,true,true),"unpaused state not used as paused fallback");
    check(!acknowledgesPausedReopen(true,true,true,true,true,0,true,true),"zero native pause count cannot prove paused insertion");
    check(inventoryCleanupFenceAllowed(true,0,2),"fresh current fence permits otherwise qualified cleanup");
    check(!inventoryCleanupFenceAllowed(false,0,2),"no cleanup without current fence");
    check(!inventoryCleanupFenceAllowed(true,2,2),"later valid zero cannot revive cleanup after sticky native-fence fault");
    check(inventoryCleanupFenceAllowed(true,4,2),"UI-only fault can retain its distinct current native-fence cleanup path");
    unsigned error=123,admissions=0,failures=0;
    auto get=[&]{return error;};auto set=[&](unsigned value){error=value;};
    const auto value=forwardInventoryCreator([&]{check(error==123,"creator incoming error");error=456u;return std::uintptr_t{0x1234567800000000ull};},123u,get,set,
        [&](auto p){check(p==0x1234567800000000ull,"opaque pointer low word zero");++admissions;error=789;},[&]{++failures;});
    check(value==0x1234567800000000ull && error==456 && admissions==1 && !failures,"exact creator result/outgoing error preserved");
    check(forwardInventoryCreator([&]{error=55;return std::uintptr_t{};},0u,get,set,[&](auto){++admissions;},[&]{++failures;})==0 && error==55 && admissions==1,"null creator forwarded; admission skipped");
    const auto caught=forwardInventoryCreator([&]{error=66;return std::uintptr_t{17};},0u,get,set,[&](auto){error=99;throw 1;},[&]{++failures;error=88;});
    check(caught==17 && error==66 && failures==1,"admission failure preserves original pointer/error");
    bool threw=false;
    try{forwardInventoryCreator([&]()->std::uintptr_t{error=77;throw std::runtime_error("original");},0u,get,set,[&](auto){++admissions;},[&]{++failures;});}
    catch(const std::runtime_error& e){threw=std::string(e.what())=="original";}
    check(threw && error==77 && admissions==1 && failures==1,"original exception/error forwarded outside admission catch");
    std::printf("{\"passed\":true,\"checks\":%u,\"engine_objects\":false,\"game_launched\":false}\n",checks);return 0;
}catch(const std::exception& e){std::fprintf(stderr,"FAILED: %s\n",e.what());return 1;}}
