/* odget: download a file from inside "Linux on Scratch", through the browser.
 *
 *   odget <url> <file>
 *
 * The emulated machine has no network card. What it has is a browser around
 * it, and no MMU: a program's addresses are physical ones, and the emulator's
 * RAM is a Scratch list the TurboWarp extension tools/scratch/odnet.js can
 * write. So the two meet in a mailbox, in the 15 KB at the top of RAM that the
 * device tree leaves out of the kernel's memory (0x83FFC000; the device tree
 * itself sits at 0x83FFFB40):
 *
 *   odget      writes the URL, state REQUEST
 *   extension  fetches it, writes its size, state SIZED (or FAILED + message)
 *   odget      writes a buffer's address and capacity and the offset it
 *              wants, state BUFFER
 *   extension  copies up to capacity bytes from that offset into the buffer,
 *              writes how many, state CHUNK
 *   odget      appends them to <file>; BUFFER again until it has them all,
 *              then IDLE
 *
 * In pieces, so a download needs half a megabyte of memory and not its own
 * size: with no MMU every buffer is physically contiguous, and the server's
 * own allocation when it starts is the large block this would otherwise take.
 *
 * Every field is little-endian, as the machine is. A sequence number lets the
 * extension tell a new request from the one it just finished.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>

#define MBOX_ADDR 0x83FFC000u
#define MAGIC     0x424D444Fu   /* "ODMB" */

enum { IDLE = 0, REQUEST = 1, SIZED = 2, BUFFER = 3, CHUNK = 5, FAILED = 8 };
#define PIECE (512u * 1024u)

struct mailbox {
    uint32_t magic;
    uint32_t state;
    uint32_t seq;
    uint32_t size;       /* bytes, set by the extension */
    uint32_t buffer;     /* physical address, set by odget */
    uint32_t received;   /* bytes copied so far, for progress */
    uint32_t offset;     /* where the next piece starts, set by odget */
    uint32_t capacity;   /* the buffer's size, set by odget */
    uint32_t length;     /* bytes in this piece, set by the extension */
    uint32_t reserved[7];
    char url[1024];      /* NUL-terminated */
    char message[1024];  /* the extension's error, NUL-terminated */
};

static volatile struct mailbox* const box = (volatile struct mailbox*)MBOX_ADDR;

static uint32_t wait_while(uint32_t state, int quiet)
{
    unsigned ticks = 0;
    uint32_t s;
    while ((s = box->state) == state) {
        usleep(20000);
        if (!quiet && ++ticks % 50 == 0 && box->size) {
            fprintf(stderr, "\rodget: %u / %u bytes", (unsigned)box->received, (unsigned)box->size);
        }
        if (ticks == 3000 && state == REQUEST) {
            fprintf(stderr, "odget: nothing answered in a minute -- is the project's OD Network "
                            "extension loaded and connected?\n");
        }
    }
    return s;
}

int main(int argc, char** argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: odget <url> <file>\n");
        return 2;
    }
    size_t n = strlen(argv[1]);
    if (n >= sizeof box->url) {
        fprintf(stderr, "odget: URL too long\n");
        return 2;
    }

    box->state = IDLE;
    box->size = 0;
    box->received = 0;
    box->buffer = 0;
    box->message[0] = 0;
    for (size_t i = 0; i <= n; ++i) box->url[i] = argv[1][i];
    box->seq = box->seq + 1;
    box->magic = MAGIC;
    box->state = REQUEST;

    uint32_t s = wait_while(REQUEST, 1);
    if (s == FAILED) {
        char msg[sizeof box->message];
        for (size_t i = 0; i < sizeof msg; ++i) msg[i] = box->message[i];
        msg[sizeof msg - 1] = 0;
        fprintf(stderr, "odget: %s\n", msg);
        box->state = IDLE;
        return 1;
    }
    if (s != SIZED) {
        fprintf(stderr, "odget: unexpected mailbox state %u\n", (unsigned)s);
        return 1;
    }

    uint32_t size = box->size;
    uint32_t cap = size < PIECE ? (size ? size : 1) : PIECE;
    unsigned char* buf = malloc(cap);
    int fd = buf ? open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0755) : -1;
    if (fd < 0) {
        if (buf) perror(argv[2]);
        else fprintf(stderr, "odget: no memory for a %u byte buffer\n", (unsigned)cap);
        box->state = IDLE;
        free(buf);
        return 1;
    }
    box->buffer = (uint32_t)(uintptr_t)buf;
    box->capacity = cap;
    int ok = 1;
    uint32_t got = 0;
    while (ok && got < size) {
        box->offset = got;
        box->length = 0;
        box->state = BUFFER;
        s = wait_while(BUFFER, 0);
        uint32_t len = box->length;
        if (s != CHUNK || len == 0 || len > cap || len > size - got) {
            fprintf(stderr, "\nodget: the transfer stopped (state %u)\n", (unsigned)s);
            ok = 0;
            break;
        }
        for (uint32_t done = 0; ok && done < len;) {
            ssize_t w = write(fd, buf + done, len - done);
            if (w <= 0) { perror(argv[2]); ok = 0; } else done += (uint32_t)w;
        }
        got += len;
    }
    if (close(fd) != 0 && ok) { perror(argv[2]); ok = 0; }
    free(buf);
    box->state = IDLE;
    if (!ok) { unlink(argv[2]); return 1; }
    fprintf(stderr, "\rodget: %u bytes          \n", (unsigned)size);
    return 0;
}
