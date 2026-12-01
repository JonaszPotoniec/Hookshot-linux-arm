"""Export mode (Linux without VK_EXT_external_memory_host or udmabuf, Mesa Turnip): a pool made larger binds the memory of
the pools it takes in, and exports only the rest of its range.

In export mode each pool's memory is the GPU's, mapped over the game's window. A pool remade larger used to get new memory
and a copy of the window, with the window mapped over it: the old pools, still bound in the submission being recorded and
in those on the GPU, were then memory of their own, and what the GPU wrote through them never reached the game (Hyrule
Field: the game's threads read pointers out of its pools that were index data, and crashed). import_dma_buf_pieces is cut
out of gpu/vk/vk_memory.cpp and run against stand-ins: the old pools' memory is bound where their ranges are, the window is
never exported again over them, every byte of the sparse buffer is bound once, the new pool owns what it binds, a failed
import frees only what it made, and old pools off the sparse blocks are copied as before.

    python -I -B tests/test_export_merge.py --cxx clang++ --headers /usr/include
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
CASES = ["merge-two", "grow", "gap", "padding", "gap-fails", "bind-fails", "misaligned", "none"]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--headers", type=Path, required=True)
    a = p.parse_args()
    source = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    actual = block(source, "bool import_dma_buf_pieces(")
    fixture = (ROOT / "tests/export_merge_test.cpp").read_text(encoding="utf-8").replace("/* ACTUAL */", actual)
    failed = []
    with tempfile.TemporaryDirectory(prefix="export-merge-") as temp:
        cpp = Path(temp) / "fixture.cpp"
        cpp.write_text(fixture, encoding="utf-8")
        exe = Path(temp) / "fixture.exe"
        subprocess.run([a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                        "-Wno-unused-function", "-pthread", "-I" + str(a.headers), str(cpp), "-o", str(exe)], check=True)
        for case in CASES:
            r = subprocess.run([str(exe), case], capture_output=True, text=True, timeout=15)
            if r.returncode:
                failed.append(case)
                print("FAIL " + case + ":\n" + (r.stdout + r.stderr).strip())
    if failed:
        raise SystemExit("export merge: %d of %d cases failed: %s" % (len(failed), len(CASES), ", ".join(failed)))
    print("export merge: %d cases passed" % len(CASES))


if __name__ == "__main__":
    main()
