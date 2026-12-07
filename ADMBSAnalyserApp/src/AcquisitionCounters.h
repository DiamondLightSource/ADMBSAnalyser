// AcquisitionCounters.h
//
// Pure counter arithmetic for a single acquisition run.
//
// advanceAcquisitionCounters() encapsulates the scan/step counter logic
// extracted from handleImageDataReading(). It has no EPICS or asyn
// dependencies and is directly unit-testable.

#ifndef ACQUISITION_COUNTERS_H
#define ACQUISITION_COUNTERS_H

#include <string>

/**
 * Plain-data counter state for one acquisition run.
 *
 * Initialise fields to match the state at acquisition start:
 *   imageAcqCounter       = 0
 *   currentScanNumber     = 1   (incremented once after the start event)
 *   previousScanNumber    = 0
 *   currentScanStepNumber = 1   (Fixed/Dither) or -1 (Swept)
 */
struct AcquisitionCounterState {
    int imageAcqCounter;        ///< Number of real frames received so far.
    int currentScanNumber;      ///< Scan currently being accumulated (1-based).
    int previousScanNumber;     ///< Scan number captured at the last scan boundary.
    int currentScanStepNumber;  ///< Step within the current scan.
                                ///<   Fixed/Dither: always 1.
                                ///<   Swept: 1..numSteps-1, then -1 at the scan boundary.
};

/**
 * Advance all acquisition counters for one successfully-read real frame.
 *
 * Call this once per frame after a successful asynDataWriteRead(), passing
 * the current frame index and acquisition parameters. The function updates
 * @p state in-place and returns whether a scan boundary was crossed so the
 * caller can handle the associated EPICS timing side-effects.
 *
 * @param state         Counter state; updated in-place.
 * @param numScans      Total number of scans (0 = infinite run).
 * @param numSteps      Steps per scan (Fixed/Dither: 1; Swept: > 1).
 * @param currentIndex  Frame index that was just successfully read.
 * @param mode          Acquisition mode: "Fixed", "Dither", or "Swept".
 * @return true if a scan boundary was crossed on this frame.
 */
bool advanceAcquisitionCounters(AcquisitionCounterState &state,
                                int numScans, int numSteps,
                                int currentIndex,
                                const std::string &mode);

#endif // ACQUISITION_COUNTERS_H
