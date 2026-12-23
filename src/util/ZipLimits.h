#pragma once
// One way to take an entry out of a zip, with a ceiling on what it may claim.
//
// miniz's mz_zip_reader_extract_to_heap allocates whatever size the entry's
// header declares and only then inflates into it. Maps, saves, menu themes and
// backups are all zips, and all of them are files people share, so a few-KB
// archive declaring gigabytes was enough to exhaust memory -- the web build
// first, which has a fixed heap. Every reader in the game goes through this
// instead, so the ceiling cannot be forgotten at the next call site. (Mod
// packages have their own, stricter limits in ModPackage.cpp.)
//
// The default leaves room: the shipped world map is about 3 MB unpacked, and
// the largest save entries are tens of megabytes.

#include "miniz.h"

#include <cstddef>
#include <cstdint>

inline constexpr uint64_t kOdZipEntryMax = 512ull << 20;

/** mz_zip_reader_extract_to_heap, refused (nullptr, size 0) past `maxBytes`. */
inline void* odZipExtract(mz_zip_archive* zip, mz_uint index, size_t* outSize,
                          uint64_t maxBytes = kOdZipEntryMax) {
    if (outSize) *outSize = 0;
    mz_zip_archive_file_stat st{};
    if (!mz_zip_reader_file_stat(zip, index, &st)) return nullptr;
    if ((uint64_t)st.m_uncomp_size > maxBytes) return nullptr;
    return mz_zip_reader_extract_to_heap(zip, index, outSize, 0);
}
