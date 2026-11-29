#pragma once
#include <cstdint>
#include <span>
#include <array>
namespace controllerMenus {
constexpr std::uintptr_t stockShowReturn=0xf1aeb7;
constexpr std::uintptr_t stockCloseCall=15838120, stockCloseDispatch=15855472;
constexpr std::array<unsigned char,8> stockCloseWord{232,195,67,0,0,133,219,117};
struct Range { std::uintptr_t rva; std::span<const unsigned char> bytes; };
constexpr std::uintptr_t containerMode=0x3011720, containerModeCheck=0x887ce4;
constexpr unsigned char containerModeEntry[]={131,61,53,154,120,2,2};
constexpr unsigned char followerActorEntry[]={128,123,26,62,72,15,68,251,72,133,255,116,33,139,131,224,0,0,0,193,232,26,168,1,117,7,131,124,36,96,0,116,13,186,3,0,0,0,72,139,203,232,167,28,87,0};
constexpr unsigned char followerTargetEntry[]={72,139,207,232,204,53,162,255,139,8,137,13,28,125,120,2,137,45,78,124,120,2};
constexpr unsigned char followerDisplayEntry[]={131,61,95,156,120,2,3};
constexpr Range followerRanges[]={{0x317d5b,followerActorEntry},{0x889abc,followerTargetEntry},{0x887aba,followerDisplayEntry}};
constexpr std::uintptr_t hideWord=0xf1aa50, hideCall=0xf1aa52;
constexpr std::uintptr_t movieAdvance=0xf2a440, movieAdvanceReturn=0xf1b6a7;
constexpr std::uintptr_t messageQueueTable=0x1865790;
constexpr std::uintptr_t containerHandle=0x30117e8, barterHandle=0x3011184;
constexpr std::uintptr_t giftGifter=0x3011ce8, giftReceiver=0x3011cec;
constexpr float unitsPerMeter=69.991249f;
constexpr unsigned char closeCodef1aa12[]={65,139,69,8,131,248,1,15,132,225,2,0,0,131,192,253,131,248,1,15,135,39,2,0,0,247,71,28,0,0,4,0,118,23,76,141,69,72,72,139,215,73,139,206,232,205,32,0,0,132,192,15,132,143,7,0,0,72,139,7,73,139,213,72,139,207,255,80,32,131,248,1,15,132,122,7,0,0};
constexpr unsigned char closeCodef1a8a6[]={72,139,13,75,168,6,1,72,131,193,8,72,139,1,72,141,84,36,104,255,80,24,76,139,108,36,104};
constexpr unsigned char closeCodef1b20b[]={72,139,13,230,158,6,1,72,131,193,8,72,139,1,72,141,85,128,255,80,24,76,139,109,128,76,137,108,36,80,77,133,237,15,133,174};
constexpr unsigned char closeCodef1b45c[]={72,141,185,88,1,0,0,72,137,125,255,51,210,72,139,207,232,15,127,34,255};
constexpr unsigned char closeCodef1b68e[]={72,139,11,72,139,1,69,139,133,168,1,0,0,243,65,15,16,141,164,1,0,0,255,80,40};
constexpr unsigned char closeCodef2a440[]={64,83,72,131,236,80,72,199,68,36,32,254,255,255,255,15,41,116,36,64,15,40,241,72,139,217,72,139,73,16,72,133};
constexpr unsigned char closeCode175a10[]={64,86,87,65,86,72,131,236,48,72,199,68,36,32,254,255,255,255,72,137,92,36,88,72,137,108,36,96,73,139,241,65,139,232,76,139,242,72,139,249,139,129,120,3,0,0,131,248,64,115,78,72,141,88,28,72,193,227,5,72,3,217,72,139,203,232,250,130,175,0,137,107,8,72,137,115,16,198,67,24,1,139,135,120,3,0,0,72,131,192,28,72,193,224,5,72,3,199,72,137,68,36,80,72,141,79,8,72,139,1,72,141,84,36,80,255,80,8,255,135,120,3,0,0,233,179,0,0,0,131,61,240,194,224,1,2,116,19,72,141,21,231,194,224,1,72,141,13,88,190,224,1,232,163,122,172,0,69,51,201,69,51,192,65,141,81,32,72,141,13,66,190,224,1,232,29,118,172,0,72,139,216,72,137,68,36,40,72,133,192,116,37,232,59,218,252,255,72,139,208,72,139,203,232,208,128,175,0,199,67,8,13,0,0,0,72,199,67,16,0,0,0,0,198,67,24,1,235,2,51,219,72,137,92,36,80,73,139,214,72,139,203,232,73,130,175,0,137,107,8,72,137,115,16,198,67,24,0,72,141,79,8,72,139,1,72,141,84,36,80,255,80,8,132,192,117,31,72,139,92,36,80,72,133,219,116,21,72,139,203,232,57,129,175,0,186,32,0,0,0,72,139,203,232,104,70,33,1,72,139,92,36,88,72,139,108,36,96,72,131,196,48,65,94,95,94,195};
constexpr unsigned char closeCodef1f210[]={72,137,92,36,8,87,72,131,236,32,72,139,217,191,1,0,0,0,51,192,240,15,177,123,8,15,148,193,132,201,116,242,15,174,240,76,139,3,72,139,203,65,255,80,48,15,182,200,15,174,240,51,210,139,199,240,15,177,83,8,15,182,193,72,139};
constexpr unsigned char closeCodef1f260[]={72,137,92,36,8,87,72,131,236,32,72,139,217,191,1,0,0,0,51,192,240,15,177,123,8,15,148,193,132,201,116,242,15,174,240,76,139,3,72,139,203,65,255,80,40,15,182,200,15,174,240,51,210,139,199,240,15,177,83,8,15,182,193,72,139};
constexpr unsigned char closeCodef1e640[]={131,185,48,3,0,0,0,76,139,209,65,15,151,195,65,128,251,1,117,61,68,139,129,56,3,0,0,184,31,133,235,81,78,139,76,193,16,76,137,10,68,139,129,56,3,0,0,65,255,192,65,247,224,65,15,182,195,193,234,5,107,202,100,68,43,193,65,255,138,48,3,0,0,69,137,130,56,3,0,0};
constexpr unsigned char closeCodef1e6b0[]={131,185,48,3,0,0,100,76,139,201,65,15,146,194,65,128,250,1,117,71,139,137,52,3,0,0,72,131,193,2,73,141,12,201,72,133,201,116,6,72,139,2,72,137,1,69,139,129,52,3,0,0,184,31,133,235,81,65,255,192,65,247,224,65,15,182,194,193,234,5,107,202,100,68,43,193,65,255,129,48,3,0,0,69,137,129,52,3,0,0,195,50,192,195,204,204};
constexpr unsigned char closeCode887d28[]={59,5,186,154,120,2};
constexpr unsigned char closeCode87c192[]={59,5,236,79,121,2};
constexpr unsigned char closeCode8a6072[]={59,5,112,188,118,2};
constexpr Range autoCloseRanges[]={{0xf1aa12,closeCodef1aa12},{0xf1a8a6,closeCodef1a8a6},{0xf1b20b,closeCodef1b20b},{0xf1b45c,closeCodef1b45c},{0xf1b68e,closeCodef1b68e},{0xf2a440,closeCodef2a440},{0x175a10,closeCode175a10},{0xf1f210,closeCodef1f210},{0xf1f260,closeCodef1f260},{0xf1e640,closeCodef1e640},{0xf1e6b0,closeCodef1e6b0},{0x887d28,closeCode887d28},{0x87c192,closeCode87c192},{0x8a6072,closeCode8a6072}};
constexpr unsigned char bookFlagsEntry[]={199,71,28,137,19,0,0};
constexpr Range bookFlags{0x881699,bookFlagsEntry};
constexpr unsigned char lockpickingFlagsEntry[]={199,70,28,129,1,0,0};
constexpr Range lockpickingFlags{0x8c3a16,lockpickingFlagsEntry};
constexpr unsigned char trainingFlagsEntry[]={199,71,28,9,4,0,0};
constexpr Range trainingFlags{0x8fb376,trainingFlagsEntry};
#ifdef SOULS_JOURNAL_PROBE
constexpr unsigned char journalFlagsEntry[]={199,67,28,43,15,4,0};
constexpr Range journalFlags{0x92d23b,journalFlagsEntry};
#endif
constexpr std::uintptr_t selectorVtable=0x1743f90, selectorProcess=0x8fd790;
constexpr unsigned char selectorEntry[]={72,139,196,85,65,86,65,87,72,141,104,161,72,129,236,144,0,0,0,72,199,69,247,254};
constexpr std::uintptr_t inventoryVtable=0x1738890, inventoryProcess=0x8ba6b0;
constexpr unsigned char inventoryEntry[]={64,85,86,87,65,84,65,85,65,86,65,87,72,141,108,36,217,72,129,236,160,0,0,0};
constexpr std::uintptr_t magicVtable=0x173ae20, magicProcess=0x8c8af0;
constexpr unsigned char magicEntry[]={64,85,86,87,65,84,65,85,65,86,65,87,72,141,108,36,217,72,129,236,208,0,0,0};
constexpr std::uintptr_t favoritesVtable=0x1734f50, favoritesProcess=0x8a3a80;
constexpr unsigned char favoritesEntry[]={64,87,72,131,236,96,72,199,68,36,48,254,255,255,255,72,137,92,36,112,72,137,116,36};
constexpr std::uintptr_t containerVtable=0x1730f38, containerProcess=0x8879c0;
constexpr unsigned char containerEntry[]={64,85,86,87,65,84,65,85,65,86,65,87,72,141,108,36,217,72,129,236,224,0,0,0};
constexpr std::uintptr_t barterVtable=0x172ebf0, barterProcess=0x87c000;
constexpr unsigned char barterEntry[]={64,85,86,87,65,84,65,85,65,86,65,87,72,141,108,36,224,72,129,236,32,1,0,0};
constexpr std::uintptr_t giftVtable=0x17354f0, giftProcess=0x8a5ee0;
constexpr unsigned char giftEntry[]={64,85,86,87,65,84,65,85,65,86,65,87,72,141,108,36,224,72,129,236,32,1,0,0};
constexpr std::uintptr_t bookVtable=0x172f8a0, bookProcess=0x8819c0;
constexpr unsigned char bookEntry[]={72,139,196,85,86,87,65,84,65,85,65,86,65,87,72,141,168,200,254,255,255,72,129,236};
constexpr std::uintptr_t lockpickingVtable=0x1739f70, lockpickingProcess=0x8c3e10;
constexpr unsigned char lockpickingEntry[]={64,86,87,65,86,72,131,236,64,72,199,68,36,32,254,255,255,255,72,137,92,36,96,72};
constexpr std::uintptr_t trainingVtable=0x17437c8, trainingProcess=0x8fb660;
constexpr unsigned char trainingEntry[]={65,86,72,131,236,48,72,199,68,36,32,254,255,255,255,72,137,92,36,64,72,137,116,36};
#ifdef SOULS_JOURNAL_PROBE
constexpr std::uintptr_t journalVtable=0x174e278, journalProcess=0x92d350;
constexpr unsigned char journalEntry[]={72,139,196,85,87,65,84,65,86,65,87,72,141,104,161,72,129,236,208,0,0,0,72,199};
#endif
constexpr unsigned char codef1aeae[]={72,139,1,73,139,213,255,80,32,131,248,1,15,132,125,2,0,0};
constexpr unsigned char codef1af87[]={72,139,68,36,48,246,64,28,1,118,7,65,255,134,96,1,0,0};
constexpr unsigned char codef1aaa3[]={246,71,28,1,118,7,65,255,142,96,1,0,0};
constexpr unsigned char codef1a7d3[]={72,139,200,255,21,196,74,102,0};
constexpr unsigned char codef1a7e9[]={73,141,182,88,1,0,0,72,137,117,64,51,210,72,139,206,232,130,139,34,255};
constexpr unsigned char codef1ab30[]={131,103,28,191,139,87,32};
constexpr unsigned char codef1ab5f[]={246,71,28,2,118,7,65,131,125,8,4,117,26,73,139,213,73,139,206,232,73,30,0,0,72,139,207,232,113,153,0,0,51,255,72,137,124,36,72,51,210};
constexpr unsigned char codef1ab9c[]={198,69,8,0,73,141,78,8,72,141,85,0,232,195,67,0,0,133,219,117};
constexpr unsigned char codef1ef70[]={64,85,86,87,65,84,65,85,65,86,65,87,72,131,236,96,72,199,68,36,64,254,255,255,255,72,137,156,36,168,0,0};
constexpr Range engineRanges[]={{15838894,codef1aeae},{15839111,codef1af87},{15837859,codef1aaa3},{15837139,codef1a7d3},{15837161,codef1a7e9},{15838000,codef1ab30},{15838047,codef1ab5f},{15838108,codef1ab9c},{15855472,codef1ef70}};
}