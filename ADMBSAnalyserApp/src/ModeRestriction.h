// ModeRestriction.h
//
// Pure "is parameter X disallowed in acquisition mode Y" lookup used by
// ADMBSAnalyser::paramRestrictedInMode() (see ADMBSAnalyser.cpp). Deliberately header-only and
// free of any EPICS/asyn/ADMBSAnalyser dependency, so it can be unit-tested directly
// (etc/tests/test_ModeRestriction.cpp) without the EPICS runtime the real caller needs to
// build its table (NumSteps/DithSteps/... are asyn parameter indices assigned at runtime).
#ifndef MODE_RESTRICTION_H
#define MODE_RESTRICTION_H

#include <string>
#include <cstddef>
#include <algorithm>
#include <cctype>

// One row per (parameter, mode) combination that is disallowed. paramLabel reproduces the
// exact wording of the original per-function if-chains in writeInt32()/writeFloat64() so
// ADStatusMessage text is unchanged; mode is lower-cased for the message ("Fixed" -> "fixed
// mode").
struct ModeRestriction {
    int paramIndex;
    const char *paramLabel;  // exact text used in "Cannot set <paramLabel> in ..."
    const char *mode;        // exact EA acqMode string this restriction applies to
};

// Returns true (and fills errorMessage) if varIndex is restricted in the given mode according
// to table; false otherwise. Linear scan is fine given the table is a handful of rows and this
// is called at most once per parameter write, not in any hot loop.
inline bool checkModeRestriction(int varIndex, const std::string &mode,
                                  const ModeRestriction *table, std::size_t tableSize,
                                  std::string &errorMessage)
{
    for (std::size_t i = 0; i < tableSize; ++i) {
        const ModeRestriction &r = table[i];
        if (mode != r.mode) continue;
        if (varIndex != r.paramIndex) continue;
        std::string modeLower = r.mode;
        std::transform(modeLower.begin(), modeLower.end(), modeLower.begin(),
                        [](unsigned char c) { return std::tolower(c); });
        errorMessage = std::string("ERROR: Cannot set ") + r.paramLabel + " in " + modeLower + " mode";
        return true;
    }
    return false;
}

#endif  // MODE_RESTRICTION_H
