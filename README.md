# Skyrim Souls VR

Skyrim Souls VR is an SKSE plugin for **Skyrim VR 1.4.15**. Version 3.0 adds unpaused
lockpicking and improves the transition from dialogue to follower and merchant trade.
Focused menus keep their controller input. Each supported menu has its own pause switch.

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
and Book pause release in the runtime log. The 3.0 development build passed headset checks
for lockpicking and follower trade. The follower panel stayed in place during a head turn,
and the physical controllers produced navigation input. Training, confirmation boxes, and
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
LockpickingMenu=1
JournalMenu=0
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
the 2.0 menu options to unpaused. When keeping an older INI, add `BookMenu=1` to enable
unpaused books. Add `LockpickingMenu=1` to enable unpaused lockpicking when keeping
an older INI. The distributed INI includes that setting. The distributed INI keeps
`JournalMenu=0` for normal manual saves. With `JournalMenu=1`, Quests can run unpaused
on the supported SkyUI VR Journal movie. Stats and System keep the normal pause.
Set a menu switch to `0` for stock behavior. When both selector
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

Release builds configure the verified trade dialogue handoff automatically for the enabled
trade menus. The development-only keys `TrainingMenu`, `NativeTradeDialogue`,
`BookDeferredUnpause`, `JournalBrowseExperiment`, `JournalInputTrace` and `MenuDiagnostics`
are ignored by the release configuration. Training keeps its stock pause.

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

The Journal starts paused, including when it remembers System as the last tab. The tab
guard lets the verified Quests page resume the world and restores the native pause before
activating Stats or System. A protected tab change that arrives outside the safe UI phase
is deferred until that phase can pause the menu. Unrecognized movies keep all tabs paused.
The manual-save path with selective pausing still needs an in-game check. Set `JournalMenu=0`
for the original paused behavior throughout.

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
game's main thread. At the first eligible frame join it leaves the menu paused for
one frame so Skyrim can position it. At the next eligible join it uses completed
native setup or requests one ordinary Update for the same opening under the native
UI locks. To check placement, trade with an NPC, close the menu, travel to
another cell and try the same lock twice. The mechanism should appear in
front of the player both times. Check the lock face, moving pick, difficulty,
pick count and button prompts separately from the pause state.

In a headless test at the Markarth jewelry stall, both openings placed the
mechanism near the player after travel. The camera was level with the case
edge, which obscured much of the lock. Neither capture showed the prompts.
Repeat from standing eye height with a clear view before judging visibility.
Compare the view just before activation with the open menu. A nearby model
with its visibility flag set can still be hidden behind scenery.

With foreign chaining enabled, the checks preserve the Engine Fixes angle guard and
recognized ScrapHeap replacement. Both native model handles must be ready before
the menu releases its own pause through the native UI setter. On the first initialized
opening, the build also verifies and installs a correction for the lock cylinder's
rotation sequence. Only that opening's sequence uses the lock's angle-driven time
while it writes the pose. Lockpicking keeps its stock pause if the correction is unavailable.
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
compatibility route armed.

In development builds with `NativeTradeDialogue=0`, when Souls verifies an unpaused follower exchange or
merchant barter opened with the current speaker, it queues Skyrim's normal dialogue close after
trade opens. With foreign chaining enabled, Souls can verify the close paths in
Dialogue Movement Enabler VR and Instantly Skip Dialogue NG. It checks each live
wrapper and its saved handler until the chain reaches Skyrim's stock handler.
If the UI queue is busy during opening, the plugin checks again during the same trade's
native movie update for up to one second. The trade, dialogue and speaker must still
match before it submits the close. If the live chain or queue cannot be verified,
dialogue remains available for manual closure. Verify trade stays open and accepts input.
In a development build with MenuDiagnostics enabled, the controller-menus log identifies the
first check that refused the close for each of up to 32 observed trade openings.

### Trade and lockpicking comparison

