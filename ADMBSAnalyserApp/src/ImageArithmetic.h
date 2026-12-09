// ImageArithmetic.h
//
// Pure image arithmetic — no EPICS/asyn/NDArray dependencies.
// Extracted from ADMBSDataProcessor::substract_images() so the arithmetic
// can be unit-tested without linking against EPICS.

#ifndef IMAGE_ARITHMETIC_H
#define IMAGE_ARITHMETIC_H

#include <cstdint>

/// Element-wise subtraction: out[i] = a[i] - b[i] for i in [0, n).
/// @param a   minuend pixel array (int32_t)
/// @param b   subtrahend pixel array (int32_t)
/// @param n   number of elements (0 is valid — no-op)
/// @param out destination array; must be at least n elements, must not
///            alias a or b
inline void subtractImages(const int32_t *a, const int32_t *b,
                           int n, int32_t *out)
{
    for (int i = 0; i < n; ++i)
        out[i] = a[i] - b[i];
}

#endif // IMAGE_ARITHMETIC_H
