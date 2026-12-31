/* Linux on Scratch: uClibc built for a machine with no MMU has no dynamic
 * loader, so no <dlfcn.h>. The one caller looks for the Steam client library,
 * which does not exist there either: every lookup fails. */
#pragma once
#define RTLD_LAZY  1
#define RTLD_NOW   2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100
static inline void* dlopen(const char* file, int mode) { (void)file; (void)mode; return 0; }
static inline void* dlsym(void* handle, const char* name) { (void)handle; (void)name; return 0; }
static inline int dlclose(void* handle) { (void)handle; return 0; }
static inline char* dlerror(void) { return (char*)"no dynamic loading on this machine"; }
