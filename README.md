# Skyrim Souls VR

Skyrim Souls VR is an SKSE plugin for **Skyrim VR 1.4.15**. Version 2.2 gives focused
menus priority over gameplay controller input and adds a switch for unpaused follower
gear exchange. It retains independent pause switches for the item selector (TweenMenu),
Inventory, Magic, Favorites, Containers, Barter, Gift, and Pickpocketing.

Skyrim VR only. The plugin checks the exact engine bytes it changes before it changes them; on any
other executable, or when it cannot qualify a handler, it leaves the affected menus
stock and logs why in `SkyrimSoulsVR-controller-menus.log`.

## Status

The released selector, Inventory, and Magic behavior passed headset testing, including repeated Magic
and Inventory switching. Container and barter were checked for controller-input regressions.
Merchant unpausing and pickpocket walk-away closing passed headset testing. Walk-away closing for
ordinary containers, merchants, and gifts still needs headset verification. The 2.1
headset tests confirmed hard stick deflection no longer jumps or crouches in the menus
tried and that ordinary follower trade accepts input with dialogue still open.
Version 2.2 includes unpaused Books and Journal browsing. A headset pass on the development
build confirmed smooth walking after the shared controller fix and verified Journal tab changes
and Book pause release in the runtime log. Lockpicking, Training, confirmation boxes, and
tutorial popups retain their stock pause behavior.

### SkyUI VR controller gate

SkyUI VR passes every controller poll straight into its menu script, on whichever thread made the poll.
Mods that read controller state during the player update (for example TrueWield VR) poll from a game
worker thread. With paused menus that never overlaps an open menu. With unpaused menus it does, and the
menu script then runs on two threads at once, which can crash.

The plugin therefore re-registers SkyUI VR's controller callback with SkyrimVRTools behind a gate. Every
poll, from any thread, is delivered to SkyUI from the SKSE UI task, newest state per controller, so SkyUI's
menu script runs only where SKSE runs UI work. The swap is verified at startup; if it did not happen
exactly, SkyUI is restored to stock; with an unrecognized SkyrimVRTools build the gate does not install.
A press and release that both land between two UI tasks (under ~20 ms) reach SkyUI as one state.
No SkyUI file is replaced and no SkyUI code is patched. The
gate only acts on the SkyUI VR 1.2.2 DLL (checked by file hash and callback bytes); with any other SkyUI
build it leaves SkyUI alone and says so in `SkyrimSoulsVR-skyui-gate.log`.

When SkyUI VR is installed but the gate cannot install (a SkyUI VR build other than 1.2.2, or a
SkyrimVRTools build other than 2.3-BETA), the plugin shows an in-game message at the main menu. The
menus still unpause, but without that protection.

## Install

Copy `SKSE/Plugins/SkyrimSoulsVRInventory.dll` and `SkyrimSoulsVRInventory.ini` into `Data/SKSE/Plugins/`.
Requires SKSEVR 2.0.12 and VR Address Library. With SkyUI VR, use SkyUI VR 1.2.2 and SkyrimVRTools
2.3-BETA (the current releases of both).

## Configuration (`SkyrimSoulsVRInventory.ini`)

```ini
[General]
; master switch (0 leaves all menus paused as in the stock game)
ControllerMenus=1
; 1 keeps the world running while this menu is open
TweenMenu=1
InventoryMenu=1
MagicMenu=1
FavoritesMenu=1
ContainerMenu=1
BarterMenu=1
GiftMenu=1
Pickpocket=1
BookMenu=1
JournalMenu=1
; Keep ordinary follower gear exchange unpaused (0 restores stock pause)
FollowerGear=1
; Keep controller input in the focused menu
MenuControllerPriority=1
; Distance in metres (0 disables distance-based closing)
AutoCloseDistance=3.0
; SkyUI VR controller gate (default 1; only set 0 to diagnose)
SkyUIControllerGate=1
; work alongside another plugin that already hooks one of these menus (0 = leave that menu stock)
ChainForeignHandlers=1
```

For an older INI, `MagicUnpause` is used when `MagicMenu` is absent. An enabled older INI defaults
the 2.0 menu options to unpaused. When keeping an older INI, add `BookMenu=1` and
`JournalMenu=1` to use the 2.2 additions. Set a menu switch to `0` for stock behavior. When both selector
and Inventory are enabled, their handler installation remains paired. `ContainerMenu` covers ordinary
looting and container theft. `Pickpocket` controls the separate pickpocket mode. `FollowerGear`
currently identifies native NPC gear exchanges by the player's teammate flag. Quest scripts can
also set this flag. Diplomatic Immunity sets it on the hidden gear recipient before forcing the
actor's inventory open. Ordinary follower trade passed headset testing. That forced
quest handover remains unverified. Current source builds enable follower unpausing
by default when `ControllerMenus=1`. Set `FollowerGear=0` to retain stock pause.
The original 2.1.0 package set `FollowerGear=0`.

