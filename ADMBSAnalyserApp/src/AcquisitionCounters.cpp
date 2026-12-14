// AcquisitionCounters.cpp
//
// Implementation of advanceAcquisitionCounters(), markSweptScanBoundary(),
// isStaleStartupFrame() and boundCompletedScans().
// No EPICS or asyn headers are included; this translation unit is
// intentionally kept dependency-free so it can be unit-tested standalone.

#include "AcquisitionCounters.h"

// Apply "scan `completedScan` has finished" to the scan counters. Never moves a counter
// backwards, so a frame or pre-image re-delivered by LabVIEW is harmless. Returns true if
// this call newly completed a scan.
static bool applySweptScanCompleted(AcquisitionCounterState &state, int numScans, int completedScan)
{
    bool newlyCompleted = false;
    if (completedScan > state.previousScanNumber) {
        state.previousScanNumber = completedScan;
        newlyCompleted = true;
    }
    int nextScan = completedScan + 1;
    if (numScans > 0 && nextScan > numScans) {
        nextScan = numScans;
    }
    if (nextScan > state.currentScanNumber) {
        state.currentScanNumber = nextScan;
    }
    return newlyCompleted;
}

bool advanceAcquisitionCounters(AcquisitionCounterState &state,
                                int numScans, int numSteps,
                                int frameIndex,
                                const std::string &mode)
{
    state.imageAcqCounter++;

    if (mode != "Swept") {
        // Fixed / FixedTrigd / Dither: one frame per scan and the (1-based) frame index is the
        // scan number, so frame k completes scans 1..k and scan k+1 is in progress (capped at
        // numScans when finite). Deriving this from the index rather than incrementing per
        // frame read keeps the counters right when frames are missed and when numScans is 0
        // (unlimited), and -- as for Swept -- they never move backwards.
        state.currentScanStepNumber = 1;
        if (frameIndex < 1) {
            return false;   // not a scan frame (index 0 is LabVIEW's readiness signal)
        }
        bool scanCompleted = false;
        if (frameIndex > state.previousScanNumber) {
            state.previousScanNumber = frameIndex;
            scanCompleted = true;
        }
        int nextScan = frameIndex + 1;
        if (numScans > 0 && nextScan > numScans) {
            nextScan = numScans;
        }
        if (nextScan > state.currentScanNumber) {
            state.currentScanNumber = nextScan;
        }
        return scanCompleted;
    }

    // Swept: derive scan and step from the frame's own cumulative index
    // (0 .. numScans*numSteps-1) rather than from how many frames the driver has managed
    // to read. With short exposures the driver can miss many frames (a GET_IMAGE round trip
    // can take longer than a frame period), and a frame-count-based boundary falls further
    // behind with every miss: the scan/step readbacks would not change at the start of a
    // scan, scan-boundary side effects would fire part-way through the next scan, and
    // count-based completion would never be reached. The index is LabVIEW's own position, so
    // it stays correct whatever is missed. The caller is responsible for passing a validated index (see
    // handleImageDataReading()).
    if (numSteps < 1) {
        numSteps = 1;
    }
    int idx = (frameIndex < 0) ? 0 : frameIndex;
    int scanOfFrame = idx / numSteps + 1;      // 1-based scan this frame belongs to
    int stepOfFrame = idx % numSteps + 1;      // 1-based step within that scan
    bool lastStep   = (stepOfFrame == numSteps);

    // Scans finished as of this frame: this one if it is its scan's last step, otherwise
    // every earlier scan (covers a missed last frame of the previous scan).
    int completedScan = lastStep ? scanOfFrame : scanOfFrame - 1;
    bool scanCompleted = applySweptScanCompleted(state, numScans, completedScan);

    // A frame belonging to the scan now in progress (not merely re-delivered from an
    // earlier one) sets the displayed step; -1 marks "between scans".
    if (lastStep) {
        state.currentScanStepNumber = -1;
    } else if (scanOfFrame >= state.currentScanNumber) {
        state.currentScanStepNumber = stepOfFrame;
    }
    return scanCompleted;
}

bool markSweptScanBoundary(AcquisitionCounterState &state,
                           int numScans, int numSteps,
                           int lastRealIndex)
{
    if (lastRealIndex < 0) {
        return false;   // no real frame of this acquisition seen yet (start-up pre-images)
    }
    if (numSteps < 1) {
        numSteps = 1;
    }
    int completedScan = lastRealIndex / numSteps + 1;
    // Pre-images only ever precede a further scan, so this can never be the final scan's
    // completion; refusing it here guarantees a pre-image can never end the acquisition
    // (previousScanNumber == currentScanNumber == numScans).
    if (numScans > 0 && completedScan >= numScans) {
        return false;
    }
    bool newlyCompleted = applySweptScanCompleted(state, numScans, completedScan);
    state.currentScanStepNumber = -1;
    return newlyCompleted;
}

bool isStaleStartupFrame(bool sweptMode, bool nothingAccepted,
                         int receivedIndex, int receivedActScan, int acquisitionState,
                         int totPreImages, double secondsSinceStart)
{
    if (!nothingAccepted || receivedIndex <= 0) {
        return false;
    }
    if (secondsSinceStart < 0.0 || secondsSinceStart > STARTUP_STALE_WINDOW_S) {
        return false;
    }
    if (sweptMode) {
        return (receivedActScan > 0 && acquisitionState != 0) || (totPreImages > 0);
    }
    return acquisitionState == 2;
}

int boundCompletedScans(bool sweptMode, int reportedScans, int numScans, int numSteps,
                        int currentScanNumber, int receivedIndex)
{
    int completed = reportedScans;
    if (completed < 0) completed = 0;
    if (numScans > 0 && completed > numScans) completed = numScans;
    if (numSteps < 1) numSteps = 1;
    int bound;
    if (!sweptMode) {
        bound = receivedIndex;
    } else if (receivedIndex >= 0) {
        bound = (receivedIndex + 1) / numSteps;
    } else {
        bound = currentScanNumber - 1;
    }
    if (bound < 0) bound = 0;
    if (completed > bound) completed = bound;
    return completed;
}
