"""Regenerate src/engine_contract.hpp from an unpacked Skyrim VR 1.4.15 executable.

The header records the stock engine bytes the plugin verifies before it patches anything, so a
different or already-patched executable is refused at runtime instead of corrupted. Pass an
executable with the Steam DRM layer removed (SHA-256 below).

  python tools/gen_engine_contract.py <SkyrimVR.exe unpacked> > src/engine_contract.hpp
"""
import hashlib
import sys

import pefile

TARGETS = {
    "selector": (0x1743F90, 0x8FD790),
    "inventory": (0x1738890, 0x8BA6B0),
    "magic": (0x173AE20, 0x8C8AF0),
    "favorites": (0x1734F50, 0x8A3A80),
    "container": (0x1730F38, 0x8879C0),
    "barter": (0x172EBF0, 0x87C000),
    "gift": (0x17354F0, 0x8A5EE0),
    "book": (0x172F8A0, 0x8819C0),
    "lockpicking": (0x1739F70, 0x8C3E10),
    "training": (0x17437C8, 0x8FB660),
    "journal": (0x174E278, 0x92D350),
}
# Native constructors initialize these flag words before the Show dispatcher.
CONSTRUCTOR_FLAGS = {
    "book": (0x881699, 0x1389),
    "lockpicking": (0x8C3A16, 0x181),
    "training": (0x8FB376, 0x409),
    "journal": (0x92D23B, 0x40F2B),
}
TRACE_SLOTS = {
    "bookAdvance": (0x172F8A0, 5, 0x8823C0, 0x48),
    "journalCanProcess": (0x174E2D8, 1, 0x92E2F0, 24),
    "journalProcessButton": (0x174E2D8, 8, 0x92E670, 24),
    "lockpickingThumbstick": (0x1739FD0, 6, 0x8C4270, 0xAA),
    "jumpThumbstick": (0x16F2408, 4, 0x7310B0, 0x148),
    "sneakThumbstick": (0x16F2448, 4, 0x731AB0, 0x137),
}
MENU_TRACE_RANGES = {
    "bookTraceRanges": [(0x881A25, 30), (0x57C9B0, 31)],
    "lockpickingTraceRanges": [(0x8C3ED8, 0x62)],
    # Layout proof for the values in readLockMechanics. Sample the native
    # stores themselves and the limit calculation, independent of audio/UI
    # calls later in the cylinder routine.
    "lockMechanicsRanges": [(0x8C5FF0, 0x81), (0x8C6A2C, 0x46), (0x8C60D1, 8),
                            (0x8C6340, 6), (0x8C6E2A, 7), (0x8C6E8D, 7)],
    "lockCylinderProvenance": [(0x8C69F0, 0x137)],
    "tradeStateRanges": [(0x8A14D7, 0x17), (0x8A1814, 0x3F), (0x8A1BC0, 0x13E)],
    # Dialogue-driven placement request, flag consumer, transform writer, and IsMenuOpen.
    "followerPanelPlacementRanges": [(0x6ABA62, 0x93), (0x6B5450, 0x29),
                                     (0x6B534B, 0x83), (0xF1A3B0, 0xC1)],
    "tradeRenderingRanges": [(0xF1C1E0, 0xEE), (0x8A2C68, 9)],
    # Dialogue refresh saves its menu pointer at [rbp+0x70], clears input
    # suppression and then repopulates and shows the pending topic list.
    "tradeRefreshRanges": [(0x8A2100, 0x40), (0x8A28D5, 0x52)],
    "lockDeferredRanges": [(0x8C4C29, 0x2D)],
    "journalTabRanges": [(0x8D56A3, 13), (0x92E301, 18), (0x92EBEE, 0x8B),
                         # Physical tab mapping, key factory, and the stock
                         # Journal type-6 route to GFxMovieView::HandleEvent.
                         (0xF375B0, 0x6F), (0x92D381, 0x29), (0xF2A3F0, 0x3E), (0xF37730, 0xA)],
    "lockFrameRanges": [(0x14339A, 0x94), (0xF1B6FF, 0x28), (0x8C3F3A, 0x1DC)],
    "lockRotationRanges": [(0xD06F10, 0x94), (0xD0DEB0, 0x354), (0x8C6D60, 0x64)],
    # Keep this separate to verify SKSEVR's exact four-byte operand change at
    # the final UI command callback while requiring the queue and reset context.
    "journalDrainRanges": [(0xF1B20B, 0x56)],
    "lockCounterRanges": [(0xC3EAE0, 4)],
    "traceDispatchRanges": [(0xF1AA12, 25), (0xF1AC52, 0xAE), (0xF1B1DA, 43), (0xF1CB10, 0xC3)],
    # Book Update initializes missing textures and completes page setup before
    # its normal update. Check the jobs predicate used by the retry and by Update.
    # The pause setter takes UI, an interned name, and pause.
    "bookDeferredRanges": [(0x881612, 0x2f), (0x881A2E, 0x3E), (0x883660, 0x399), (0xF1BF80, 0x14C)],
    "bookPresentationRanges": [(0x8819C0, 0x9F4), (0x882F80, 0x6D4)],
    # The listener call and queue reset bound the lifetime of pooled input.
    "controllerFocusRanges": [(0xC52BC0, 0x298), (0xC51A66, 0xC), (0xC5AF00, 0x24),
                              (0x72BD70, 0x131), (0x72DB00, 0x165), (0x72DC70, 0x1AC),
                              (0x72C7B0, 0x7B), (0x72C840, 0xF2), (0x72BFE0, 0x25)],
    "followerContextRanges": [(0xF1B048, 12), (0xC4E480, 0x63), (0x8D3BF0, 0x50)],
    "stickOwnershipRanges": [(0xF1AF3A, 80), (0xF1B06F, 29), (0xF1D000, 40)],
}
STOCK_ENGINE = '28fbe6abe4c221c6c9131737fbe8b86ea81638e69f62d9fdb9cbaa653186a0ab'


