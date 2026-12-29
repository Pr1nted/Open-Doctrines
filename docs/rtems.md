# Open Doctrines on RTEMS

RTEMS is the real-time operating system that runs on spacecraft, satellites
and particle accelerators. The game's headless server runs on RTEMS 6: the
same simulation sources as every other build, linked with the kernel into one
image. It boots on QEMU's emulation of the Xilinx ZynqMP (four Cortex-A53s),
loads the 1939 world, plays three turns with every country AI-driven, writes
the save and exits. CI runs this in `other-os-game.yml` (job `rtems-aarch64`).

It is the server and not the game: an RTEMS board has a serial console, not a
screen.

## Build and run

```
tools/rtems/build_toolchain.sh ~/opt/od-rtems       # once; about half an hour
cmake -S . -B build-rtems -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=cmake/rtems/rtems.toolchain.cmake
ninja -C build-rtems OpenDoctrinesServer
tools/rtems/smoke.sh build-rtems/OpenDoctrinesServer
```

`tools/rtems/smoke.sh` boots the image with
`qemu-system-aarch64 -machine xlnx-zcu102 -m 4096` and passes when the server
played and returned 0. On an Apple-silicon Mac under emulation the three turns
take about eleven seconds.

## How it fits together

- **One image.** RTEMS links the application and the OS together; there is no
  loader and no disk. `src/platform/rtems/init.c` is the whole startup: it
  configures RTEMS (`confdefs.h`), unpacks the game's data into the in-memory
  file system, and calls the server's `main()` with `OD_RTEMS_ARGS`, a CMake
  cache entry -- by default `--simulate data/STDmaps/1939.odmap 3 RtemsCheck`.
- **The data is inside the image.** `tools/rtems/pack_data.py` packs `data/`
  as a ustar archive (no audio, no icons, no saves: 68 MB),
  `src/platform/rtems/data.S` links it in, and RTEMS's `rtems_tarfs_load`
  unpacks it to `/od` at start. A save goes to RAM and is gone at power-off.
- **Real threads.** RTEMS has POSIX threads, so the AI's threads are real ones.
- **Offline.** Without libbsd RTEMS has no network stack; the build has
  `OD_ENABLE_NET` off, and `getifaddrs` is the DOS build's stand-in.
- **`unlinkat`** is not in RTEMS 6 and libstdc++'s `remove_all` calls it.
  `src/platform/rtems/unlinkat.c` provides it, wrapping `opendir`/`closedir`
  to remember which path each directory descriptor was opened from.

## Why the ZynqMP and not QEMU's "virt" board

RTEMS's `a53_lp64_qemu` BSP is the plainer target, but it never enables the
MMU, so all of RAM is Device memory. On Device memory a 16-byte store that is
not 16-byte aligned faults, and compiled C++ makes them all the time: the first
image built for it died in RTEMS's own heap setup before the first thread.
`zynqmp_qemu` sets up the MMU.

## RAM

The BSP is built for 2 GiB (`BSP_XILINX_ZYNQMP_RAM_LENGTH = 0x80000000`, all
of the ZynqMP's low DDR region) rather than its default of 1 GiB, which has
not been tried: the image is 79 MB, the unpacked data another 68 MB, and the
1939 world needs room on top.
