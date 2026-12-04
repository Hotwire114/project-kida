"""Stage runtime/overlay_toolchain from the player's installed build tools.

Shaolin loads further game code (character and stage packages in MAIN/MAIN.FLD) at heap
addresses that change from scene to scene, so it cannot all be compiled ahead of time. The
psxrecomp runtime compiles such code in the background as it is met, when a toolchain
folder sits beside the game exe. Every piece of it is already on the player's PC from
setup: the toolkit's Python, the psxrecomp recompiler, the runtime headers and clang
(named in compiler.txt). Nothing is downloaded and no game data is involved; the cache the
runtime fills lives in the player's own installation.

  stage_overlay_toolchain.py --runtime <runtime dir> --workspace <toolkit dir>
"""
import argparse, os, pathlib, shutil

ap = argparse.ArgumentParser()
ap.add_argument('--runtime', required=True); ap.add_argument('--workspace', required=True)
a = ap.parse_args()
X = '.exe' if os.name == 'nt' else ''
ws = pathlib.Path(a.workspace).resolve(); runtime = pathlib.Path(a.runtime).resolve()
framework = ws / 'work/upstream/psxrecomp'; tools = ws / 'work/tooling/toolchain'
dest = runtime / 'overlay_toolchain'
if dest.exists(): shutil.rmtree(dest)
dest.mkdir(parents=True)
shutil.copytree(tools / 'python', dest / 'python')
shutil.copy2(ws / ('work/build-framework/psxrecomp-game' + X), dest / ('psxrecomp-game' + X))
# The recompiler is linked against the toolchain's C++ runtime: those DLLs go beside it, or
# Windows stops it at start-up with a (hidden) missing-DLL error and the compile never ends.
for dll in ('libc++.dll', 'libunwind.dll'):
    if (tools / 'bin' / dll).is_file(): shutil.copy2(tools / 'bin' / dll, dest / dll)
shutil.copy2(framework / 'tools/compile_overlays.py', dest)
for helper in ('aot_overlay_pipeline.py', 'extract_overlays.py'):
    if (framework / 'tools' / helper).is_file(): shutil.copy2(framework / 'tools' / helper, dest)
inc = dest / 'include'; inc.mkdir()
for h in (framework / 'runtime/include').iterdir():
    if h.name.endswith(('.h', '.c.inc')): shutil.copy2(h, inc)
(dest / 'bios').mkdir()
for p in (framework / 'bios').glob('*.toml'): shutil.copy2(p, dest / 'bios')
seeds = dest / 'recompiler/seeds'; seeds.mkdir(parents=True)
for p in (framework / 'recompiler/seeds').glob('*.json'): shutil.copy2(p, seeds)
(dest / 'compiler.txt').write_text(str(tools / 'bin' / ('clang' + X)) + '\n', encoding='utf-8')
print('overlay toolchain staged at', dest)
