// operator new and delete for the Scratch build: small blocks from pages of
// one size class, everything else from malloc as before.
//
// uClibc-ng's malloc on a machine without an MMU keeps its free areas in one
// address-sorted list, and __heap_free walks it to find where a block goes
// back. Loading a world builds and drops JSON trees of hundreds of thousands
// of small nodes, the list grows long, and that walk was a fifth of the load.
//
// Here a block of 256 bytes or less comes from a 4 KB page holding blocks of
// one size, with the page's header at its start; freeing one is a push onto
// the page's list. Which pages are ours is a bitmap over physical memory (the
// machine has no MMU, so a pointer is a physical address). A page that
// empties goes back to a pool any size class can take it from, so memory
// freed by one kind of object is not stranded away from the others.
//
// The game runs one thread here (OD_NO_THREADS), so none of this locks.
#include <sys/mman.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

namespace {

#ifndef OD_SCRATCH_RAM_BASE
#define OD_SCRATCH_RAM_BASE 0x80000000u           // mini-rv32ima's RAM; a test moves it
#endif
inline uintptr_t ramBase() { return OD_SCRATCH_RAM_BASE; }
constexpr size_t kRamPages = (256u << 20) >> 12;  // generous: 256 MB of 4 KB pages
constexpr size_t kPage = 4096;
constexpr size_t kChunk = 64 * 1024;             // pages are taken from the kernel 16 at a time
constexpr size_t kMaxSmall = 256;

constexpr uint16_t kSizes[] = {8, 16, 24, 32, 48, 64, 80, 96, 128, 160, 192, 256};
constexpr int kClasses = sizeof(kSizes) / sizeof(kSizes[0]);

struct PageHdr {
    void* free;           // blocks given back, a list through their first word
    PageHdr* next;        // in its class's list of pages with room, or the pool
    PageHdr* prev;
    uint16_t used;
    uint16_t cap;
    uint16_t bump;        // blocks never handed out start here
    uint8_t cls;
    uint8_t listed;       // in its class's list of pages with room
};
constexpr size_t kHdr = 32;
static_assert(sizeof(PageHdr) <= kHdr, "page header");

uint32_t g_ours[kRamPages / 32];   // bit per page: one of ours
PageHdr* g_room[kClasses];         // per class, pages with a free block
PageHdr* g_pool;                   // empty pages, any class
bool g_noPages;                    // the kernel said no, or gave memory we cannot map

uint8_t g_classOf[kMaxSmall / 8 + 1];
bool g_classInit;

void initClasses() {
    int c = 0;
    for (size_t i = 0; i <= kMaxSmall / 8; ++i) {
        while (kSizes[c] < i * 8) ++c;
        g_classOf[i] = (uint8_t)c;
    }
    g_classInit = true;
}

bool ours(const void* p, size_t& page) {
    const uintptr_t a = (uintptr_t)p;
    if (a < ramBase()) return false;
    page = (a - ramBase()) >> 12;
    return page < kRamPages && (g_ours[page >> 5] >> (page & 31)) & 1;
}

bool refillPool() {
    if (g_noPages) return false;
    void* m = mmap(nullptr, kChunk, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) { g_noPages = true; return false; }
    const uintptr_t a = (uintptr_t)m;
    if ((a & (kPage - 1)) || a < ramBase() || ((a - ramBase()) >> 12) + kChunk / kPage > kRamPages) {
        munmap(m, kChunk);
        g_noPages = true;
        return false;
    }
    for (size_t i = 0; i < kChunk / kPage; ++i) {
        const size_t page = ((a - ramBase()) >> 12) + i;
        g_ours[page >> 5] |= 1u << (page & 31);
        auto* pg = reinterpret_cast<PageHdr*>(a + i * kPage);
        pg->next = g_pool;
        g_pool = pg;
    }
    return true;
}

void unlink(PageHdr* pg) {
    if (pg->prev) pg->prev->next = pg->next;
    else g_room[pg->cls] = pg->next;
    if (pg->next) pg->next->prev = pg->prev;
    pg->listed = 0;
}

void link(PageHdr* pg) {
    pg->prev = nullptr;
    pg->next = g_room[pg->cls];
    if (pg->next) pg->next->prev = pg;
    g_room[pg->cls] = pg;
    pg->listed = 1;
}

void* smallAlloc(size_t n) {
    if (!g_classInit) initClasses();
    const int cls = g_classOf[(n + 7) >> 3];
    PageHdr* pg = g_room[cls];
    if (!pg) {
        if (!g_pool && !refillPool()) return nullptr;
        pg = g_pool;
        g_pool = pg->next;
        pg->free = nullptr;
        pg->used = 0;
        pg->bump = 0;
        pg->cls = (uint8_t)cls;
        pg->cap = (uint16_t)((kPage - kHdr) / kSizes[cls]);
        link(pg);
    }
    void* b;
    if (pg->free) {
        b = pg->free;
        pg->free = *static_cast<void**>(b);
    } else {
        b = reinterpret_cast<char*>(pg) + kHdr + (size_t)pg->bump++ * kSizes[cls];
    }
    if (++pg->used == pg->cap) unlink(pg);
    return b;
}

void smallFree(void* p) {
    auto* pg = reinterpret_cast<PageHdr*>((uintptr_t)p & ~(uintptr_t)(kPage - 1));
    *static_cast<void**>(p) = pg->free;
    pg->free = p;
    if (!pg->listed) link(pg);
    if (--pg->used == 0) {
        unlink(pg);
        pg->next = g_pool;
        g_pool = pg;
    }
}

void* allocate(size_t n) {
    if (n == 0) n = 1;
    if (n <= kMaxSmall) {
        if (void* p = smallAlloc(n)) return p;
    }
    return std::malloc(n);
}

void release(void* p) {
    if (!p) return;
    size_t page;
    if (ours(p, page)) smallFree(p);
    else std::free(p);
}

void* allocateOrThrow(size_t n) {
    for (;;) {
        if (void* p = allocate(n)) return p;
        std::new_handler h = std::get_new_handler();
        if (!h) throw std::bad_alloc();
        h();
    }
}

}  // namespace

void* operator new(size_t n) { return allocateOrThrow(n); }
void* operator new[](size_t n) { return allocateOrThrow(n); }
void* operator new(size_t n, const std::nothrow_t&) noexcept { return allocate(n); }
void* operator new[](size_t n, const std::nothrow_t&) noexcept { return allocate(n); }
void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, size_t) noexcept { release(p); }
void operator delete[](void* p, size_t) noexcept { release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { release(p); }
