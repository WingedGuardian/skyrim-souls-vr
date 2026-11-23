"""Build CommonLibSSE-NG for Skyrim Souls VR: VR only, Release, path-neutral and reproducible.

  python tools/build_commonlib.py --commonlib <CommonLibSSE-NG source> --hde64 <minhook source>
                                  --vcpkg <vcpkg root> --out <build dir>

CommonLibSSE-NG at commit 729c75cdae6d9917a62e4175e369d71ba3e94a52; hde64 comes from minhook
(TsudaKageyu/minhook c3fcafdc10146beb5919319d0683e44e3c30d537). MSVC 14.44 (VS 2022), Ninja, vcpkg triplet
x64-windows-static-md. /d1trimfile strips the source and build folder prefixes, so the library and
the plugin DLL built from it do not depend on where these folders are.
"""
import argparse, os, shutil, subprocess
from pathlib import Path

NO_WINDOW = getattr(subprocess, 'CREATE_NO_WINDOW', 0)


def msvc_env():
    vswhere = Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    vs = subprocess.run([str(vswhere), '-version', '[17.0,18.0)', '-products', '*', '-latest', '-property',
                         'installationPath'], capture_output=True, text=True, creationflags=NO_WINDOW).stdout.strip()
    if not vs:
        raise SystemExit('Visual Studio 2022 not found')
    vcvars = Path(vs) / 'VC/Auxiliary/Build/vcvars64.bat'
    out = subprocess.run(f'"{vcvars}" -vcvars_ver=14.44 >nul && set', shell=True, capture_output=True, text=True,
                         creationflags=NO_WINDOW).stdout
    env = dict(line.split('=', 1) for line in out.splitlines() if '=' in line)
    if not env.get('VCToolsVersion', '').startswith('14.44'):
        raise SystemExit(f"MSVC 14.44 not found (got {env.get('VCToolsVersion')})")
    return env


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--commonlib', type=Path, required=True)
    ap.add_argument('--hde64', type=Path, required=True)
    ap.add_argument('--vcpkg', type=Path, required=True, help='vcpkg root (has scripts/ and installed/)')
    ap.add_argument('--out', type=Path, required=True)
    ap.add_argument('--jobs', type=int, default=4, help='parallel compiles (each can use over 1 GB)')
    a = ap.parse_args()
    src, hde, out = a.commonlib.resolve(), a.hde64.resolve(), a.out.resolve()

    def pkg(name):
        path = a.vcpkg / 'packages' / f'{name}_x64-windows-static-md'
        if not path.is_dir():
            raise SystemExit(f'vcpkg package missing: {path}')
        return path
    # /d1trimfile strips these prefixes from __FILE__ and std::source_location (which /pathmap does not).
    # Quoted (paths may contain spaces) and in forward-slash form, which also trims backslash paths.
    maps = [f'"/d1trimfile:{str(path).replace(chr(92), "/")}/"' for path in (src, hde, out)]
    flags = ' '.join(['/DWIN32', '/D_WINDOWS', '/GR', '/EHsc', '/Brepro', *maps])
    env = msvc_env()
    cmake = shutil.which('cmake', path=env.get('PATH') or env.get('Path'))
    if not cmake:
        raise SystemExit('cmake not found on the MSVC PATH')
    configure = [cmake, '-S', str(src), '-B', str(out), '-G', 'Ninja',
                 f'-DCMAKE_TOOLCHAIN_FILE={a.vcpkg / "scripts/buildsystems/vcpkg.cmake"}',
                 '-DVCPKG_TARGET_TRIPLET=x64-windows-static-md', f'-DVCPKG_INSTALLED_DIR={a.vcpkg / "installed"}',
                 '-DVCPKG_MANIFEST_MODE=OFF', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL',
                 '-DENABLE_SKYRIM_VR=ON', '-DENABLE_SKYRIM_SE=OFF', '-DENABLE_SKYRIM_AE=OFF', '-DBUILD_TESTS=OFF',
                 '-DSKSE_SUPPORT_XBYAK=OFF', f'-DFETCHCONTENT_SOURCE_DIR_HDE64={hde}',
                 # vcpkg packages used directly (package folders, not an "installed" tree).
                 f'-DCMAKE_PREFIX_PATH={pkg("directxmath")};{pkg("rapidcsv")}',
                 *(f'-D{name}_DIR={pkg(name) / "share" / name}' for name in ('spdlog', 'fmt', 'directxtk', 'directxmath')),
                 f'-DRAPIDCSV_INCLUDE_DIRS={pkg("rapidcsv") / "include"}',
                 f'-DCMAKE_CXX_FLAGS={flags}', f'-DCMAKE_C_FLAGS={flags}', '-DCMAKE_STATIC_LINKER_FLAGS=/Brepro']
    out.mkdir(parents=True, exist_ok=True)
    for label, cmd in (('configure', configure), ('build', [cmake, '--build', str(out), '--target', 'CommonLibSSE', '--parallel', str(a.jobs)])):
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, errors='replace', creationflags=NO_WINDOW)
        (out / f'souls-{label}.log').write_text(r.stdout + r.stderr, encoding='utf-8')
        if r.returncode:
            raise SystemExit(f'{label} failed:\n{(r.stdout + r.stderr)[-3000:]}')
    print(out / 'CommonLibSSE.lib')


if __name__ == '__main__':
    main()