The release configuration and the all-menu development profile both use the native
trade dialogue handoff. When the dialogue handler and rendering code match, Skyrim uses its normal dialogue
suppression while a verified unpaused follower trade or merchant barter for the
current speaker is on the stack. Both types of trade can set `closeInProgress`
while dialogue still accepts input. They use the same speaker check during that
handoff. A closed topic, a shutdown request (`shutMenu`), or a different speaker
prevents suppression. Skyrim handles
restoration when trade leaves the stack. A topic refresh preserves an already-suppressed dialogue while
the same trade owns it. Skyrim still refreshes the list, resets ordinary
dialogue input and handles normal paused menus. The world remains unpaused. The old queued dialogue close is bypassed in
this handoff. The development INI can switch between the two routes.

While dialogue is open, Skyrim normally requests fresh VR panel placement each
frame. Merchant barter already has an exception. Version 3.0 extends that
exception to a verified, unpaused follower exchange while it owns dialogue
suppression. The engine still places the panel normally on open and handles
occlusion. If the placement code differs, the log reports that the exception
was declined and the native placement rule stays in effect.

With development `MenuDiagnostics=1`, `Trade state` records the menu-open and close events
and the first four qualified movie updates per trade. It then records state changes
and one sample per second while updates continue, up to 128 samples per trade.
The trace includes the speaker and trade target, pause count, Dialogue stack flags,
input suppression and follower remap. During movie updates, `movieVisible` reads
Scaleform's Dialogue visibility and `tradeFocused` checks menu focus. A value of
-1 means unavailable. The suppression byte, topic state and movie visibility can
change independently. Pair them with a frame capture when assessing visible
overlap. A delayed dialogue timeout does not pass the trade test.

To compare navigation, open a follower exchange and merchant barter through
dialogue. In the first 20 seconds of each, select a list with several items.
Move down and up with the left stick, release it, then repeat with the right.
Turn your head left and right while keeping both sticks neutral. Check whether
the window stays in place and whether either stick moves the player.

- Match `Follower input` or `Merchant input` to `Trade view` by `opening` and
  millisecond `tick`. Skip inputs with a zero opening or a different `exitOpening`.
  Stick samples include signed axes before and after dispatch. The route is
  `bypass` for the qualified follower override, `stock` for the native listener
  or `chain` for another listener. Each stick and fresh button presses have
  separate limits of 16 samples per session for each trade context.
- `direction` is Skyrim's shared direction before and after a batch. Zero means
  neutral, 37 through 40 mean left, up, right and down, and -1 means unavailable.
  Both hands can contribute. Compare one stick at a time with the focused
  movie's list state, selected index and active segment. An unchanged direction
  can include repeated scrolling.
- `Trade view` samples at most five times a second for up to 100 samples per
  opening. Horizontal angles in degrees describe the headset, UI node, in-world
  quad and Dialogue node. Compare changes across a turn. The nodes are possible
  anchors and the headset view decides which window actually moved. Missing
  values appear as `nan`.

`Lock model` samples the live lock and pick controller targets immediately before
unpausing and during stick input. Compare the parent, hidden flag, world position
and scale only for `state=sampled`. These values describe the root nodes. They
cannot establish whether the headset displayed the child meshes or the UI overlay.

`Lock mechanics` keeps separate bounded samples for positioning and tension. It records
the native pick and cylinder angles, permitted cylinder turn, sweet-spot center and
widths, break-time parameter, broken-pick counter and tension. The log reports the
first difference in the cylinder routine.
The read-only fields are checked against the native instructions that own their
layout. Run the same input on a challenging lock using ordinary breakable picks in a protected fixture. Compare
the paused and unpaused menu at their measured angles, including a wrong angle,
partial progress, a correct angle, release, breakage and reopening. The all-enabled
configuration is the development candidate. A temporary paused control can use the
same DLL with only `LockpickingMenu`, `FollowerGear` and `BarterMenu` disabled.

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
