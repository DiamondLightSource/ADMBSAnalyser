// AcquisitionCounters.cpp
//
// Implementation of advanceAcquisitionCounters().
// No EPICS or asyn headers are included; this translation unit is
// intentionally kept dependency-free so it can be unit-tested standalone.

#include "AcquisitionCounters.h"

bool advanceAcquisitionCounters(AcquisitionCounterState &state,
                                int numScans, int numSteps,
                                int currentIndex,
                                const std::string &mode)
{
    state.imageAcqCounter++;

    // A scan boundary is crossed on every Fixed/Dither frame, or in Swept mode
    // when imageAcqCounter reaches a multiple of numSteps.
    bool isSwept = (mode == "Swept");
    bool scanCompleted = (!isSwept) || (state.imageAcqCounter % numSteps == 0);

    if (scanCompleted) {
        state.previousScanNumber = state.currentScanNumber;
    }

    // Advance scan and step counters while more scans remain.
    if (state.currentScanNumber < numScans) {
        if (isSwept) {
            if (((currentIndex + 1) % numSteps) == 0) {
                // Last step of this scan: mark step as -1 and begin the next scan.
                state.currentScanStepNumber = -1;
                state.currentScanNumber++;
            } else {
                state.currentScanStepNumber = (currentIndex % numSteps) + 1;
            }
        } else {
            // Fixed / Dither: one step per scan.
            state.currentScanStepNumber = 1;
            state.currentScanNumber++;
        }
    }

    return scanCompleted;
}
