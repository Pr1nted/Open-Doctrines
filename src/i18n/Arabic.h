#pragma once
#include <vector>

/**
 * Arabic joining forms and reading direction. See Arabic.cpp for why drawing
 * the codepoints as typed is not enough.
 */
namespace odText {

bool isArabic(unsigned cp);
bool hasArabic(const std::vector<unsigned>& text);

/// Replace each letter with the initial/medial/final/isolated form its
/// neighbours call for, and fuse LAM+ALEF into the one letter it is.
std::vector<unsigned> shapeArabic(const std::vector<unsigned>& in);

/// A combining mark (harakat, shadda, superscript alef): it has no width of
/// its own and is drawn over the letter before it.
bool isArabicMark(unsigned cp);

/// Put the codepoints in the order they are DRAWN rather than typed: Arabic
/// runs back to front, everything else left alone. One level only.
std::vector<unsigned> reorderForDisplay(const std::vector<unsigned>& in);
/// For each codepoint, whether it reads right to left in a right-to-left line:
/// `strongRtl` says which letters are, neutrals (spaces, punctuation) follow
/// the strong characters around them, anything else is left to right.
std::vector<bool> rightToLeftFlags(const std::vector<unsigned>& in, bool (*strongRtl)(unsigned));
/// The reordering as indices: element k is the index in `in` drawn k-th.
/// Marks follow their letter, so a drawer can centre them over it.
std::vector<int> displayPermutation(const std::vector<unsigned>& in);

}  // namespace odText
