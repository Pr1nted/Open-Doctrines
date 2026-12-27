/* mod.c -- a Malbolge interpreter as an OpenDoctrines mod.
 *
 * At load it runs hello.mal (embedded by build.sh as program.h) and writes
 * every line the program prints to the game log. hello.mal prints
 * "Hello from Malbolge!" and halts. It was written by make_hello.py, because
 * nobody writes Malbolge by hand; see README.md.
 *
 * The interpreter follows the reference one (Ben Olmstead, 1998): whitespace
 * skipped on load, memory past the program filled with the crazy operation,
 * the encryption step after every instruction -- including its quirk of
 * encrypting a jump's TARGET -- and EOF read as 59048. Two deliberate
 * differences, both about stopping: memory past the program is filled only as
 * far as anything reads it (the same values, computed later), and a run stops
 * after a million steps, or on a cell that is not an instruction, where the
 * reference interpreter would spin forever.
 */
#include "gearbox.h"
#include "program.h"   /* static const char kProgram[]; static const unsigned kProgramLen; */

#define MEM 59049
#define MAX_STEPS 1000000

static const char xlat1[] =
    "+b(29e*j1VMEKLyC})8&m#~W>qxdRp0wkrUo[D7,XTcA\"lI.v%{gJh4G\\-=O@5`_3i<?Z';FNQuY]szf$!BS/|t:Pn6^Ha";
static const char xlat2[] =
    "5z]&gqtyfr$(we4{WP)H-Zn,[%\\3dL+Q;>U!pJS72FhOA1CB6v^=I_0/8|jsb9m<.TVac`uY*MK'X~xDl}REokN:#?G\"i@";

/* T[trit of d][trit of a] */
static const unsigned char T[3][3] = {{1, 0, 0}, {1, 0, 2}, {2, 2, 1}};

static unsigned short mem[MEM];
static unsigned filled;

static unsigned crazy(unsigned a, unsigned d) {
    unsigned r = 0, p = 1;
    for (int i = 0; i < 10; i++, p *= 3) r += T[d / p % 3][a / p % 3] * p;
    return r;
}

static void fill_to(unsigned k) {
    while (filled <= k && filled < MEM) {
        mem[filled] = (unsigned short)crazy(mem[filled - 1], mem[filled - 2]);
        filled++;
    }
}

static char line[512];
static unsigned linelen;

static void flush(void) {
    if (linelen) gearbox_log(GEARBOX_LOG_INFO, line, linelen);
    linelen = 0;
}

static void put(unsigned char b) {
    if (b == '\n') { flush(); return; }
    if (linelen < sizeof line) line[linelen++] = (char)b;
}

static int is_space(char ch) {
    return ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t' || ch == '\v' || ch == '\f';
}

static int is_op(char op) {
    const char *ops = "ji*p</vo";
    for (; *ops; ops++) if (*ops == op) return 1;
    return 0;
}

GEARBOX_EXPORT("mod_load")
int32_t mod_load(void) {
    unsigned n = 0;
    for (unsigned i = 0; i < kProgramLen; i++) {
        char ch = kProgram[i];
        if (is_space(ch)) continue;
        unsigned x = (unsigned char)ch;
        if (x < 33 || x > 126 || !is_op(xlat1[(x - 33 + n) % 94])) {
            static const char bad[] = "malbolge-hello: hello.mal is not a valid program";
            gearbox_log(GEARBOX_LOG_ERROR, bad, sizeof bad - 1);
            return 1;
        }
        mem[n++] = (unsigned short)x;
    }
    if (n < 2) return 1;   /* the fill needs two cells to start from */
    filled = n;

    unsigned a = 0, c = 0, d = 0;
    for (unsigned step = 0; step < MAX_STEPS; step++) {
        fill_to(c > d ? c : d);
        unsigned x = mem[c];
        if (x < 33 || x > 126) break;
        switch (xlat1[(x - 33 + c) % 94]) {
        case 'j': d = mem[d]; break;
        case 'i': c = mem[d]; break;
        case '*': a = mem[d] = (unsigned short)(mem[d] / 3 + mem[d] % 3 * 19683); break;
        case 'p': a = mem[d] = (unsigned short)crazy(a, mem[d]); break;
        case '<': put((unsigned char)(a % 256)); break;
        case '/': a = 59048; break;
        case 'v': flush(); return 0;
        default: break;
        }
        fill_to(c);
        if (mem[c] < 33 || mem[c] > 126) break;
        mem[c] = (unsigned short)xlat2[mem[c] - 33];
        c = c == MEM - 1 ? 0 : c + 1;
        d = d == MEM - 1 ? 0 : d + 1;
    }
    flush();
    return 0;
}
