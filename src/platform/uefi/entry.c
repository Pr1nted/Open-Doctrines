/* From the firmware's call to main() and back, for the UEFI port.
 *
 *   1. keep the system table, and stop the firmware's watchdog -- the UEFI
 *      boot manager arms it for five minutes and resets the machine when it
 *      fires, which would end any game longer than that
 *   2. the heap (syscalls.c): most of the largest free memory region
 *   3. the volume the image was loaded from, and its directory as the
 *      working directory, so data/ beside the .efi is found as on a desktop
 *   4. argv from the image's load options (UTF-16, as the shell or the boot
 *      entry passed them)
 *   5. the C and C++ constructors, then main() on a 16 MiB stack of its own
 *   6. exit() unwinds here (setjmp/longjmp), and the status goes back to the
 *      firmware -- which returns to the shell or the boot menu
 */
#include "efi.h"
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

EFI_HANDLE         od_efi_image;
EFI_SYSTEM_TABLE*  od_efi_st;
EFI_BOOT_SERVICES* od_efi_bs;

/* syscalls.c */
int  od_uefi_heap_init(void);
int  od_uefi_fs_init(EFI_LOADED_IMAGE_PROTOCOL* li);
void od_uefi_clock_init(void);
void od_uefi_console(const char* s);
void od_uefi_log_close(void);
int  od_uefi_utf16_to_utf8(const CHAR16* in, size_t n, char* out, size_t cap);

/* crt0.S */
int od_uefi_call_on_stack(int (*fn)(void*), void* arg, void* top);

extern void (*__preinit_array_start[])(void);
extern void (*__preinit_array_end[])(void);
extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

/* newlib's __libc_init_array and __libc_fini_array name these; the image's
 * constructors are run from the arrays above instead. */
void _init(void) {}
void _fini(void) {}

int main(int argc, char** argv);

static jmp_buf od_exit_jmp;
static int     od_exit_status;
static int     od_argc;
static char**  od_argv;

void _exit(int status)
{
    od_uefi_log_close();
    if (status != 0) {
        /* Say so where someone is looking: the firmware console, then the
         * serial port's copy of it, before the boot manager takes over. */
        static const CHAR16 msg[] = u"\r\nOpen Doctrines stopped with an error; see od.log.\r\n";
        od_efi_st->ConOut->OutputString(od_efi_st->ConOut, (CHAR16*)msg);
    }
    od_exit_status = status;
    longjmp(od_exit_jmp, 1);
}

static int od_run_main(void* unused)
{
    (void)unused;
    if (setjmp(od_exit_jmp) == 0) {
        for (void (**f)(void) = __preinit_array_start; f < __preinit_array_end; ++f) (*f)();
        for (void (**f)(void) = __init_array_start; f < __init_array_end; ++f) (*f)();
        exit(main(od_argc, od_argv));
    }
    return od_exit_status;
}

/* The load options, split on spaces. The shell passes the command line with
 * the image's own name first, which is argv[0] as everywhere else; a boot
 * entry with no options gets "OpenDoctrines". */
static void od_make_argv(EFI_LOADED_IMAGE_PROTOCOL* li)
{
    static char  buf[4096];
    static char* argv[64];
    int n = 0;
    size_t len = 0;
    if (li && li->LoadOptions && li->LoadOptionsSize >= 2)
        len = (size_t)od_uefi_utf16_to_utf8((const CHAR16*)li->LoadOptions,
                                            li->LoadOptionsSize / 2, buf, sizeof buf - 1);
    buf[len] = 0;
    char* p = buf;
    while (*p && n < 63) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        argv[n++] = p;
        while (*p && *p != ' ') ++p;
    }
    if (n == 0) argv[n++] = (char*)"OpenDoctrines";
    argv[n] = 0;
    od_argc = n;
    od_argv = argv;
}

EFIAPI EFI_STATUS od_uefi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE* st)
{
    od_efi_image = image;
    od_efi_st = st;
    od_efi_bs = st->BootServices;
    od_efi_bs->SetWatchdogTimer(0, 0, 0, 0);

    EFI_LOADED_IMAGE_PROTOCOL* li = 0;
    od_efi_bs->HandleProtocol(image, &EFI_LOADED_IMAGE_PROTOCOL_GUID, (void**)&li);

    od_uefi_clock_init();
    if (od_uefi_heap_init() != 0) {
        od_uefi_console("Open Doctrines: not enough free memory to start.\n");
        return EFI_OUT_OF_RESOURCES;
    }
    if (od_uefi_fs_init(li) != 0)
        od_uefi_console("Open Doctrines: the volume this was started from cannot be read; "
                        "no game data will be found.\n");
    od_make_argv(li);

    const size_t stack = 16u << 20;
    EFI_PHYSICAL_ADDRESS lo = 0;
    if (EFI_ERROR(od_efi_bs->AllocatePages(AllocateAnyPages, EfiLoaderData, stack / 4096, &lo))) {
        od_uefi_console("Open Doctrines: no memory for a stack.\n");
        return EFI_OUT_OF_RESOURCES;
    }
    int status = od_uefi_call_on_stack(od_run_main, 0, (void*)(uintptr_t)(lo + stack));
    return status == 0 ? EFI_SUCCESS : EFI_ERR(1);
}