Auto-close applies to enabled Containers, Barter, Gift and Pickpocketing. It arms after the player
comes within range of the current target. An opening with an unresolved or ambiguous target keeps
its normal manual close. A queued close is canceled if the target changes, the player returns within
range, or the menu has since reopened. An unsupported native close path leaves auto-close inactive
and logs the reason. Follower gear sharing uses normal manual close.

Release builds ignore the development-only keys `LockpickingMenu`, `TrainingMenu`,
`BookDeferredUnpause`, `JournalBrowseExperiment`, `JournalInputTrace` and `MenuDiagnostics`;
Lockpicking and Training keep their stock pause.

Values are `0` or `1`. Comments go on their own line: a comment after a value makes the value invalid.
Any invalid value is refused and the plugin stays inactive rather than guessing; `sksevr.log` then
reports the plugin as incompatible during load. Logs are in
`Documents/My Games/Skyrim VR/SKSE/`: `SkyrimSoulsVR-controller-menus.log` and
`SkyrimSoulsVR-skyui-gate.log` (the gate logs poll and delivery counts, and whether deliveries held the engine's UI locks, every 30 s; the previous session's copy is kept as
`SkyrimSoulsVR-skyui-gate.previous.log`).

## All-menu development testing

Use the all-menu profile in [tools/SkyrimSoulsVRInventory.dev.ini](tools/SkyrimSoulsVRInventory.dev.ini)
as the installed INI for manual development tests. It enables every implemented menu
option, controller priority and the bounded traces in one session. Keep the full
profile enabled between development passes. Use a narrower profile only when a targeted comparison has been agreed. The distributed INI defines the
release defaults.

## Journal development diagnostics

The development build supports the ordinary menu options and the Journal diagnostics. The diagnostics default to off and require `ControllerMenus=1`. `JournalInputTrace=1` records up to 64 button events at each of Journal's native input admission and dispatch callbacks in the controller-menus log. The trace forwards the stock result and leaves menu flags alone. An event absent from the trace may have stopped upstream of Journal.

`JournalBrowseExperiment=1` enables guarded unpausing and can run together with `JournalInputTrace=1`. Both modes accept the normal Windows desktop (`Default`) and toolkit private test desktops. The experiment requires an exact stock opening with no paused parent.

`MenuControllerPriority=1` enables the controller focus handoff. The focused
interactive menu owns controller events for the entire native input batch, including the
event that closes it. Keyboard and mouse events continue along their original routing.
Controller priority follows menus Souls unpaused and stock paused menus with an input context.
After closing, only buttons and sticks observed held by the menu wait for release or recentering.
Skyrim can poll input on different workers. They share the held controls, so recentering on one
worker returns that stick to gameplay on every worker. Held gameplay controls are released once
per focus acquisition. The game retains its existing pause and scheduling behavior. Controller priority runs at the native MenuControls and PlayerControls
listeners. The stock input queue reset ends ownership of the closing input before Skyrim reuses
event storage. The shared dispatcher call stays in place, including a callback installed by another
mod. With `ChainForeignHandlers=1`, the existing executable MenuControls listener is chained.
The old `SuppressJumpAndCrouchInMenus` setting is accepted when `MenuControllerPriority` is omitted.
The release enables this option by default. The development build allows it to be
selected independently.

The headset browse experiment confirmed visible world motion. Skyrim rejected
mapped tab presses during its parallel jobs. Souls buffers fresh
physical Tab Left and Tab Right presses and sends the native key-down and key-up
to the same focused Journal movie at the native UI command drain, just before the
stock queue is processed. It verifies
the native UI locks and Scaleform input route, and forwards the
original UI command callback, including the recognized SKSEVR wrapper. Buffered
presses expire after 250 ms or are cleared when Journal closes. If the tab handoff
cannot install, Journal keeps its stock pause.

Journal tab switching passed headset testing. Settings, MCM, and save/load/quit
remain unqualified. Set `JournalMenu=0` for the original paused behavior.

`MenuDiagnostics=1` enables bounded observation of Book and Lockpicking native Show and Update, signed Lockpicking stick input, and the native jump and crouch stick callbacks while Journal, Inventory, or a Container Menu is open. It also requires `ControllerMenus=1` and defaults off. A Book sample records the native startup state and whether a page texture exists. A Lockpicking sample records the current and expected initialization thread, initialization state, and native pick and lock angles. The traces can run with stock or experimental menu flags and forward the original input and message calls. A jump or crouch latch transition shows native handler state and should be compared with visible gameplay. Use the same DLL and controller settings in both comparisons.

When `MenuDiagnostics=1`, `FollowerGear=1`, and native controller priority is active, the same log also traces verified follower exchanges on either desktop. It records whether Dialogue and the trade are open, their requested input contexts, and a bounded sample of physical controller actions before and after the native input batch. These records show changes anywhere in the batch chain. The trade and dialogue context fields describe the menus' requests. The stock context stack's top entry is recorded when the context reader's native byte checks pass (`4294967295` means unavailable). Use the trace alongside actual navigation and item-transfer results.

When Book is enabled with menu diagnostics, a verified native Book movie callback measures
milliseconds from the native paused insertion event to the first observed frame advance and page
texture. A close line records whether either milestone was seen. These timings measure readiness
while the stock pause is held. Visual rendering and the native pause release are separate checks.

