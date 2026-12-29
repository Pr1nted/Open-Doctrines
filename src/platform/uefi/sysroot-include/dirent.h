/* <dirent.h> for the UEFI port. newlib's generic target has none, and
 * libstdc++'s <filesystem> needs one. opendir, readdir and closedir are in
 * src/platform/uefi/syscalls.c, over UEFI's simple file system protocol.
 * Installed into the toolchain's sysroot by tools/uefi/build_toolchain.sh. */
#ifndef OD_UEFI_DIRENT_H
#define OD_UEFI_DIRENT_H

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All of POSIX's, because libstdc++ maps each of them; only DT_DIR and DT_REG
 * are ever reported, FAT having nothing else. */
#define DT_UNKNOWN 0
#define DT_FIFO    1
#define DT_CHR     2
#define DT_DIR     4
#define DT_BLK     6
#define DT_REG     8
#define DT_LNK     10
#define DT_SOCK    12

struct dirent {
    ino_t         d_ino;
    unsigned char d_type;
    char          d_name[256];
};

typedef struct od_uefi_dir DIR;

DIR*           opendir(const char* path);
struct dirent* readdir(DIR* d);
int            closedir(DIR* d);

#ifdef __cplusplus
}
#endif

#endif