def contract(engine):
    with open(engine, 'rb') as stream:
        if hashlib.sha256(stream.read()).hexdigest() != STOCK_ENGINE:
            raise SystemExit("Unrecognized engine: expected the unpacked Skyrim VR 1.4.15 executable")
    pe = pefile.PE(engine, fast_load=True)
    suspend_at, player_at, clear_input = 0x72BDB8, 0x72BDD0, 0xC5AF00
    suspend_word, player_word = (pe.get_data(at, 8) for at in (suspend_at, player_at))
    clear_prefix = pe.get_data(clear_input, 10)
    if (suspend_word.hex(), player_word.hex(), clear_prefix.hex()) != (
            "e8431d000084c00f", "488bd3488bcfe895", "33c0488941144889410c"):
        raise SystemExit("Unexpected native input dispatch or queue reset")
    if pe.get_data(0xC52D32, 3) != b"\xff\x50\x08" or pe.get_data(0xC51A6D, 5) != b"\xe8\x8e\x94\x00\x00":
        raise SystemExit("Unexpected native input listener or queue-reset caller")
    if pe.get_qword_at_rva(0x173C550) != pe.OPTIONAL_HEADER.ImageBase + 0x8D3BF0:
        raise SystemExit("Unexpected MenuControls listener")
    dialogue_branch = 0x8A1BE0
    if (dialogue_branch % 8 or pe.get_data(dialogue_branch, 10).hex() != "00766b488b1d16356e01"
            or pe.get_qword_at_rva(0x1734538) != pe.OPTIONAL_HEADER.ImageBase + 0x8A1BC0
            or pe.get_data(0x8A2C68, 4).hex() != "4883e958"):
        raise SystemExit("Unexpected VR Dialogue menu event sink or pause branch")
    refresh_word = 0x8A28F0
    if refresh_word % 8 or pe.get_data(refresh_word, 9).hex() != "6700c60555f1760200":
        raise SystemExit("Unexpected VR Dialogue topic refresh input reset")
    for table, handler in TARGETS.values():
        if pe.get_qword_at_rva(table + 32) != pe.OPTIONAL_HEADER.ImageBase + handler:
            raise SystemExit("Unexpected stock ProcessMessage slot")
    close_at, close_dispatch = 0xF1ABA8, 0xF1EF70
    close_bytes = pe.get_data(close_at, 8)
    if close_at % 8 or close_bytes[:1] != b'\xe8' or close_at + 5 + int.from_bytes(close_bytes[1:5], 'little', signed=True) != close_dispatch:
        raise SystemExit("Unexpected native close notification call")
    rotation_word, rotation_evaluator = 0xD06F60, 0xD0DEB0
    rotation_bytes = pe.get_data(rotation_word, 8)
    if (rotation_word % 8 or rotation_bytes[:4] != b'\x48\x8b\xcb\xe8' or
            rotation_word + 8 + int.from_bytes(rotation_bytes[4:], 'little', signed=True) != rotation_evaluator):
        raise SystemExit("Unexpected NiControllerManager sequence evaluation call")
    ranges = [(0xF1AEAE, 18), (0xF1AF87, 18), (0xF1AAA3, 13),
              (0xF1A7D3, 9), (0xF1A7E9, 21), (0xF1AB30, 7), (0xF1AB5F, 41), (0xF1AB9C, 20), (close_dispatch, 32)]
    # ContainerMenu compares the native mode word to kPickpocket at this RVA.
    mode_check, mode_rva = 0x887CE4, 0x3011720
    mode_bytes = pe.get_data(mode_check, 7)
    if (mode_bytes[:2] != b'\x83\x3d' or mode_bytes[-1:] != b'\x02' or
            mode_check + 7 + int.from_bytes(mode_bytes[2:6], 'little', signed=True) != mode_rva):
        raise SystemExit("Unexpected native ContainerMenu mode comparison")
    text = ["#pragma once", "#include <cstdint>", "#include <span>", "#include <array>", "namespace controllerMenus {",
            "constexpr std::uintptr_t stockShowReturn=0xf1aeb7, stackedUpdateReturn=0xf1acbd, cachedUpdateReturn=0xf1acfb;",
            "constexpr std::uintptr_t nativePauseSetter=0xf1bf80, nativeQueueAdd=0x175a10;",
            f"constexpr std::uintptr_t lockRotationWord=0x{rotation_word:x}, lockRotationEvaluator=0x{rotation_evaluator:x};",
            "constexpr std::uintptr_t lockRotationSequenceVtable=0x17fa688;",
            f"constexpr std::uintptr_t stockCloseCall={close_at}, stockCloseDispatch={close_dispatch};",
            "constexpr std::array<unsigned char,8> stockCloseWord{" + ",".join(map(str, close_bytes)) + "};",
            f"constexpr std::uintptr_t inputQueueClear=0x{clear_input:x}, playerAdmissionWord=0x{suspend_at:x}, playerInputWord=0x{player_at:x};",
            "constexpr std::uintptr_t inputQueueClearReturn=0xc51a72, inputListenerReturn=0xc52d35;",
            "constexpr std::array<unsigned char,10> stockInputQueuePrefix{" + ",".join(map(str, clear_prefix)) + "};",
            "constexpr std::array<unsigned char,8> stockPlayerAdmissionWord{" + ",".join(map(str, suspend_word)) + "};",
            "constexpr std::array<unsigned char,8> stockPlayerInputWord{" + ",".join(map(str, player_word)) + "};",
            "constexpr std::uintptr_t playerInputAdmission=0x72db00, playerInputDispatch=0x72dc70;",
            "constexpr std::uintptr_t markHeldControls=0x72c7b0, releaseHeldControls=0x72c840;",
            "struct Range { std::uintptr_t rva; std::span<const unsigned char> bytes; };"]
    text.append(f"constexpr std::uintptr_t containerMode=0x{mode_rva:x}, containerModeCheck=0x{mode_check:x};")
    text.append("constexpr unsigned char containerModeEntry[]={" + ",".join(map(str, mode_bytes)) + "};")
    # OpenInventory checks the Actor form type and teammate bit before calling the
    # native ContainerMenu opener with mode 3. The opener stores handle and mode.
    follower_ranges = (
        ('followerActor', 0x317D5B, 0x2E),
        ('followerTarget', 0x889ABC, 0x16),
        ('followerDisplay', 0x887ABA, 7),
    )
    for name, rva, size in follower_ranges:
        raw = pe.get_data(rva, size)
        if len(raw) != size:
            raise SystemExit(f"Short {name} range")
        text.append(f"constexpr unsigned char {name}Entry[]={{" + ",".join(map(str, raw)) + "};")
    text.append("constexpr Range followerRanges[]={" +
                ",".join(f"{{0x{rva:x},{name}Entry}}" for name, rva, _ in follower_ranges) + "};")
    # The aligned Hide word surrounds mov rcx,rdi; call [rax+20]. The replacement
    # keeps the last byte of the previous mov and first byte of the following cmp.
    hide_word = 0xF1AA50
    if pe.get_data(hide_word, 8).hex() != "d5488bcfff502083":
        raise SystemExit("Unexpected native Hide dispatch")
    for name in ("container", "barter", "gift"):
        table, _ = TARGETS[name]
        if pe.get_qword_at_rva(table + 0x28) != pe.OPTIONAL_HEADER.ImageBase + 0xF2A440:
            raise SystemExit(f"Unexpected {name} AdvanceMovie slot")
    text.extend([
        "constexpr std::uintptr_t hideWord=0xf1aa50, hideCall=0xf1aa52;",
        "constexpr std::uintptr_t movieAdvance=0xf2a440, movieAdvanceReturn=0xf1b6a7;",
        "constexpr std::uintptr_t messageQueueTable=0x1865790;",
        "constexpr std::uintptr_t containerHandle=0x30117e8, barterHandle=0x3011184;",
        "constexpr std::uintptr_t giftGifter=0x3011ce8, giftReceiver=0x3011cec;",
        "constexpr float unitsPerMeter=69.991249f;",
    ])
    close_ranges = [(0xF1AA12, 0x4e), (0xF1A8A6, 27), (0xF1B20B, 36),
                    (0xF1B45C, 21), (0xF1B68E, 25), (0xF2A440, 32),
                    (0x175A10, 0x147), (0xF1F210, 65), (0xF1F260, 65), (0xF1E640, 80), (0xF1E6B0, 96),
                    (0x887D28, 6), (0x87C192, 6), (0x8A6072, 6)]
    for rva, size in close_ranges:
        data = pe.get_data(rva, size)
        if len(data) != size:
            raise SystemExit(f"Short auto-close range {rva:x}")
        text.append(f"constexpr unsigned char closeCode{rva:x}[]={{" + ",".join(map(str, data)) + "};")
    text.append("constexpr Range autoCloseRanges[]={" +
                ",".join(f"{{0x{rva:x},closeCode{rva:x}}}" for rva, _ in close_ranges) + "};")
    for name, (rva, flags) in CONSTRUCTOR_FLAGS.items():
        data = pe.get_data(rva, 7)
        if data[0] != 0xC7 or data[2] != 0x1C or int.from_bytes(data[3:], 'little') != flags:
            raise SystemExit(f"Unexpected {name} constructor flags")
        text.append(f"constexpr unsigned char {name}FlagsEntry[]={{" + ",".join(map(str, data)) + "};")
        text.append(f"constexpr Range {name}Flags{{0x{rva:x},{name}FlagsEntry}};")
    for name, (table, handler) in TARGETS.items():
        entry = pe.get_data(handler, 24)
        if len(entry) != 24:
            raise SystemExit(f"Short {name} handler range")
        text.append(f"constexpr std::uintptr_t {name}Vtable=0x{table:x}, {name}Process=0x{handler:x};")
        text.append(f"constexpr unsigned char {name}Entry[]={{" + ",".join(map(str, entry)) + "};")
    for name, (table, index, rva, length) in TRACE_SLOTS.items():
        slot = table + 8 * index
        if pe.get_qword_at_rva(slot) != pe.OPTIONAL_HEADER.ImageBase + rva:
            raise SystemExit(f"Unexpected {name} slot")
        entry = pe.get_data(rva, length)
        if len(entry) != length:
            raise SystemExit(f"Short {name} handler range")
        text.append(f"constexpr std::uintptr_t {name}Slot=0x{slot:x};")
        text.append(f"constexpr unsigned char {name}Entry[]={{" + ",".join(map(str, entry)) + "};")
        text.append(f"constexpr Range {name}Code{{0x{rva:x},{name}Entry}};")
    for name, trace_ranges in MENU_TRACE_RANGES.items():
        for rva, length in trace_ranges:
            data = pe.get_data(rva, length)
            if len(data) != length:
                raise SystemExit(f"Short diagnostic range {rva:x}")
            text.append(f"constexpr unsigned char traceCode{rva:x}[]={{" + ",".join(map(str, data)) + "};")
        text.append(f"constexpr Range {name}[]={{" +
                    ",".join(f"{{0x{rva:x},traceCode{rva:x}}}" for rva, _ in trace_ranges) + "};")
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