The release uses deferred unpausing whenever `BookMenu=1`. In the development build,
`BookDeferredUnpause=1` selects this same path.
It keeps the book's native pause during opening. After a handled native Update, the
pause is released only when the same stacked book has a page texture, completed page
setup, and owns the sole pause. The verified main-thread movie callback can request
one normal Update per opening after the jobs phase clears and the native page resource
or texture is ready. The timing log records that request and the first eligible
stacked Update observed afterward. With foreign chaining enabled, a compatible earlier Book handler can run
first and forward the update, including powerofthree's Tweaks' Book hook. The
contract verifies the Book Update and setup bodies around the observed presentation
changes and can preserve the Tweaks Take-button call.
If the setup or runtime checks cannot complete, the book stays paused. Test appearance,
page turns, close and reopen, and how long the initial pause feels both for placed
books and books opened from Inventory.

The development Lockpicking option keeps the startup pause until the original menu completes setup on the
game's main thread. If setup is still pending, the verified post-join frame can run
one ordinary Update for the same paused opening under the native UI locks. With
foreign chaining enabled, the checks preserve the Engine Fixes angle guard and
recognized ScrapHeap replacement. Both native model handles must be ready before
the menu releases its own pause through the native UI setter.
The native minigame still handles pick positioning, tension, breakage, and success.
Check that a wrong pick position resists opening and the correct position succeeds.
The native VR tension axis uses its magnitude. The sign of the pick-position axis
controls where the pick moves.

### Item-menu compatibility in development

Replay both item workflows with the relevant unpause options enabled. A weapon recharge
must open the filled-soul-gem list, accept a valid gem, increase the selected weapon's
charge, and apply the stock gem consumption rules. A dialogue handover such as Malborn's
must let the player select and transfer gear, close normally, and advance the quest.
Ordinary follower exchange should still work in both directions. With native controller
priority and foreign chaining enabled, the qualified Dialogue Movement Enabler VR
handler yields a controller-only input batch to the vanilla MenuControls listener when
an unpaused follower trade owns the item context over Dialogue. Ordinary dialogue and
mixed-device batches still take the installed handler. The log reports whether the
compatibility route armed. Verify transfer and closing while Dialogue is still open.

## Building

1. Build CommonLibSSE-NG (alandtse) at commit `729c75cdae6d9917a62e4175e369d71ba3e94a52`, with hde64 from
   minhook (TsudaKageyu) commit `c3fcafdc10146beb5919319d0683e44e3c30d537`:

   ```
   python tools/build_commonlib.py --commonlib <CommonLibSSE-NG source> --hde64 <minhook source>
                                   --vcpkg <vcpkg root> --out <build dir>
   ```

   (Release, `ENABLE_SKYRIM_VR=ON`, SE/AE off, MultiThreadedDLL, Ninja.)

2. Build and test the 2.2 release plugin. Omit `--release` for development testing:

   ```
   python build.py --release --commonlib <CommonLibSSE-NG source> --commonlib-lib <build dir>/CommonLibSSE.lib
                   --vcpkg <vcpkg root>/packages --vs-version "[17.0,18.0)" --toolset 14.44
   ```

* vcpkg `x64-windows-static-md`: spdlog 1.17.0, fmt 12.2.0, directxtk, directxmath, rapidcsv, simpleini.
* The released DLL was built with MSVC 14.44.35207 (VS 2022) and Windows SDK 10.0.26100.0. Step 2
  rebuilds the same DLL byte for byte from the same CommonLibSSE.lib and vcpkg package builds, wherever
  the folders are (both scripts strip the folder prefixes from embedded source names). A CommonLib or
  vcpkg build made on another machine, or with other toolsets, builds and passes the tests but can
  produce different bytes.

`build.py` also builds and runs the offline tests: the native runtime, inventory and menu policy,
patch-slot, SkyUI gate policy and SkyrimVRTools membership tests, and loader-configuration
cases against the built DLL. It never launches the game.

`src/engine_contract.hpp` is generated by `tools/gen_engine_contract.py` (needs Python with `pefile`)
from the unpacked Skyrim VR 1.4.15 executable.

The experimental inventory runtime in `src/native.cpp` and `src/inventory_runtime.cpp` is built only
with `SOULS_EXPERIMENTAL_INVENTORY` defined; release builds ignore its INI keys.

## License and credits

GPL-3.0 (see `LICENSE`). This plugin links CommonLibSSE-NG (GPL-3.0-or-later).

Skyrim Souls VR was developed with [Skyrim Souls RE](https://github.com/Vermunds/SkyrimSoulsRE) by Vermunds
(GPL-3.0, the unpaused-menus mod for Skyrim SE/AE) as a design reference. Its source and behaviour guided
what to build; the VR implementation is independent. Thanks to Vermunds and SniffleMan for that work, and to
the SkyUI VR and SkyrimVRTools authors, whose public callback API the controller gate uses.

Uses spdlog, fmt, DirectXTK, rapidcsv and SimpleIni under their own licenses.
