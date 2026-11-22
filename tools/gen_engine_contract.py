"""Regenerate src/engine_contract.hpp from an unpacked Skyrim VR 1.4.15 executable.

The header records the stock engine bytes the plugin verifies before it patches anything, so a
different or already-patched executable is refused at runtime instead of corrupted. Pass an
executable with the Steam DRM layer removed (SHA-256 below).

  python tools/gen_engine_contract.py <SkyrimVR.exe unpacked> > src/engine_contract.hpp
"""
import hashlib
import sys

import pefile

TARGETS = {"TweenMenu": (0x1743F90, 0x8FD790), "InventoryMenu": (0x1738890, 0x8BA6B0)}
MAGIC = (0x173AE20, 0x8C8AF0)
STOCK_ENGINE = '28fbe6abe4c221c6c9131737fbe8b86ea81638e69f62d9fdb9cbaa653186a0ab'


def contract(engine):
    with open(engine, 'rb') as stream:
        if hashlib.sha256(stream.read()).hexdigest() != STOCK_ENGINE:
            raise SystemExit("Unrecognized engine: expected the unpacked Skyrim VR 1.4.15 executable")
    pe = pefile.PE(engine, fast_load=True)
    for table, handler in [*TARGETS.values(), MAGIC]:
        if pe.get_qword_at_rva(table + 32) != pe.OPTIONAL_HEADER.ImageBase + handler:
            raise SystemExit("Unexpected stock ProcessMessage slot")
    close_at, close_dispatch = 0xF1ABA8, 0xF1EF70
    close_bytes = pe.get_data(close_at, 8)
    if close_at % 8 or close_bytes[:1] != b'\xe8' or close_at + 5 + int.from_bytes(close_bytes[1:5], 'little', signed=True) != close_dispatch:
        raise SystemExit("Unexpected native close notification call")
    ranges = [(0xF1AEAE, 18), (0xF1AF87, 18), (0xF1AAA3, 13),
              (0xF1A7D3, 9), (0xF1A7E9, 21), (0xF1AB30, 7), (0xF1AB5F, 41), (0xF1AB9C, 20), (close_dispatch, 32),
              *[(handler, 24) for table, handler in TARGETS.values()]]
    text = ["#pragma once", "#include <cstdint>", "#include <span>", "#include <array>", "namespace controllerMenus {",
            "constexpr std::uintptr_t stockShowReturn=0xf1aeb7;",
            f"constexpr std::uintptr_t stockCloseCall={close_at}, stockCloseDispatch={close_dispatch};",
            "constexpr std::array<unsigned char,8> stockCloseWord{" + ",".join(map(str, close_bytes)) + "};",
            f"constexpr std::uintptr_t magicVtable={MAGIC[0]}, magicProcess={MAGIC[1]};",
            "constexpr unsigned char magicEntry[]={" + ",".join(map(str, pe.get_data(MAGIC[1], 24))) + "};",
            "struct Range { std::uintptr_t rva; std::span<const unsigned char> bytes; };"]
    for rva, length in ranges:
        data = pe.get_data(rva, length)
        if len(data) != length:
            raise SystemExit("Short engine range")
        text.append(f"constexpr unsigned char code{rva:x}[]={{" + ",".join(map(str, data)) + "};")
    text.append("constexpr Range engineRanges[]={" + ",".join(f"{{{rva},code{rva:x}}}" for rva, _ in ranges) + "};\n}")
    return "\n".join(text)


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    sys.stdout.write(contract(sys.argv[1]))
