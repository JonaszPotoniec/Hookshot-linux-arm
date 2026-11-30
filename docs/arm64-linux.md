# Hookshot on ARM64 Linux (experimental)

Status: **boots and draws, not playable yet.** Tested once in the original port, on an AYN Thor (Snapdragon 8 Gen 2,
Adreno 740, 11 GB RAM, ArmadaOS, Mesa 26.2.6 Turnip), Hookshot v2.1.0, game 2.0, minimum preset at 1280x720: the title
screen runs at 54-60 fps, the saves of a PC load, and the game world is complete but low in resolution and detail. In
the world it runs at about 5 fps (GPU time about 190 ms a frame, 141 ms of the replay in the memory sync, RAM full and
swapping). Ported onto current `main` (targeting an AYN Odin 3 on ArmadaOS with Mesa Turnip); not yet runtime-tested on
the device after the forward-port.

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
  into it waits in a vectored exception handler until the new mapping is in. `RX_VK_NO_EXPORT=1` turns it off.

## Known crash (open)

Loading a save into the world (tested on v2.1.0: Zora's Fountain) crashes every time, at the same place: a guest read
through a garbage pointer (`0x0c58dffd000033ff`, looks like raw data, not a pointer) in guest function `f_8051ec30`,
called from `f_805215b0`. Same with the headless and the Steam launch. Ruled out so far: x86 memory ordering
(`-fms-volatile` plus fences), `char` signedness, `EFAULT` from file reads during the export copy. Not ruled out: the
export mode itself, a bug in the lifter's non-x86 fallbacks, an HLE call that returns wrong data on aarch64. The title
screen is stable at 54-60 fps; no in-world fps above ~9 was measured.

## Not checked

- Visual correctness beyond "the world is there" (no side by side with the x86 build).
- Whether the dma-buf mapping stays coherent under long play (one crash before the write-protect step, none after, over
  a few minutes).
- Other Adreno or Mali devices (including Adreno 830 on Odin 3), other Mesa versions, Android.
