# Hookshot on ARM64 Linux (experimental)

Status: **boots and draws, not playable yet.** Tested once in the original port, on an AYN Thor (Snapdragon 8 Gen 2,
Adreno 740, 11 GB RAM, ArmadaOS, Mesa 26.2.6 Turnip), Hookshot v2.1.0, game 2.0, minimum preset at 1280x720: the title
screen runs at 54-60 fps, the saves of a PC load, and the game world is complete but low in resolution and detail. In
the world it runs at about 5 fps (GPU time about 190 ms a frame, 141 ms of the replay in the memory sync, RAM full and
swapping). Ported onto current `main` and run on an AYN Odin 3 (Snapdragon 8 Elite, Adreno 830, 16 GB, ArmadaOS
20261109, Mesa 26.2.6 Turnip, under Steam's gamescope): with the Minimum preset, the handheld profile and
`RX_VK_LOW_SPEC=1 RX_VK_TEX_MAX_DIM=1024`, Kokiri Forest runs at 28-33 fps (GPU 21-25 ms, replay 10-12 ms a frame)
even on ArmadaOS's Eco power profile; the Auto settings at 1920x1080 ran out of memory (12-15 fps, textures cut back,
swapping).

## Build (on the device, in a Fedora aarch64 container)

Install clang, lld, cmake, ninja, python 3.14 with `requirements.txt`, SDL2/SDL3, Vulkan and SPIR-V headers, VMA and
ffmpeg-free development packages, then, from the clone:

    python -I nx2/nup.py <game.nup> --extract work/dump
    python -I nx2/dump.py --dump work/dump --set
    mkdir -p work/image
    python -I nx2/lift.py --standalone --write                       # about 5 min
    python -I nx2/build.py --standalone --jobs 3                     # about 55 min on 8 cores, 11 GB RAM is tight

`nx2/host_cpu.py` defaults to `armv8-a` on `aarch64` and `nx2/build.py` upgrades to `-march=native` if `clang` resolves
the host CPU (or pass `RX_MARCH=armv8.4-a` / `RX_MARCH=armv8-a` explicitly). Run `work/sa/build/hookshot` from a folder
holding `hookshot_vk.so`, `image.bin` (`work/sa/image`), `romfs` and `user`, with `image.bin --romfs romfs --user user`.
`RX_VK_LOW_SPEC=1` and `HOS_OUTPUT_RES=1280x720` keep a first run small.

## What changed for aarch64

- `nx2/host_cpu.py`, `nx2/build.py`: detect `aarch64`/`arm64`, omit `-mcx16` on ARM64, and pass `-fms-volatile` and
  `-fsigned-char` for host, native-engine, and Vulkan renderer C/C++ code.
- `host/posix/win32_posix.c`: the signal handler's context for aarch64 (pc, sp, the write bit from the ESR), plus
  `ReadFile` retries on `EFAULT` (the export remaps a page read-only for a few ms).
- `host/hos_setjmp.c`: `recomp_sj_setjmp` / `recomp_sj_longjmp` for aarch64.
- `host/hos_thread.c`, `host/hos_jobtrace.c`, `host/hl_gfx.c`, `host/hos_crash_dialog.c`, `host/posix/windows.h`,
  `host/posix/prof.c`, `native/src/bridge/Dispatcher.cpp`, `native/src/c/hl_gfx.cpp`, `gpu/vk/vk_recorder.h`: aarch64
  pause (`yield`), counter (`cntvct_el0`), pc, `_ReadWriteBarrier` hardware fence, and CPU label.
- `gpu/vk/vk_memory.cpp`, `gpu/vk/vk_loader.h`, `gpu/vk/switches.def`: **export mode.** Turnip has no
  `VK_EXT_external_memory_host` and many kernels no udmabuf, so the guest pools cannot be imported. Instead each pool
  piece (32 MB) is allocated as exportable device memory (a dma-buf), the guest bytes are copied into it and it is
  mapped over the guest window with `MAP_FIXED`. While a piece is copied its range is read-only and a thread that writes
  into it waits in a vectored exception handler until the new mapping is in. `RX_VK_NO_EXPORT=1` turns it off (on
  Turnip the renderer then cannot start: there is no other way to give it the guest memory).
- A pool remade larger in export mode (16 MB chunks taken into one import) binds the memory of the pools it takes in,
  in its sparse buffer, and exports only the rest (`import_dma_buf_pieces`, `tests/test_export_merge.py`).

## Crashes on entering an area (fixed)

Loading a save into the world (v2.1.0 on the Thor: Zora's Fountain) and entering Hyrule Field (the Odin 3: three
sessions of three, plus a hang) crashed with the game's threads reading garbage pointers, index data among them, out
of guest memory, each time a moment after the renderer remade a pool larger. In export mode the larger pool got new
memory and a copy of the window, so the old pools, still bound in the submission being recorded and those on the GPU,
were memory of their own: what the GPU wrote through them never reached the game (OoT's GPU writes culling tables and
records into its pools while a scene loads, the same writes the VRAM mirrors had to inherit). The larger pool now binds
the old pools' memory instead. With it the Odin 3 entered Hyrule Field 12 times over three sessions with no crash and
no hang, and a merge takes 0.1-0.3 ms instead of 30-60 ms of copying.

## Not checked

- Visual correctness beyond "the world is there" (no side by side with the x86 build).
- Whether the dma-buf mapping stays coherent under long play (one crash before the write-protect step, none after, over
  a few minutes).
- Other Adreno or Mali devices, other Mesa versions, Android.
- Zora's Fountain on the Odin 3 (the Thor's crash), and long play past the merges: only the Hyrule Field route above.
- Pools given back while live (`imports_give_back`, past 85% of the system heap budget) in export mode: the window keeps
  their memory, so the game's freed pages under them are not zeroed (it did not run in these sessions: no heap budget).
