#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

/**
 * Where a model's bytes are read from: memory, or a stream that never holds
 * the whole of it (modelblob::Stream). read() fills exactly n bytes or fails.
 *
 * Streaming is for machines where a model-sized buffer does not exist. With no
 * MMU (Linux on Scratch) every allocation is physically contiguous, and the
 * two 9 MB buffers unpacking used to need were never going to be free at once
 * in 64 MB, or at all.
 */
struct ByteSource {
    virtual ~ByteSource() = default;
    virtual bool read(void* dst, size_t n) = 0;
};

struct MemSource : ByteSource {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;
    MemSource(const uint8_t* d, size_t n) : data(d), size(n) {}
    bool read(void* dst, size_t n) override {
        if (n > size - pos) return false;
        if (n) memcpy(dst, data + pos, n);
        pos += n;
        return true;
    }
};

/** The next `left` bytes of another source, and no more. drain() reads past
 *  whatever the reader did not take, so the outer source stays in step. */
struct LimitedSource : ByteSource {
    ByteSource& in;
    size_t left;
    LimitedSource(ByteSource& src, size_t n) : in(src), left(n) {}
    bool read(void* dst, size_t n) override {
        if (n > left) return false;
        left -= n;
        return in.read(dst, n);
    }
    bool drain() {
        uint8_t b[256];
        while (left) {
            const size_t k = left < sizeof b ? left : sizeof b;
            if (!in.read(b, k)) return false;
            left -= k;
        }
        return true;
    }
};

/** A few bytes already read (a header someone peeked at), then the rest. */
struct PrefixSource : ByteSource {
    const uint8_t* head;
    size_t headLen;
    size_t headPos = 0;
    ByteSource& rest;
    PrefixSource(const uint8_t* h, size_t n, ByteSource& r) : head(h), headLen(n), rest(r) {}
    bool read(void* dst, size_t n) override {
        uint8_t* d = static_cast<uint8_t*>(dst);
        const size_t fromHead = headLen - headPos < n ? headLen - headPos : n;
        if (fromHead) { memcpy(d, head + headPos, fromHead); headPos += fromHead; }
        return fromHead == n || rest.read(d + fromHead, n - fromHead);
    }
};
