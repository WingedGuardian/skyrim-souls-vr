"""Mutation check: each SkyUI gate policy mutation must turn tests/skyui_gate_tests.cpp red.

Usage: python tests/mutate_gate.py   (finds VS 2022 / MSVC 14.44 the same way build.py does)
"""
import shutil
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO))
import build  # noqa: E402

WORK = REPO / 'build' / 'mutants'
MUTANTS = {
    'ownership ignores critical section owner': ('csOwner == thread && ', ''),
    'ownership ignores critical section depth': ('csDepth > 0 && ', ''),
    'ownership ignores UI lock owner': ('uiOwner == thread && ', ''),
    'ownership ignores UI lock depth': (' && uiDepth != 0', ''),
    'ownership accepts thread 0': ('thread != 0 && ', ''),
    'device bound off by one': ('index < maxDevices', 'index <= maxDevices'),
    'size floor dropped': ('size >= sizeof(std::uint32_t) && ', ''),
    'size ceiling off by one': ('size <= slotSize', 'size <= slotSize + 1'),
}


def run(env, cl, header):
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    (WORK / 'skyui_gate_policy.hpp').write_text(header)
    shutil.copy(REPO / 'tests/skyui_gate_tests.cpp', WORK)
    c = subprocess.run([cl, '/nologo', '/std:c++20', '/EHsc', f'/Fe{WORK / "t.exe"}', f'/Fo{WORK / "t.obj"}',
                        str(WORK / 'skyui_gate_tests.cpp')], cwd=WORK, env=env, capture_output=True, text=True,
                       creationflags=build.NO_WINDOW)
    if c.returncode:
        return 'COMPILE-FAIL'
    r = subprocess.run([str(WORK / 't.exe')], capture_output=True, text=True, creationflags=build.NO_WINDOW)
    return 'GREEN' if r.returncode == 0 else 'RED ' + r.stdout.strip()[:80]


def main():
    env = build.msvc_environment('[17.0,18.0)', '14.44')
    cl = shutil.which('cl.exe', path=env['PATH'])
    source = (REPO / 'src/skyui_gate_policy.hpp').read_text()
    baseline = run(env, cl, source)
    print('baseline:', baseline)
    survivors = 0 if baseline == 'GREEN' else 1
    for name, (before, after) in MUTANTS.items():
        if source.count(before) != 1:
            raise SystemExit(f'mutation anchor moved: {name}')
        result = run(env, cl, source.replace(before, after))
        print(f'{name}: {result}')
        survivors += not result.startswith('RED')
    shutil.rmtree(WORK)
    raise SystemExit(1 if survivors else 0)


if __name__ == '__main__':
    main()
