/* RTEMS: the application's configuration and its first thread.
 *
 * RTEMS links the application and the operating system into one image, and
 * there is no shell to start it from or disk to read it from. So this file is
 * both: it tells RTEMS what the game needs (confdefs.h, below), and in the
 * one thread RTEMS starts, it unpacks the game's data -- linked into the image
 * as a tar archive, src/platform/rtems/data.S -- into the in-memory file
 * system and calls the headless server's main() as a command line would.
 *
 * What it runs is chosen at build time (OD_RTEMS_ARGS, a CMake cache entry):
 * by default the self-play smoke test, three turns of 1939. See OD_RTEMS in
 * CMakeLists.txt.
 */
#include <rtems.h>
#include <rtems/imfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef OD_RTEMS_ARGS
#define OD_RTEMS_ARGS "--simulate data/STDmaps/1939.odmap 3 RtemsCheck"
#endif

extern const unsigned char od_rtems_data[];
extern const unsigned char od_rtems_data_end[];
extern int main(int argc, char** argv);

static void* POSIX_Init(void* unused)
{
    (void)unused;
    const size_t size = (size_t)(od_rtems_data_end - od_rtems_data);
    printf("OpenDoctrines on RTEMS %s: %zu bytes of data\n", rtems_version(), size);
    if (mkdir("/od", 0755) != 0 || rtems_tarfs_load("/od", od_rtems_data, size) != 0) {
        printf("OpenDoctrines: the data archive did not unpack\n");
        exit(1);
    }
    chdir("/od");

    /* Split the arguments at spaces, as a shell would for words with none in
     * them; argv[0] is the program's name. */
    static char line[] = OD_RTEMS_ARGS;
    static char* argv[32];
    int argc = 0;
    argv[argc++] = (char*)"OpenDoctrinesServer";
    for (char* p = line; *p && argc < 31;) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') ++p;
    }
    argv[argc] = 0;
    const int status = main(argc, argv);
    printf("OpenDoctrines: exit %d\n", status);
    exit(status);
}

/* ── What the game asks of RTEMS ── */
#define CONFIGURE_APPLICATION_NEEDS_CLOCK_DRIVER
#define CONFIGURE_APPLICATION_NEEDS_CONSOLE_DRIVER

/* Threads, mutexes, files and the rest as the game makes them, out of one
 * pool: the workspace and the heap share all of RAM. */
#define CONFIGURE_UNLIMITED_OBJECTS
#define CONFIGURE_UNIFIED_WORK_AREAS
#define CONFIGURE_MAXIMUM_FILE_DESCRIPTORS 256

/* The game's threads were sized for a desktop: the AI's searches recurse,
 * and a C++ exception unwinding through them wants room. */
#define CONFIGURE_MINIMUM_TASK_STACK_SIZE        (256 * 1024)
#define CONFIGURE_MINIMUM_POSIX_THREAD_STACK_SIZE (2 * 1024 * 1024)
#define CONFIGURE_POSIX_INIT_THREAD_TABLE
#define CONFIGURE_POSIX_INIT_THREAD_STACK_SIZE   (32 * 1024 * 1024)

/* A millisecond tick: the game's clocks and sleeps are in milliseconds. */
#define CONFIGURE_MICROSECONDS_PER_TICK 1000

/* In-memory files of up to 128 MiB, which saves and the map need. */
#define CONFIGURE_IMFS_MEMFILE_BYTES_PER_BLOCK 512

#define CONFIGURE_INIT
#include <rtems/confdefs.h>
