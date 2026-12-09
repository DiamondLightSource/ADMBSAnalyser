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
    // every numSteps received frames.
    //
    // Both scanCompleted and currentScanNumber++ are driven by the same
    // imageAcqCounter-based condition.  Using the frame-count rather than
    // currentIndex means that LabVIEW index skips (where currentIndex is
    // advanced by skip-recovery to an arbitrary value) cannot trigger a
    // spurious scan boundary.  In particular the "last frame of scan" skip
    // path in processReceivedImageIndex sets currentIndex to the last index
    // of the scan, making (currentIndex+1)%numSteps==0 true regardless of
    // how many frames have actually been received — with the old index-based
    // guard this caused currentScanNumber to reach numScans prematurely and
    // triggered a false acquisition-complete signal in handleMultiImageSequence.
    bool isSwept = (mode == "Swept");
    bool scanCompleted = (!isSwept) || (state.imageAcqCounter % numSteps == 0);

    if (scanCompleted) {
        state.previousScanNumber = state.currentScanNumber;
    }

    // Advance scan and step counters while more scans remain.
    //
    // The step number must be computed every frame regardless of whether
    // currentScanNumber is still below numScans: currentScanNumber already
    // reaches numScans at the START of the final scan (incremented at the
    // previous scan's boundary), so gating the step update on the same
    // condition as the scan-number increment left currentScanStepNumber
    // frozen at -1 for the entire last scan in Swept mode (CurrentStepNumber_RBV
    // never counted up past the first scan). Only the currentScanNumber++
    // itself needs that guard, to avoid exceeding numScans.
    if (isSwept) {
        if (state.imageAcqCounter % numSteps == 0) {
            // Enough frames received to complete this scan: mark step as -1
            // and begin the next scan.
            state.currentScanStepNumber = -1;
            if (state.currentScanNumber < numScans) {
                state.currentScanNumber++;
            }
        } else {
            state.currentScanStepNumber = (currentIndex % numSteps) + 1;
        }
    } else {
        // Fixed / Dither: one step per scan.
        state.currentScanStepNumber = 1;
        if (state.currentScanNumber < numScans) {
            state.currentScanNumber++;
        }
    }

    return scanCompleted;
}
