What a C library underneath the DOS stand-ins (`src/platform/dos/include`)
is expected to have, and newlib does not. Those headers `include_next` the
system's own `netinet/in.h` and `sys/mman.h`, as DJGPP has them; this
directory comes after them on the UEFI build's include path and is that
system. See OD_UEFI in CMakeLists.txt.
