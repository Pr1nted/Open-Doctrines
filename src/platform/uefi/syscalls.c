/* newlib's system calls for the UEFI port, answered from boot services.
 *
 * FILES. The volume the image was loaded from (the EFI system partition, a
 * USB stick, QEMU's virtual FAT) through the simple file system protocol.
 * Paths are UTF-8 with '/' in, UTF-16 with '\' out; relative paths start at
 * the directory the .efi is in. FAT is case-insensitive and that is fine:
 * every name the game opens is its own.
 *
 * MEMORY. One arena, most of the largest free region in the memory map,
 * handed out by _sbrk. newlib's malloc wants a heap that grows in one
 * direction and never moves, which is exactly an arena.
 *
 * TIME. The CPU's time-stamp counter, calibrated against the firmware's
 * Stall() at start, from a wall-clock base read once from GetTime(). GetTime
 * alone ticks in whole seconds on most firmware, which no frame timer can use.
 *
 * CONSOLE. stdout and stderr go to od.log beside the .efi, and to the
 * firmware's text console until the game takes the screen (od_uefi_console_on
 * is cleared by rcore_uefi.c): text drawn over the framebuffer would corrupt it.
 */
#include "efi.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/types.h>
#include <unistd.h>
#include <dirent.h>
#include <utime.h>


int od_uefi_console_on = 1;

