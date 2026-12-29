/* newlib's utime.h, with the utime() it leaves to each port declared. It is
 * answered in src/platform/uefi/syscalls.c. Installed into the sysroot by
 * tools/uefi/build_toolchain.sh, over newlib's own. */
#ifndef _UTIME_H_
#define _UTIME_H_
#include <sys/utime.h>
#ifdef __cplusplus
extern "C" {
#endif
int utime(const char* path, const struct utimbuf* times);
#ifdef __cplusplus
}
#endif
#endif
