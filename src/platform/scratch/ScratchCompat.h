/* Linux on Scratch (OD_SCRATCH): what uClibc leaves out on a machine with no
 * MMU, forced into every file of the server.
 *
 * fork() needs an MMU to copy the address space, so this uClibc does not
 * declare it. Its callers start curl or a tunnel helper, neither of which
 * exists here; they all handle fork failing. */
#pragma once
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>
static inline pid_t fork(void) { errno = ENOSYS; return -1; }