/* ── text ── */
int od_uefi_utf16_to_utf8(const CHAR16* in, size_t n, char* out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && in[i]; ++i) {
        uint32_t c = in[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && in[i + 1] >= 0xDC00 && in[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (in[++i] - 0xDC00);
        if (c < 0x80) { if (o + 1 > cap) break; out[o++] = (char)c; }
        else if (c < 0x800) { if (o + 2 > cap) break; out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { if (o + 3 > cap) break; out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
        else { if (o + 4 > cap) break; out[o++] = (char)(0xF0 | c >> 18); out[o++] = (char)(0x80 | ((c >> 12) & 63)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    return (int)o;
}

/* UTF-8 to UCS-2 (UEFI's file names are UCS-2; anything past the BMP
 * becomes '?'). Returns the number of units written, NUL not counted. */
static size_t od_utf8_to_ucs2(const char* s, size_t n, CHAR16* out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && s[i] && o + 1 < cap;) {
        unsigned char c = (unsigned char)s[i];
        uint32_t u; int len;
        if (c < 0x80) { u = c; len = 1; }
        else if ((c & 0xE0) == 0xC0) { u = c & 0x1F; len = 2; }
        else if ((c & 0xF0) == 0xE0) { u = c & 0x0F; len = 3; }
        else { u = c & 0x07; len = 4; }
        for (int k = 1; k < len; ++k) u = (u << 6) | ((unsigned char)s[i + k] & 0x3F);
        i += len;
        out[o++] = u < 0x10000 ? (CHAR16)u : (CHAR16)'?';
    }
    out[o] = 0;
    return o;
}

/* ── the console and the log ── */
static EFI_FILE_PROTOCOL* od_log;

void od_uefi_console(const char* s)
{
    if (!od_efi_st || !od_efi_st->ConOut) return;
    CHAR16 buf[260];
    size_t o = 0;
    for (; *s; ++s) {
        if (*s == '\n') buf[o++] = '\r';
        /* Bytes, not code points: the firmware's console font is ASCII. */
        buf[o++] = (unsigned char)*s < 0x80 ? (CHAR16)*s : (CHAR16)'?';
        if (o >= 256) { buf[o] = 0; od_efi_st->ConOut->OutputString(od_efi_st->ConOut, buf); o = 0; }
    }
    buf[o] = 0;
    if (o) od_efi_st->ConOut->OutputString(od_efi_st->ConOut, buf);
}

static void od_log_flush_due(void);
static void od_console_write(const char* p, size_t n)
{
    if (od_log) { UINTN len = n; od_log->Write(od_log, &len, p); od_log_flush_due(); }
    if (!od_uefi_console_on) return;
    char tmp[257];
    while (n) {
        size_t k = n < 256 ? n : 256;
        memcpy(tmp, p, k);
        tmp[k] = 0;
        od_uefi_console(tmp);
        p += k; n -= k;
    }
}

/* ── memory ── */
static char* od_heap;
static char* od_heap_end;
static char* od_brk;

int od_uefi_heap_init(void)
{
    /* The largest free region decides how much to ask for; the firmware still
     * needs some for itself (its drivers allocate as the game runs: file
     * buffers, the console), so 64 MiB of it is left alone. */
    UINTN size = 0, key = 0, dsize = 0;
    uint32_t dver = 0;
    od_efi_bs->GetMemoryMap(&size, 0, &key, &dsize, &dver);
    size += 8 * dsize;
    EFI_MEMORY_DESCRIPTOR* map = 0;
    uint64_t best = 0;
    if (!EFI_ERROR(od_efi_bs->AllocatePool(EfiLoaderData, size, (void**)&map)) &&
        !EFI_ERROR(od_efi_bs->GetMemoryMap(&size, map, &key, &dsize, &dver))) {
        for (UINTN off = 0; off + dsize <= size; off += dsize) {
            EFI_MEMORY_DESCRIPTOR* d = (EFI_MEMORY_DESCRIPTOR*)((char*)map + off);
            if (d->Type == EfiConventionalMemory && d->NumberOfPages > best) best = d->NumberOfPages;
        }
    }
    if (map) od_efi_bs->FreePool(map);
    uint64_t pages = best > 16384 ? best - 16384 : best / 2;
    if (pages > (8ULL << 30) / 4096) pages = (8ULL << 30) / 4096;
    for (; pages >= 4096; pages = pages * 3 / 4) {
        EFI_PHYSICAL_ADDRESS a = 0;
        if (!EFI_ERROR(od_efi_bs->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &a))) {
            od_heap = od_brk = (char*)(uintptr_t)a;
            od_heap_end = od_heap + pages * 4096;
            return 0;
        }
    }
    return -1;
}

void* sbrk(ptrdiff_t incr)
{
    if (od_brk + incr > od_heap_end || od_brk + incr < od_heap) { errno = ENOMEM; return (void*)-1; }
    char* old = od_brk;
    od_brk += incr;
    return old;
}

/* ── time ── */
static uint64_t od_tsc0, od_tsc_hz = 1000000000ULL;
static int64_t  od_epoch0;

static inline uint64_t od_rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* The FAT driver holds writes until a flush or a close, and a PC switched off
 * at the menu closes nothing: the log would be empty exactly when it is
 * wanted. So it is flushed when written to, at most once a second. */
static void od_log_flush_due(void)
{
    static uint64_t last;
    uint64_t now = od_rdtsc();
    if (now - last < od_tsc_hz) return;
    last = now;
    od_log->Flush(od_log);
}

/* At exit, after newlib has flushed stdout into it: the last second of the
 * log is otherwise still in the FAT driver when the image returns. */
void od_uefi_log_close(void)
{
    if (!od_log) return;
    od_log->Flush(od_log);
    od_log->Close(od_log);
    od_log = 0;
}

static int64_t od_days_from_civil(int y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

void od_uefi_clock_init(void)
{
    uint64_t a = od_rdtsc();
    od_efi_bs->Stall(50000);
    uint64_t b = od_rdtsc();
    if (b > a) od_tsc_hz = (b - a) * 20;
    od_tsc0 = od_rdtsc();
    EFI_TIME t;
    if (!EFI_ERROR(od_efi_st->RuntimeServices->GetTime(&t, 0))) {
        int64_t s = od_days_from_civil(t.Year, t.Month, t.Day) * 86400 + t.Hour * 3600 + t.Minute * 60 + t.Second;
        if (t.TimeZone != 2047) s += (int64_t)t.TimeZone * 60;  /* local = UTC - TimeZone */
        od_epoch0 = s;
    }
}

static uint64_t od_ns_since_start(void)
{
    uint64_t d = od_rdtsc() - od_tsc0;
    return (uint64_t)((__uint128_t)d * 1000000000ULL / od_tsc_hz);
}

int gettimeofday(struct timeval* tv, void* tz)
{
    (void)tz;
    uint64_t ns = od_ns_since_start();
    if (tv) { tv->tv_sec = od_epoch0 + (time_t)(ns / 1000000000ULL); tv->tv_usec = (suseconds_t)((ns / 1000) % 1000000); }
    return 0;
}

int clock_gettime(clockid_t id, struct timespec* ts)
{
    uint64_t ns = od_ns_since_start();
    if (id == CLOCK_REALTIME) { ts->tv_sec = od_epoch0 + (time_t)(ns / 1000000000ULL); ts->tv_nsec = (long)(ns % 1000000000ULL); }
    else { ts->tv_sec = (time_t)(ns / 1000000000ULL); ts->tv_nsec = (long)(ns % 1000000000ULL); }
    return 0;
}

clock_t times(struct tms* t)
{
    clock_t c = (clock_t)(od_ns_since_start() / (1000000000ULL / CLOCKS_PER_SEC));
    if (t) { t->tms_utime = c; t->tms_stime = 0; t->tms_cutime = 0; t->tms_cstime = 0; }
    return c;
}

int usleep(useconds_t us) { od_efi_bs->Stall(us); return 0; }
unsigned sleep(unsigned s) { od_efi_bs->Stall((UINTN)s * 1000000); return 0; }
int nanosleep(const struct timespec* rq, struct timespec* rm)
{
    if (rm) { rm->tv_sec = 0; rm->tv_nsec = 0; }
    od_efi_bs->Stall((UINTN)rq->tv_sec * 1000000 + (UINTN)rq->tv_nsec / 1000);
    return 0;
}

/* ── paths ── */
static EFI_FILE_PROTOCOL* od_root;
static char od_cwd[1024] = "/";   /* UTF-8, '/'-separated, always absolute */

/* Absolute, normalised, '/'-separated: "." and ".." resolved, no doubled
 * separators. */
static void od_abspath(const char* in, char* out, size_t cap)
{
    char tmp[2048];
    if (in[0] == '/' || in[0] == '\\') snprintf(tmp, sizeof tmp, "%s", in);
    else snprintf(tmp, sizeof tmp, "%s/%s", od_cwd, in);
    size_t o = 0;
    out[o++] = '/';
    const char* p = tmp;
    while (*p) {
        while (*p == '/' || *p == '\\') ++p;
        const char* s = p;
        while (*p && *p != '/' && *p != '\\') ++p;
        size_t n = (size_t)(p - s);
        if (n == 0 || (n == 1 && s[0] == '.')) continue;
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            while (o > 1 && out[o - 1] != '/') --o;
            if (o > 1) --o;
            continue;
        }
        if (o > 1 && o < cap - 1) out[o++] = '/';
        for (size_t k = 0; k < n && o < cap - 1; ++k) out[o++] = s[k];
    }
    out[o] = 0;
}

static void od_efipath(const char* path, CHAR16* out, size_t cap)
{
    char abs[2048];
    od_abspath(path, abs, sizeof abs);
    size_t n = od_utf8_to_ucs2(abs, strlen(abs), out, cap);
    for (size_t i = 0; i < n; ++i) if (out[i] == '/') out[i] = '\\';
}

static EFI_FILE_INFO* od_info(EFI_FILE_PROTOCOL* f)
{
    UINTN size = 0;
    EFI_FILE_INFO* info = 0;
    if (f->GetInfo(f, &EFI_FILE_INFO_GUID, &size, 0) != EFI_BUFFER_TOO_SMALL) return 0;
    info = (EFI_FILE_INFO*)malloc(size);
    if (info && EFI_ERROR(f->GetInfo(f, &EFI_FILE_INFO_GUID, &size, info))) { free(info); info = 0; }
    return info;
}

static int od_errno_of(EFI_STATUS s)
{
    switch (s) {
    case EFI_NOT_FOUND: return ENOENT;
    case EFI_ACCESS_DENIED:
    case EFI_WRITE_PROTECTED: return EACCES;
    case EFI_VOLUME_FULL: return ENOSPC;
    case EFI_OUT_OF_RESOURCES: return ENOMEM;
    case EFI_INVALID_PARAMETER: return EINVAL;
    default: return EIO;
    }
}

static EFI_STATUS od_open_raw(const char* path, uint64_t mode, uint64_t attr, EFI_FILE_PROTOCOL** f)
{
    if (!od_root) return EFI_NOT_FOUND;
    CHAR16 w[1024];
    od_efipath(path, w, 1024);
    if (w[0] == '\\' && w[1] == 0) {
        /* The root itself: Open(".") on the root handle. */
        static const CHAR16 dot[] = { '.', 0 };
        return od_root->Open(od_root, f, dot, mode & ~EFI_FILE_MODE_CREATE, 0);
    }
    return od_root->Open(od_root, f, w, mode, attr);
}

int od_uefi_fs_init(EFI_LOADED_IMAGE_PROTOCOL* li)
{
    if (!li) return -1;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* fs = 0;
    if (EFI_ERROR(od_efi_bs->HandleProtocol(li->DeviceHandle, &EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID, (void**)&fs)) || !fs)
        return -1;
    if (EFI_ERROR(fs->OpenVolume(fs, &od_root))) { od_root = 0; return -1; }

    /* The working directory is the image's own: the last file-path node of
     * the device path it was loaded by, minus its file name. */
    for (EFI_DEVICE_PATH* d = li->FilePath; d && d->Type != END_DEVICE_PATH;) {
        size_t len = (size_t)d->Length[0] | ((size_t)d->Length[1] << 8);
        if (len < 4) break;
        if (d->Type == MEDIA_DEVICE_PATH && d->SubType == MEDIA_FILEPATH_DP) {
            char p[1024];
            int n = od_uefi_utf16_to_utf8((const CHAR16*)((const char*)d + 4), (len - 4) / 2, p, sizeof p - 1);
            p[n] = 0;
            for (int i = 0; i < n; ++i) if (p[i] == '\\') p[i] = '/';
            char* slash = strrchr(p, '/');
            if (slash) { *slash = 0; od_abspath(p[0] ? p : "/", od_cwd, sizeof od_cwd); }
        }
        d = (EFI_DEVICE_PATH*)((char*)d + len);
    }

    EFI_FILE_PROTOCOL* f = 0;
    if (!EFI_ERROR(od_open_raw("od.log", EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0, &f))) {
        EFI_FILE_INFO* info = od_info(f);
        if (info) { info->FileSize = 0; f->SetInfo(f, &EFI_FILE_INFO_GUID, info->Size, info); free(info); }
        od_log = f;
    }
    return 0;
}

/* ── descriptors ── */
#define OD_MAX_FD 128
typedef struct { EFI_FILE_PROTOCOL* f; int flags; int used; } od_fd;
static od_fd od_fds[OD_MAX_FD];

static od_fd* od_get(int fd)
{
    if (fd < 3 || fd >= OD_MAX_FD || !od_fds[fd].used) { errno = EBADF; return 0; }
    return &od_fds[fd];
}

int open(const char* path, int flags, ...)
{
    int acc = flags & O_ACCMODE;
    uint64_t mode = EFI_FILE_MODE_READ;
    if (acc != O_RDONLY || (flags & (O_CREAT | O_TRUNC | O_APPEND))) mode |= EFI_FILE_MODE_WRITE;
    EFI_FILE_PROTOCOL* f = 0;
    EFI_STATUS s = od_open_raw(path, EFI_FILE_MODE_READ, 0, &f);
    if (!EFI_ERROR(s)) {
        if ((flags & O_CREAT) && (flags & O_EXCL)) { f->Close(f); errno = EEXIST; return -1; }
        if (mode & EFI_FILE_MODE_WRITE) {
            f->Close(f);
            s = od_open_raw(path, mode, 0, &f);
        }
    } else if (flags & O_CREAT) {
        s = od_open_raw(path, mode | EFI_FILE_MODE_CREATE, 0, &f);
    }
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    if (flags & O_TRUNC) {
        EFI_FILE_INFO* info = od_info(f);
        if (info) { info->FileSize = 0; f->SetInfo(f, &EFI_FILE_INFO_GUID, info->Size, info); free(info); }
    }
    for (int fd = 3; fd < OD_MAX_FD; ++fd)
        if (!od_fds[fd].used) { od_fds[fd].f = f; od_fds[fd].flags = flags; od_fds[fd].used = 1; return fd; }
    f->Close(f);
    errno = EMFILE;
    return -1;
}

int close(int fd)
{
    if (fd >= 0 && fd < 3) return 0;
    od_fd* d = od_get(fd);
    if (!d) return -1;
    d->f->Close(d->f);
    d->used = 0;
    return 0;
}

_READ_WRITE_RETURN_TYPE read(int fd, void* buf, size_t n)
{
    if (fd == 0) return 0;
    od_fd* d = od_get(fd);
    if (!d) return -1;
    UINTN len = n;
    EFI_STATUS s = d->f->Read(d->f, &len, buf);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    return (int)len;
}

_READ_WRITE_RETURN_TYPE write(int fd, const void* buf, size_t n)
{
    if (fd == 1 || fd == 2) { od_console_write((const char*)buf, n); return (int)n; }
    od_fd* d = od_get(fd);
    if (!d) return -1;
    if (d->flags & O_APPEND) d->f->SetPosition(d->f, 0xFFFFFFFFFFFFFFFFULL);
    UINTN len = n;
    EFI_STATUS s = d->f->Write(d->f, &len, buf);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    return (int)len;
}

off_t lseek(int fd, off_t off, int whence)
{
    od_fd* d = od_get(fd);
    if (!d) return -1;
    uint64_t base = 0;
    if (whence == SEEK_CUR) d->f->GetPosition(d->f, &base);
    else if (whence == SEEK_END) {
        EFI_FILE_INFO* info = od_info(d->f);
        if (!info) { errno = EIO; return -1; }
        base = info->FileSize;
        free(info);
    }
    int64_t pos = (int64_t)base + off;
    if (pos < 0) { errno = EINVAL; return -1; }
    if (EFI_ERROR(d->f->SetPosition(d->f, (uint64_t)pos))) { errno = EINVAL; return -1; }
    return (off_t)pos;
}

static time_t od_time_of(const EFI_TIME* t)
{
    if (!t->Year) return 0;
    return (time_t)(od_days_from_civil(t->Year, t->Month, t->Day) * 86400 + t->Hour * 3600 + t->Minute * 60 + t->Second);
}

static void od_fill_stat(const EFI_FILE_INFO* info, struct stat* st)
{
    memset(st, 0, sizeof *st);
    st->st_mode = (info->Attribute & EFI_FILE_DIRECTORY) ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    st->st_size = (off_t)info->FileSize;
    st->st_nlink = 1;
    st->st_blksize = 4096;
    st->st_blocks = (blkcnt_t)((info->PhysicalSize + 511) / 512);
    st->st_mtime = od_time_of(&info->ModificationTime);
    st->st_atime = od_time_of(&info->LastAccessTime);
    st->st_ctime = od_time_of(&info->CreateTime);
}

int fstat(int fd, struct stat* st)
{
    if (fd >= 0 && fd < 3) { memset(st, 0, sizeof *st); st->st_mode = S_IFCHR; return 0; }
    od_fd* d = od_get(fd);
    if (!d) return -1;
    EFI_FILE_INFO* info = od_info(d->f);
    if (!info) { errno = EIO; return -1; }
    od_fill_stat(info, st);
    free(info);
    return 0;
}

int stat(const char* path, struct stat* st)
{
    EFI_FILE_PROTOCOL* f = 0;
    EFI_STATUS s = od_open_raw(path, EFI_FILE_MODE_READ, 0, &f);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    EFI_FILE_INFO* info = od_info(f);
    f->Close(f);
    if (!info) { errno = EIO; return -1; }
    od_fill_stat(info, st);
    free(info);
    return 0;
}
int lstat(const char* path, struct stat* st) { return stat(path, st); }

int access(const char* path, int mode)
{
    (void)mode;
    struct stat st;
    return stat(path, &st);
}

int isatty(int fd) { return fd >= 0 && fd < 3; }

int unlink(const char* path)
{
    EFI_FILE_PROTOCOL* f = 0;
    EFI_STATUS s = od_open_raw(path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0, &f);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    /* Delete closes the handle whether or not it succeeds. */
    if (EFI_ERROR(f->Delete(f))) { errno = EACCES; return -1; }
    return 0;
}
int rmdir(const char* path) { return unlink(path); }

int mkdir(const char* path, mode_t m)
{
    (void)m;
    EFI_FILE_PROTOCOL* f = 0;
    if (!EFI_ERROR(od_open_raw(path, EFI_FILE_MODE_READ, 0, &f))) { f->Close(f); errno = EEXIST; return -1; }
    EFI_STATUS s = od_open_raw(path, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY, &f);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    f->Close(f);
    return 0;
}

/* SetInfo with a new name. A name that starts with '\' is a path from the
 * volume root, which EDK2's FAT driver takes as a move -- the case a save
 * written to a temporary file and renamed over the real one needs. POSIX
 * rename replaces an existing target, UEFI refuses, so the target goes first. */
int rename(const char* from, const char* to)
{
    EFI_FILE_PROTOCOL* f = 0;
    EFI_STATUS s = od_open_raw(from, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0, &f);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    EFI_FILE_INFO* info = od_info(f);
    if (!info) { f->Close(f); errno = EIO; return -1; }
    struct stat st;
    if (stat(to, &st) == 0 && !S_ISDIR(st.st_mode)) unlink(to);
    CHAR16 w[1024];
    od_efipath(to, w, 1024);
    size_t wl = 0;
    while (w[wl]) ++wl;
    size_t sz = offsetof(EFI_FILE_INFO, FileName) + (wl + 1) * sizeof(CHAR16);
    EFI_FILE_INFO* ni = (EFI_FILE_INFO*)malloc(sz);
    if (!ni) { free(info); f->Close(f); errno = ENOMEM; return -1; }
    memcpy(ni, info, offsetof(EFI_FILE_INFO, FileName));
    ni->Size = sz;
    memcpy(ni->FileName, w, (wl + 1) * sizeof(CHAR16));
    s = f->SetInfo(f, &EFI_FILE_INFO_GUID, sz, ni);
    free(ni);
    free(info);
    f->Close(f);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    return 0;
}

int ftruncate(int fd, off_t len)
{
    od_fd* d = od_get(fd);
    if (!d) return -1;
    EFI_FILE_INFO* info = od_info(d->f);
    if (!info) { errno = EIO; return -1; }
    info->FileSize = (uint64_t)len;
    EFI_STATUS s = d->f->SetInfo(d->f, &EFI_FILE_INFO_GUID, info->Size, info);
    free(info);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return -1; }
    return 0;
}

int fsync(int fd)
{
    od_fd* d = od_get(fd);
    if (!d) return -1;
    d->f->Flush(d->f);
    return 0;
}

char* getcwd(char* buf, size_t size)
{
    size_t n = strlen(od_cwd);
    if (!buf) { buf = (char*)malloc(size ? size : n + 1); if (!buf) { errno = ENOMEM; return 0; } if (!size) size = n + 1; }
    if (n + 1 > size) { errno = ERANGE; return 0; }
    memcpy(buf, od_cwd, n + 1);
    return buf;
}

int chdir(const char* path)
{
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (!S_ISDIR(st.st_mode)) { errno = ENOTDIR; return -1; }
    char abs[1024];
    od_abspath(path, abs, sizeof abs);
    strcpy(od_cwd, abs);
    return 0;
}

char* realpath(const char* path, char* resolved)
{
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    char abs[1024];
    od_abspath(path, abs, sizeof abs);
    if (!resolved) return strdup(abs);
    strcpy(resolved, abs);
    return resolved;
}

/* ── directories ── */
struct od_uefi_dir { EFI_FILE_PROTOCOL* f; struct dirent ent; };

DIR* opendir(const char* path)
{
    EFI_FILE_PROTOCOL* f = 0;
    EFI_STATUS s = od_open_raw(path, EFI_FILE_MODE_READ, 0, &f);
    if (EFI_ERROR(s)) { errno = od_errno_of(s); return 0; }
    EFI_FILE_INFO* info = od_info(f);
    int isdir = info && (info->Attribute & EFI_FILE_DIRECTORY);
    free(info);
    if (!isdir) { f->Close(f); errno = ENOTDIR; return 0; }
    DIR* d = (DIR*)calloc(1, sizeof *d);
    if (!d) { f->Close(f); errno = ENOMEM; return 0; }
    d->f = f;
    return d;
}

struct dirent* readdir(DIR* d)
{
    for (;;) {
        union { EFI_FILE_INFO info; char raw[1024]; } u;
        UINTN len = sizeof u;
        if (EFI_ERROR(d->f->Read(d->f, &len, &u)) || len == 0) return 0;
        int n = od_uefi_utf16_to_utf8(u.info.FileName, (sizeof u - offsetof(EFI_FILE_INFO, FileName)) / 2,
                                      d->ent.d_name, sizeof d->ent.d_name - 1);
        d->ent.d_name[n] = 0;
        d->ent.d_type = (u.info.Attribute & EFI_FILE_DIRECTORY) ? DT_DIR : DT_REG;
        d->ent.d_ino = 1;
        return &d->ent;
    }
}

int closedir(DIR* d)
{
    if (!d) return -1;
    d->f->Close(d->f);
    free(d);
    return 0;
}

/* newlib built without system calls of its own (tools/uefi/build_toolchain.sh)
 * calls them by their POSIX names -- read, not _read -- so that is what the
 * definitions above are called. */

/* ── processes: there is one ── */
pid_t getpid(void) { return 1; }
int  kill(pid_t pid, int sig) { (void)pid; (void)sig; errno = ENOSYS; return -1; }
pid_t fork(void) { errno = ENOSYS; return -1; }
int  execve(const char* p, char* const a[], char* const e[]) { (void)p; (void)a; (void)e; errno = ENOSYS; return -1; }
pid_t wait(int* s) { (void)s; errno = ECHILD; return -1; }
int  link(const char* a, const char* b) { (void)a; (void)b; errno = EMLINK; return -1; }
long sysconf(int name) { (void)name; return -1; }
/* What libstdc++'s <filesystem> and <random> link against. FAT has no links
 * and no permission bits: those calls succeed doing nothing, or fail as POSIX
 * says a file system without the feature fails. */
int truncate(const char* path, off_t len)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    int r = ftruncate(fd, len);
    close(fd);
    return r;
}
/* Descriptor flags: there is no exec to close on, and every read and write
 * already returns at once, so F_SETFD and O_NONBLOCK are accepted and kept
 * nowhere. */
int fcntl(int fd, int cmd, ...)
{
    if (fd < 0 || (fd >= 3 && !od_get(fd))) { errno = EBADF; return -1; }
    switch (cmd) {
    case F_GETFD: case F_SETFD: case F_SETFL: return 0;
    case F_GETFL: return fd >= 3 ? od_fds[fd].flags : O_RDWR;
    default: errno = EINVAL; return -1;
    }
}
int chmod(const char* path, mode_t m) { (void)m; return access(path, 0); }
int fchmod(int fd, mode_t m) { (void)m; return od_get(fd) ? 0 : -1; }
int fchmodat(int dirfd, const char* path, mode_t m, int flag) { (void)dirfd; (void)m; (void)flag; return access(path, 0); }
int unlinkat(int dirfd, const char* path, int flag) { (void)dirfd; (void)flag; return unlink(path); }
int symlink(const char* a, const char* b) { (void)a; (void)b; errno = EPERM; return -1; }
ssize_t readlink(const char* p, char* buf, size_t n) { (void)p; (void)buf; (void)n; errno = EINVAL; return -1; }

/* RDRAND where the CPU has it (every x86-64 since 2012 and QEMU's default
 * models), mixed with the time-stamp counter either way. */
int getentropy(void* buf, size_t n)
{
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    const int rdrand = (c >> 30) & 1;
    unsigned char* p = (unsigned char*)buf;
    uint64_t x = od_rdtsc() * 0x9E3779B97F4A7C15ULL;
    for (size_t i = 0; i < n; i += 8) {
        uint64_t r = 0;
        if (rdrand) {
            unsigned char ok = 0;
            for (int t = 0; t < 10 && !ok; ++t) __asm__ volatile("rdrand %0; setc %1" : "=r"(r), "=qm"(ok));
        }
        x ^= od_rdtsc(); x ^= x >> 33; x *= 0xFF51AFD7ED558CCDULL; x ^= x >> 33;
        r ^= x;
        for (size_t k = 0; k < 8 && i + k < n; ++k) p[i + k] = (unsigned char)(r >> (8 * k));
    }
    return 0;
}

/* FAT keeps a modification time, but nothing here reads it back: the game's
 * own files carry their dates inside them. Succeeds when the file exists. */
int utime(const char* path, const struct utimbuf* times)
{
    (void)times;
    return access(path, 0);
}

long pathconf(const char* p, int name) { (void)p; (void)name; return 1024; }
long fpathconf(int fd, int name) { (void)fd; (void)name; return 1024; }

/* newlib's reentrant wrappers (_close_r and the rest) zero a global errno,
 * call the system call, and copy the global into the caller's errno if it
 * became non-zero. These calls set the caller's errno themselves -- libstdc++
 * calls stat() and open() directly, past any wrapper, and reads errno after --
 * so the global only has to exist, and stays zero. */
#undef errno
int errno;
