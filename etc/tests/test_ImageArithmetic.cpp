// test_ImageArithmetic.cpp
//
// Unit tests for the subtractImages() free function in ImageArithmetic.h.
// No EPICS/asyn/NDArray dependencies — compile with a plain C++11 compiler.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include "../../ADMBSAnalyserApp/src/ImageArithmetic.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL  %s  (line %d): %s\n", testName, __LINE__, #cond); \
        ++g_fail; \
    } else { \
        ++g_pass; \
    } \
} while(0)

// ---------------------------------------------------------------------------

static void test_positive_result()
{
    const char *testName = __func__;
    const int32_t a[] = {10, 20, 30};
    const int32_t b[] = { 3,  5,  7};
    int32_t out[3] = {};
    subtractImages(a, b, 3, out);
    CHECK(out[0] ==  7);
    CHECK(out[1] == 15);
    CHECK(out[2] == 23);
}

static void test_negative_result()
{
    const char *testName = __func__;
    const int32_t a[] = { 1,  2,  3};
    const int32_t b[] = {10, 20, 30};
    int32_t out[3] = {};
    subtractImages(a, b, 3, out);
    CHECK(out[0] ==  -9);
    CHECK(out[1] == -18);
    CHECK(out[2] == -27);
}

static void test_zero_result()
{
    const char *testName = __func__;
    const int32_t a[] = {5, 0, -7};
    const int32_t b[] = {5, 0, -7};
    int32_t out[3] = {};
    subtractImages(a, b, 3, out);
    CHECK(out[0] == 0);
    CHECK(out[1] == 0);
    CHECK(out[2] == 0);
}

static void test_mixed_signs()
{
    const char *testName = __func__;
    const int32_t a[] = { 100, -50,   0, INT32_MIN + 1};
    const int32_t b[] = { -50, 100, -30,             1};
    int32_t out[4] = {};
    subtractImages(a, b, 4, out);
    CHECK(out[0] ==  150);
    CHECK(out[1] == -150);
    CHECK(out[2] ==   30);
    CHECK(out[3] == INT32_MIN);   // exact signed result
}

static void test_length_zero_is_noop()
{
    const char *testName = __func__;
    int32_t out[4] = {0xDEAD, 0xDEAD, 0xDEAD, 0xDEAD};
    const int32_t a[] = {1, 2, 3, 4};
    const int32_t b[] = {1, 2, 3, 4};
    subtractImages(a, b, 0, out);
    CHECK(out[0] == 0xDEAD);   // output must be untouched
    CHECK(out[1] == 0xDEAD);
}

static void test_large_array()
{
    const char *testName = __func__;
    static const int N = 1034 * 835;   // realistic Fixed-mode image size
    static int32_t a[N], b[N], out[N];
    for (int i = 0; i < N; ++i) { a[i] = i + 1000; b[i] = i; }
    subtractImages(a, b, N, out);
    // Every element should equal 1000.
    bool allCorrect = true;
    for (int i = 0; i < N; ++i) if (out[i] != 1000) { allCorrect = false; break; }
    CHECK(allCorrect);
}

static void test_single_element()
{
    const char *testName = __func__;
    const int32_t a[] = {INT32_MAX};
    const int32_t b[] = {0};
    int32_t out[1] = {};
    subtractImages(a, b, 1, out);
    CHECK(out[0] == INT32_MAX);
}

static void test_all_zeros()
{
    const char *testName = __func__;
    const int32_t a[] = {0, 0, 0, 0};
    const int32_t b[] = {0, 0, 0, 0};
    int32_t out[4] = {-1, -1, -1, -1};
    subtractImages(a, b, 4, out);
    CHECK(out[0] == 0);
    CHECK(out[1] == 0);
    CHECK(out[2] == 0);
    CHECK(out[3] == 0);
}

// ---------------------------------------------------------------------------

int main()
{
    test_positive_result();
    test_negative_result();
    test_zero_result();
    test_mixed_signs();
    test_length_zero_is_noop();
    test_large_array();
    test_single_element();
    test_all_zeros();

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
