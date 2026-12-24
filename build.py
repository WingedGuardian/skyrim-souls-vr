"""Build Skyrim Souls VR (SkyrimSoulsVRInventory.dll) and run its offline tests.

Requirements (Windows, x64):
  * MSVC 2022 build tools (found through vswhere), Windows 10/11 SDK
  * CommonLibSSE-NG source (alandtse/CommonLibSSE-NG, commit 729c75cd used for 1.0) and
    CommonLibSSE.lib built from it: Release, ENABLE_SKYRIM_VR=ON, SE/AE off,
    MultiThreadedDLL, vcpkg triplet x64-windows-static-md
  * vcpkg x64-windows-static-md packages: spdlog, fmt, directxtk, directxmath, rapidcsv, simpleini

Example:
  python build.py --commonlib C:/src/CommonLibSSE-NG --commonlib-lib C:/src/CommonLibSSE-NG/build/CommonLibSSE.lib
                  --vcpkg C:/vcpkg/installed

No game is launched and nothing is installed; output goes to ./build.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
SRC, TESTS, OUT = HERE / 'src', HERE / 'tests', HERE / 'build'
TRIPLET = 'x64-windows-static-md'
PACKAGES = ['spdlog', 'fmt', 'directxtk', 'directxmath', 'rapidcsv', 'simpleini']
SYSTEM_LIBS = ['kernel32.lib', 'advapi32.lib', 'bcrypt.lib', 'd3d11.lib', 'd3dcompiler.lib', 'dbghelp.lib',
               'dxgi.lib', 'ole32.lib', 'user32.lib', 'version.lib', 'shell32.lib']
DLL_UNITS = ['controller_menus', 'plugin', 'native', 'inventory_runtime', 'owned_inventory_close', 'skyui_gate']
NO_WINDOW = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
LOADER_CASES = [  # (label, ini text, plugin loads, expected pools)
    ('off', '[General]\nControllerMenus=0\n', True, 0),
    ('product', '[General]\nControllerMenus=1\n', True, 1),
    ('magic', '[General]\nControllerMenus=1\nMagicUnpause=1\n', True, 1),
    ('magic-without-controller', '[General]\nMagicUnpause=1\n', False, 0),
    ('invalid-magic', '[General]\nControllerMenus=1\nMagicUnpause=yes\n', False, 0),
    # Release builds ignore the experimental inventory keys (compiled out).
    ('experimental-keys-ignored', '[General]\nInventoryUnpause=1\nRelocateNormalPhase=1\nGameplayEnabled=1\n', True, 0),
    ('experimental-with-controller', '[General]\nControllerMenus=1\nRelocateNormalPhase=1\n', True, 1),
    # SimpleIni keeps a same-line comment in the value, so this is an invalid value.
    ('inline-comment', '[General]\nControllerMenus=1 ; comment\n', False, 0),
    ('invalid', '[General]\nControllerMenus=yes\n', False, 0),
    ('gate-on', '[General]\nControllerMenus=1\nMagicUnpause=1\nSkyUIControllerGate=1\n', True, 1),
    ('gate-off', '[General]\nControllerMenus=1\nMagicUnpause=1\nSkyUIControllerGate=0\n', True, 1),
    ('gate-invalid', '[General]\nControllerMenus=1\nSkyUIControllerGate=on\n', False, 0),
    ('chain-off', '[General]\nControllerMenus=1\nChainForeignHandlers=0\n', True, 1),
    ('chain-invalid', '[General]\nControllerMenus=1\nChainForeignHandlers=yes\n', False, 0),
    ('auto-close-disabled', '[General]\nControllerMenus=1\nAutoCloseDistance=0\n', True, 1),
    ('auto-close-custom', '[General]\nControllerMenus=1\nAutoCloseDistance=2.5\n', True, 1),
    ('auto-close-invalid', '[General]\nControllerMenus=1\nAutoCloseDistance=3 metres\n', False, 0),
    ('auto-close-negative', '[General]\nControllerMenus=1\nAutoCloseDistance=-1\n', False, 0),
    ('auto-close-nonfinite', '[General]\nControllerMenus=1\nAutoCloseDistance=nan\n', False, 0),
    ('master-off', '[General]\nControllerMenus=0\nMagicMenu=1\nFavoritesMenu=1\nFollowerGear=1\n', True, 0),
    ('magic-explicit-off', '[General]\nControllerMenus=1\nMagicUnpause=1\nMagicMenu=0\n'
     'TweenMenu=0\nInventoryMenu=0\nFavoritesMenu=0\nContainerMenu=0\nBarterMenu=0\nGiftMenu=0\nPickpocket=0\nFollowerGear=0\n', True, 0),
    ('magic-explicit-on', '[General]\nControllerMenus=1\nMagicUnpause=0\nMagicMenu=1\n'
     'TweenMenu=0\nInventoryMenu=0\nFavoritesMenu=0\nContainerMenu=0\nBarterMenu=0\nGiftMenu=0\nPickpocket=0\n', True, 1),
]
MENU_KEYS = ('TweenMenu', 'InventoryMenu', 'MagicMenu', 'FavoritesMenu',
             'ContainerMenu', 'BarterMenu', 'GiftMenu', 'Pickpocket', 'BookMenu', 'LockpickingMenu', 'TrainingMenu', 'FollowerGear')
LOADER_CASES += [
    (f'only-{enabled.lower()}', '[General]\nControllerMenus=1\n' +
     ''.join(f'{key}={int(key == enabled)}\n' for key in MENU_KEYS), True, 1)
    for enabled in MENU_KEYS
] + [
    (f'invalid-{key.lower()}', f'[General]\nControllerMenus=1\n{key}=yes\n', False, 0)
    for key in MENU_KEYS
]


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def msvc_environment(vs_version=None, toolset=None):
    """vs_version: vswhere range such as "[17.0,18.0)" (VS 2022); toolset: vcvars -vcvars_ver, e.g. 14.44."""
    vswhere = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    query = [str(vswhere), '-latest', '-products', '*', '-requires',
             'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath']
    if vs_version:
        query[2:2] = ['-version', vs_version]
    install = subprocess.run(query, capture_output=True, text=True, check=True, creationflags=NO_WINDOW).stdout.strip()
    if not install:
        raise SystemExit('MSVC x64 build tools not found' + (f' for Visual Studio {vs_version}' if vs_version else ''))
    vcvars = Path(install) / 'VC/Auxiliary/Build/vcvars64.bat'
    ver = f' -vcvars_ver={toolset}' if toolset else ''
    dump = subprocess.run(f'"{vcvars}"{ver} >nul && set', shell=True, capture_output=True, text=True, check=True,
                          creationflags=NO_WINDOW).stdout
    env = dict(line.split('=', 1) for line in dump.splitlines() if '=' in line)
    if 'VCToolsVersion' not in env:
        raise SystemExit(f'vcvars64 did not set up a toolset (toolset={toolset!r})')
    return env


def package_dirs(vcpkg):
    vcpkg = Path(vcpkg)
    installed = vcpkg / TRIPLET
    if (installed / 'include').is_dir():
        return [installed / 'include'], [installed / 'lib']
    dirs = [vcpkg / f'{p}_{TRIPLET}' for p in PACKAGES]
    missing = [d for d in dirs if not (d / 'include').is_dir()]
    if missing:
        raise SystemExit('vcpkg packages not found: ' + ', '.join(map(str, missing)))
    return [d / 'include' for d in dirs], [d / 'lib' for d in dirs]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--commonlib', required=True, type=Path, help='CommonLibSSE-NG source root')
    ap.add_argument('--commonlib-lib', required=True, type=Path, help='CommonLibSSE.lib built for VR')
    ap.add_argument('--vcpkg', required=True, type=Path,
                    help='vcpkg "installed" dir, or a "packages" dir with <pkg>_x64-windows-static-md folders')
    ap.add_argument('--vs-version', help='vswhere version range, e.g. "[17.0,18.0)" for Visual Studio 2022')
    ap.add_argument('--toolset', help='MSVC toolset for vcvars, e.g. 14.44 (1.0 was built with 14.44.35207)')
    ap.add_argument('--release', action='store_true', help='build with the supported release menu options')
    args = ap.parse_args()
    output = OUT

    env = msvc_environment(args.vs_version, args.toolset)
    print(f'MSVC {env["VCToolsVersion"]} from {env.get("VSINSTALLDIR", "?")}')
    includes, libdirs = package_dirs(args.vcpkg)
    # CommonLib includes SimpleMath.h directly. Newer DirectXTK ports place it
    # in a subdirectory, while older ports put it at the include root.
    includes += [path / 'directxtk' for path in includes if (path / 'directxtk' / 'SimpleMath.h').is_file()]
    libs = {name: next((d / name for d in libdirs if (d / name).is_file()), None)
            for name in ['spdlog.lib', 'fmt.lib', 'DirectXTK.lib']}
    if None in libs.values():
        raise SystemExit('missing vcpkg libraries: ' + ', '.join(k for k, v in libs.items() if v is None))
    output.mkdir(parents=True, exist_ok=True)

    cxx = ['/nologo', '/c', '/Brepro', '/std:c++latest', '/O2', '/W4', '/WX', '/EHsc', '/MD', '/utf-8', '/Zc:tlsGuards',
           '/Zc:preprocessor', '/Zc:__cplusplus', '/DENABLE_SKYRIM_VR=1', '/DNOMINMAX', '/DWINVER=0x0602',
           '/D_WIN32_WINNT=0x0602', '/DSPDLOG_COMPILED_LIB', '/DSPDLOG_FMT_EXTERNAL', f'/I{SRC}',
           f'/external:I{args.commonlib / "include"}', f'/external:I{args.commonlib / "extern/openvr/headers"}',
           *[f'/external:I{d}' for d in includes], '/external:W0']
    release_define = ['/DSOULS_RELEASE_BUILD'] if args.release else []
    cxx.extend(release_define)
    # Header paths end up in log/assert strings; map them to fixed names so the DLL does not
    # depend on (or reveal) where CommonLibSSE-NG and vcpkg are on the building machine.
    # (/d1trimfile strips the prefix from __FILE__ and std::source_location; /pathmap does not.)
    for path in (args.commonlib, *includes, SRC, TESTS):
        resolved = str(Path(path).resolve())
        for form in dict.fromkeys((resolved + '\\', resolved.replace('\\', '/') + '/')):
            cxx.append(f'/d1trimfile:{form}')
    link = ['/nologo', '/Brepro', '/MACHINE:X64', '/INCREMENTAL:NO', str(args.commonlib_lib), *map(str, libs.values()), *SYSTEM_LIBS]

    def run(label, exe, *cmd):
        if not Path(str(exe)).is_absolute():
            found = shutil.which(str(exe), path=env.get('PATH') or env.get('Path'))
            if not found:
                raise SystemExit(f'{exe} not found on the MSVC PATH')
            exe = found
        result = subprocess.run([str(exe), *[str(c) for c in cmd]], cwd=output, env=env, capture_output=True, text=True,
                                errors='replace', creationflags=NO_WINDOW)
        (output / f'{label}.log').write_text(result.stdout + result.stderr, encoding='utf-8')
        if result.returncode:
            raise SystemExit(f'{label} failed ({result.returncode}):\n{(result.stdout + result.stderr)[-3000:]}')
        return result.stdout

    for unit in DLL_UNITS:
        run(f'compile-{unit}', 'cl.exe', *cxx, f'/Fo{output / (unit + ".obj")}', SRC / f'{unit}.cpp')
    run('rc-version', 'rc.exe', '/nologo', *release_define, f'/fo{output / "version.res"}', SRC / 'version.rc')
    dll = output / 'SkyrimSoulsVRInventory.dll'
    run('link-dll', 'link.exe', '/DLL', *link, f'/OUT:{dll}', *[output / f'{u}.obj' for u in DLL_UNITS],
        output / 'version.res')

    tests = {}
    # Native runtime tests (exercise the inventory runtime and owned-close objects of the DLL itself).
    run('compile-native_tests', 'cl.exe', *cxx, f'/I{TESTS}', f'/Fo{output / "native_tests.obj"}', TESTS / 'native_tests.cpp')
    run('link-native_tests', 'link.exe', *link, '/SUBSYSTEM:CONSOLE', f'/OUT:{output / "native_tests.exe"}',
        output / 'native_tests.obj', output / 'inventory_runtime.obj', output / 'owned_inventory_close.obj')
    tests['native'] = run('run-native_tests', output / 'native_tests.exe', output / 'native_tests-owned.log').strip()
    for name in ['inventory_policy_tests', 'config_loader_host', 'slot_tests', 'gate_membership_tests']:
        run(f'compile-{name}', 'cl.exe', *cxx, f'/I{TESTS}', f'/Fo{output / (name + ".obj")}', TESTS / f'{name}.cpp')
        run(f'link-{name}', 'link.exe', *link, '/SUBSYSTEM:CONSOLE', f'/OUT:{output / (name + ".exe")}', output / f'{name}.obj')
    tests['inventory_policy'] = run('run-inventory_policy_tests', output / 'inventory_policy_tests.exe').strip()
    tests['slots'] = run('run-slot_tests', output / 'slot_tests.exe').strip()
    tests['gate_membership'] = run('run-gate_membership_tests', output / 'gate_membership_tests.exe').strip()
    run('compile-menu_policy_tests', 'cl.exe', '/nologo', '/std:c++20', '/W4', '/WX', '/EHsc', f'/I{SRC}',
        f'/Fe{output / "menu_policy_tests.exe"}', f'/Fo{output / "menu_policy_tests.obj"}', TESTS / 'menu_policy_tests.cpp')
    tests['menu_policy'] = run('run-menu_policy_tests', output / 'menu_policy_tests.exe').strip()
    run('compile-skyui_gate_tests', 'cl.exe', '/nologo', '/std:c++20', '/W4', '/WX', '/EHsc', f'/I{SRC}',
        f'/Fe{output / "skyui_gate_tests.exe"}', f'/Fo{output / "skyui_gate_tests.obj"}', TESTS / 'skyui_gate_tests.cpp')
    tests['skyui_gate'] = run('run-skyui_gate_tests', output / 'skyui_gate_tests.exe').strip()

    # Loader configuration cases: the real DLL is loaded by a host process with each INI.
    ini = dll.with_suffix('.ini')
    loader = {}
    journal_only = '[General]\nControllerMenus=1\n' + ''.join(f'{key}=0\n' for key in MENU_KEYS)
    dev_cases = [
        ('journal-default-stock', journal_only, True, 0),
        ('journal-old-probe-keys-ignored', journal_only + 'JournalProbe=1\nJournalHeadsetProbe=1\n', True, 0),
        ('journal-trace-only', journal_only + 'JournalInputTrace=1\n', True, 0),
        ('journal-browse-only', journal_only + 'JournalBrowseExperiment=1\n', True, 1),
        ('journal-browse-with-trace', journal_only + 'JournalBrowseExperiment=1\nJournalInputTrace=1\n', True, 1),
        ('journal-master-disabled', '[General]\nControllerMenus=0\nJournalBrowseExperiment=1\nJournalInputTrace=1\n', True, 0),
        ('journal-invalid-trace', journal_only + 'JournalInputTrace=yes\n', False, 0),
        ('journal-invalid-browse', journal_only + 'JournalBrowseExperiment=yes\n', False, 0),
        ('menu-trace-stock', journal_only + 'MenuDiagnostics=1\nJournalInputTrace=1\n', True, 0),
        ('menu-trace-master-disabled', '[General]\nControllerMenus=0\nMenuDiagnostics=1\n', True, 0),
        ('menu-trace-invalid', journal_only + 'MenuDiagnostics=yes\n', False, 0),
    ]
    priority_cases = [
        ('controller-priority-on', '[General]\nControllerMenus=1\nMenuControllerPriority=1\n', True, 1),
        ('controller-priority-without-menu', journal_only + 'MenuControllerPriority=1\n', True, 0),
        ('controller-priority-invalid', journal_only + 'MenuControllerPriority=yes\n', False, 0),
        ('controller-priority-legacy', '[General]\nControllerMenus=1\nSuppressJumpAndCrouchInMenus=1\n', True, 1),
    ]
    book_cases = [
        ('book-deferred-alone', journal_only + 'BookDeferredUnpause=1\n', True, 0),
        ('book-deferred-enabled', journal_only.replace('BookMenu=0', 'BookMenu=1') + 'BookDeferredUnpause=1\n', True, 1),
        ('book-deferred-invalid', journal_only + 'BookDeferredUnpause=yes\n', False, 0),
    ]
    dev_profile = (HERE / 'tools/SkyrimSoulsVRInventory.dev.ini').read_text(encoding='utf-8')
    follower_cases = [
        ('follower-default-on', journal_only.replace('FollowerGear=0\n', ''), True, 1),
        ('follower-explicit-off', journal_only, True, 0),
    ]
    cases = LOADER_CASES + priority_cases + follower_cases
    if args.release:
        excluded = ('BookDeferredUnpause', 'TrainingMenu',
                    'JournalBrowseExperiment', 'JournalInputTrace', 'MenuDiagnostics', 'NativeTradeDialogue')
        excluded_cases = {f'{case}-{name.lower()}' for case in ('only', 'invalid') for name in excluded}
        cases = [(name, ini, True, int(name.startswith('invalid-'))) if name in excluded_cases
                 else (name, ini, ok, pools) for name, ini, ok, pools in cases]
        public_ini = (HERE / 'dist/SKSE/Plugins/SkyrimSoulsVRInventory.ini').read_text(encoding='utf-8')
        if [line for line in public_ini.splitlines() if line.startswith('JournalMenu=')] != ['JournalMenu=0']:
            raise SystemExit('release INI must default JournalMenu to 0')
        if [line for line in public_ini.splitlines() if line.startswith('LockpickingMenu=')] != ['LockpickingMenu=1']:
            raise SystemExit('release INI must enable LockpickingMenu')
        no_menus = '[General]\nControllerMenus=1\n'
        no_menus += ''.join(f'{key}=0\n' for key in MENU_KEYS if key not in excluded)
        no_menus += ''.join(f'{key}=1\n' for key in excluded)
        cases += [
            ('release-ini', public_ini, True, 1),
            ('release-nonshipping-keys-ignored', no_menus, True, 0),
            ('release-journal-omitted', journal_only, True, 0),
            ('release-journal-on', journal_only + 'JournalMenu=1\n', True, 1),
            ('release-journal-off', journal_only + 'JournalMenu=0\n', True, 0),
            ('release-journal-invalid', journal_only + 'JournalMenu=yes\n', False, 0),
            ('release-book-and-journal-master-off', public_ini.replace('ControllerMenus=1', 'ControllerMenus=0'), True, 0),
        ]
    else:
        cases += dev_cases + book_cases + [
            ('native-trade-disabled', journal_only + 'NativeTradeDialogue=0\n', True, 0),
            ('native-trade-invalid', journal_only + 'NativeTradeDialogue=yes\n', False, 0),
            ('dev-all-menus', dev_profile, True, 1),
        ]
    for label, text, loads, pools in cases:
        ini.write_text(text)
        result = json.loads(run(f'loader-{label}', output / 'config_loader_host.exe',
                                'valid-config' if loads else 'bad-config', dll))
        if not result['info_valid'] or bool(result['load']) != loads or result['pools'] != pools:
            raise SystemExit(f'loader case {label}: expected load={loads} pools={pools}, got {result}')
        release_pools = {'product': 304, 'release-ini': 336, 'only-lockpickingmenu': 224,
                         'only-bartermenu': 288, 'only-followergear': 304}
        if args.release and label in release_pools and result['pool_bytes'] != release_pools[label]:
            raise SystemExit(f'loader case {label}: incorrect space for the native menu hooks')
        if label == 'dev-all-menus' and result['pool_bytes'] != 336:
            raise SystemExit(f'loader case {label}: native trade trampoline space was not reserved')
        loader[label] = 'pass'
    ini.unlink()

    report = {'dll': dll.name, 'dll_sha256': sha256(dll), 'msvc': env['VCToolsVersion'],
              'profile': 'release-3.0.0' if args.release else 'development',
              'windows_sdk': env.get('WindowsSDKVersion', '').strip('\\'), 'tests': tests, 'loader_cases': loader,
              'commonlib_lib_sha256': sha256(args.commonlib_lib)}
    (output / 'build-report.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
