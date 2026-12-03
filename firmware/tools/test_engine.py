#!/usr/bin/env python3
"""
Build and run the host-side engine tests (Phase 4, no hardware):

    python tools/test_engine.py          # quiet
    python tools/test_engine.py -v       # also print every engine log line

Compiles main/engine_core.c + main/mouse_core.c + tools/test_engine_host.c with the host C compiler (gcc/clang/cc),
with AddressSanitizer + UBSan when the compiler supports them. Needs main/keymap_generated.h
(run tools/gen_keymap.py first). Exit code = the test program's.
"""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAIN = HERE.parent / "main"


def main():
    cc = shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not cc:
        print("test_engine: no host C compiler (gcc/clang) found; install one (e.g. MSYS2 gcc) to run this test")
        return 2
    if not (MAIN / "keymap_generated.h").is_file():
        print("test_engine: main/keymap_generated.h missing; run python tools/gen_keymap.py first")
        return 2
    base = [cc, "-std=gnu17", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-sign-compare", "-g",
            "-I", str(MAIN), str(HERE / "test_engine_host.c"), str(MAIN / "engine_core.c"), str(MAIN / "mouse_core.c")]
    with tempfile.TemporaryDirectory() as d:
        exe = str(Path(d) / ("test_engine.exe" if sys.platform == "win32" else "test_engine"))
        for san in (["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"], []):
            r = subprocess.run(base + san + ["-o", exe], capture_output=True, text=True)
            if r.returncode == 0:
                print("test_engine: built with %s%s" % (cc, " (+ASan/UBSan)" if san else ""))
                break
        else:
            print(r.stdout + r.stderr)
            return 2
        return subprocess.run([exe] + sys.argv[1:]).returncode


if __name__ == "__main__":
    sys.exit(main())
