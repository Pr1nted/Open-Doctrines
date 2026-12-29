/* UEFI: the memory protection constants, for the DOS stand-in of the same
 * name, which adds mmap() and friends that always fail. */
#pragma once
#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4
