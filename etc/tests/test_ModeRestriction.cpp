// test_ModeRestriction.cpp
//
// Unit tests for checkModeRestriction() (ModeRestriction.h) -- the pure table-lookup
// extracted from writeInt32()/writeFloat64()'s "parameter X cannot be set in mode Y" checks
// and pulled out of ADMBSAnalyser::paramRestrictedInMode() so it could be tested here without
// an EPICS runtime.
//
// Uses small fake parameter indices instead of the real NumSteps/DithSteps/etc. (those are
// asyn parameter indices assigned at runtime by createParam(), not available here) -- the
// table-driven logic being tested does not care what the indices mean, only whether they
// match.

#include <cstdio>
#include <string>
#include "../../ADMBSAnalyserApp/src/ModeRestriction.h"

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

// Fake parameter indices, standing in for NumSteps/DithSteps/StepSize/StartKE/EndKE.
enum FakeParam { P_NUM_STEPS = 1, P_DITH_STEPS, P_STEP_SIZE, P_START_KE, P_END_KE, P_UNRELATED };

// Mirrors the real table built in ADMBSAnalyser::paramRestrictedInMode() exactly, with fake
// indices substituted for the real asyn parameter indices.
static const ModeRestriction kTable[] = {
    { P_NUM_STEPS,  "NumSteps",     "Fixed"  },
    { P_DITH_STEPS, "dither steps", "Fixed"  },
    { P_NUM_STEPS,  "NumSteps",     "Dither" },
    { P_DITH_STEPS, "dither steps", "Swept"  },
    { P_STEP_SIZE,  "step size",    "Fixed"  },
    { P_START_KE,   "start KE",     "Fixed"  },
    { P_END_KE,     "end KE",       "Fixed"  },
    { P_STEP_SIZE,  "step size",    "Dither" },
    { P_START_KE,   "start KE",     "Dither" },
    { P_END_KE,     "end KE",       "Dither" },
};
static const std::size_t kTableSize = sizeof(kTable) / sizeof(kTable[0]);

static bool check(int paramIndex, const std::string &mode, std::string &msg)
{
    return checkModeRestriction(paramIndex, mode, kTable, kTableSize, msg);
}

// ---------------------------------------------------------------------------
// Every row in the table should be found and produce the exact expected message.
// ---------------------------------------------------------------------------

static void test_NumSteps_restricted_in_Fixed()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_NUM_STEPS, "Fixed", msg));
    CHECK(msg == "ERROR: Cannot set NumSteps in fixed mode");
}

static void test_DithSteps_restricted_in_Fixed()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_DITH_STEPS, "Fixed", msg));
    CHECK(msg == "ERROR: Cannot set dither steps in fixed mode");
}

static void test_NumSteps_restricted_in_Dither()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_NUM_STEPS, "Dither", msg));
    CHECK(msg == "ERROR: Cannot set NumSteps in dither mode");
}

static void test_DithSteps_restricted_in_Swept()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_DITH_STEPS, "Swept", msg));
    CHECK(msg == "ERROR: Cannot set dither steps in swept mode");
}

static void test_StepSize_restricted_in_Fixed_and_Dither()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_STEP_SIZE, "Fixed", msg));
    CHECK(msg == "ERROR: Cannot set step size in fixed mode");
    CHECK(check(P_STEP_SIZE, "Dither", msg));
    CHECK(msg == "ERROR: Cannot set step size in dither mode");
}

static void test_StartKE_restricted_in_Fixed_and_Dither()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_START_KE, "Fixed", msg));
    CHECK(msg == "ERROR: Cannot set start KE in fixed mode");
    CHECK(check(P_START_KE, "Dither", msg));
    CHECK(msg == "ERROR: Cannot set start KE in dither mode");
}

static void test_EndKE_restricted_in_Fixed_and_Dither()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(check(P_END_KE, "Fixed", msg));
    CHECK(msg == "ERROR: Cannot set end KE in fixed mode");
    CHECK(check(P_END_KE, "Dither", msg));
    CHECK(msg == "ERROR: Cannot set end KE in dither mode");
}

// ---------------------------------------------------------------------------
// Combinations that must NOT be restricted (the other side of the table).
// ---------------------------------------------------------------------------

static void test_NumSteps_allowed_in_Swept()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!check(P_NUM_STEPS, "Swept", msg));
}

static void test_DithSteps_allowed_in_Dither()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!check(P_DITH_STEPS, "Dither", msg));
}

static void test_StepSize_allowed_in_Swept()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!check(P_STEP_SIZE, "Swept", msg));
}

static void test_StartKE_allowed_in_Swept()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!check(P_START_KE, "Swept", msg));
}

static void test_EndKE_allowed_in_Swept()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!check(P_END_KE, "Swept", msg));
}

static void test_unrelated_param_never_restricted()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!check(P_UNRELATED, "Fixed", msg));
    CHECK(!check(P_UNRELATED, "Dither", msg));
    CHECK(!check(P_UNRELATED, "Swept", msg));
}

static void test_unknown_mode_never_restricted()
{
    const char *testName = __func__;
    std::string msg;
    // "FixedTrigd" is a real acqMode value, but has no entries in this table at all.
    CHECK(!check(P_NUM_STEPS, "FixedTrigd", msg));
    CHECK(!check(P_STEP_SIZE, "FixedTrigd", msg));
}

static void test_empty_table_never_restricted()
{
    const char *testName = __func__;
    std::string msg;
    CHECK(!checkModeRestriction(P_NUM_STEPS, "Fixed", kTable, 0, msg));
}

int main()
{
    test_NumSteps_restricted_in_Fixed();
    test_DithSteps_restricted_in_Fixed();
    test_NumSteps_restricted_in_Dither();
    test_DithSteps_restricted_in_Swept();
    test_StepSize_restricted_in_Fixed_and_Dither();
    test_StartKE_restricted_in_Fixed_and_Dither();
    test_EndKE_restricted_in_Fixed_and_Dither();

    test_NumSteps_allowed_in_Swept();
    test_DithSteps_allowed_in_Dither();
    test_StepSize_allowed_in_Swept();
    test_StartKE_allowed_in_Swept();
    test_EndKE_allowed_in_Swept();
    test_unrelated_param_never_restricted();
    test_unknown_mode_never_restricted();
    test_empty_table_never_restricted();

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
