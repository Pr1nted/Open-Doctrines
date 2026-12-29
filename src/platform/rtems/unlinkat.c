/* RTEMS: unlinkat(), which libstdc++'s std::filesystem::remove_all calls and
 * RTEMS 6 does not provide.
 *
 * remove_all opens each directory with opendir() and removes its entries
 * relative to dirfd() of it. RTEMS cannot turn a descriptor back into a path,
 * so opendir and closedir are wrapped (-Wl,--wrap, see OD_RTEMS in
 * CMakeLists.txt) to remember the path each open directory was opened by.
 * A path relative to any other descriptor fails with ENOTSUP, as RTEMS's own
 * utimensat() does. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define OD_DIRS 64
static struct { int fd; char path[PATH_MAX]; } od_dirs[OD_DIRS];
static int od_dirs_init;

DIR* __real_opendir(const char* name);
int __real_closedir(DIR* d);

DIR* __wrap_opendir(const char* name)
{
    if (!od_dirs_init) {
        for (int i = 0; i < OD_DIRS; ++i) od_dirs[i].fd = -1;
        od_dirs_init = 1;
    }
    DIR* d = __real_opendir(name);
    if (d && strlen(name) < PATH_MAX) {
        for (int i = 0; i < OD_DIRS; ++i) {
            if (od_dirs[i].fd < 0) {
                od_dirs[i].fd = dirfd(d);
                strcpy(od_dirs[i].path, name);
                break;
            }
        }
    }
    return d;
}

int __wrap_closedir(DIR* d)
{
    if (d && od_dirs_init) {
        const int fd = dirfd(d);
        for (int i = 0; i < OD_DIRS; ++i)
            if (od_dirs[i].fd == fd) od_dirs[i].fd = -1;
    }
    return __real_closedir(d);
}

int unlinkat(int dirfd, const char* path, int flags)
{
    char full[PATH_MAX];
    const char* target = path;
    if (path[0] != '/' && dirfd != AT_FDCWD) {
        const char* base = 0;
        for (int i = 0; od_dirs_init && i < OD_DIRS; ++i)
            if (od_dirs[i].fd == dirfd) base = od_dirs[i].path;
        if (!base) { errno = ENOTSUP; return -1; }
        if (snprintf(full, sizeof full, "%s/%s", base, path) >= (int)sizeof full) {
            errno = ENAMETOOLONG;
            return -1;
        }
        target = full;
    }
    return (flags & AT_REMOVEDIR) ? rmdir(target) : unlink(target);
}
