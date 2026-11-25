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