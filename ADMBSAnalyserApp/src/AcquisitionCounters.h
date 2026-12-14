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
                                ///<   Swept: 1..numSteps-1, -1 from a scan's last frame
                                ///<   until the next scan's first real frame.
};

/**
 * Advance all acquisition counters for one successfully-read real frame.
 *
 * Call this once per frame after a successful asynDataWriteRead(), passing
 * the frame's index and acquisition parameters. The function updates
 * @p state in-place and returns whether a scan was newly completed so the
 * caller can handle the associated EPICS timing side-effects.
 *
 * Fixed/FixedTrigd/Dither: every frame is one complete scan and the (1-based) index is
 * the scan number: frame k completes scans 1..k and scan k+1 is in progress (capped at
 * numScans when numScans > 0); index < 1 changes nothing.
 * Swept: scan and step are derived from the frame's cumulative index
 * (scan = idx/numSteps + 1, step = idx%numSteps + 1), so frames the driver
 * misses do not delay scan boundaries. The last step of a scan sets the step
 * to -1 and advances currentScanNumber (capped at numScans when numScans > 0);
 * scan counters never move backwards, so re-delivered frames are harmless.
 * Completion (previousScanNumber == currentScanNumber) occurs exactly when the
 * final scan's last frame is seen.
 *
 * @param state       Counter state; updated in-place.
 * @param numScans    Total number of scans (0 = infinite run).
 * @param numSteps    Steps per scan (Fixed/Dither: 1; Swept: > 1).
 * @param frameIndex  Index of the frame just read (Swept: cumulative, 0-based).
 * @param mode        Acquisition mode: "Fixed", "Dither", or "Swept".
 * @return true if a scan was newly completed by this frame.
 */
bool advanceAcquisitionCounters(AcquisitionCounterState &state,
                                int numScans, int numSteps,
                                int frameIndex,
                                const std::string &mode);

/**
 * Swept only: the first pre-image of the next scan has arrived, which proves the
 * scan containing @p lastRealIndex has finished even if its last frame was missed.
 * Marks that scan complete and sets the step to -1. Refuses (returns false, no
 * change) when that scan would be the final one, so a pre-image can never signal
 * acquisition completion, and when no real frame has been seen (lastRealIndex < 0).
 *
 * @param state          Counter state; updated in-place.
 * @param numScans       Total number of scans (0 = infinite run).
 * @param numSteps       Steps per scan; values below 1 are treated as 1.
 * @param lastRealIndex  Index of the last real (non-negative) frame accepted in this
 *                       acquisition, or a negative value if none has been accepted.
 * @return true if a scan was newly completed by this call.
 */
bool markSweptScanBoundary(AcquisitionCounterState &state,
                           int numScans, int numSteps,
                           int lastRealIndex);

/**
 * Value to show in CompletedScans_RBV for an accepted GET_ACQ_STATS header whose scan
 * field is @p reportedScans: limited to 0..numScans (when numScans > 0) and to a
 * mode-specific upper bound that rejects a stale count left over from the previous run:
 * - Swept, real frame (@p receivedIndex >= 0): the scans whose last frame is at or before
 *   this index, (receivedIndex + 1) / numSteps.
 * - Swept, pre-image: the scans before the one in progress, @p currentScanNumber - 1. This
 *   rejects a stale pre-image header carrying the previous run's count right after START.
 * - Fixed-like: the received frame index, since there the index is the number of scans
 *   completed. (Not the driver's currentScanNumber, which is only brought up to date
 *   after the header is processed and lags behind after missed frames.)
 *
 * @param sweptMode          True for Swept, false for Fixed / FixedTrigd / Dither.
 * @param reportedScans      Scan field of the GET_ACQ_STATS header.
 * @param numScans           Total number of scans (0 = infinite run, no numScans cap).
 * @param numSteps           Steps per scan (Swept); values below 1 are treated as 1.
 * @param currentScanNumber  Driver's scan in progress before this header is processed.
 * @param receivedIndex      Frame index of the GET_ACQ_STATS header.
 * @return The completed-scan count to show, never negative.
 */
int boundCompletedScans(bool sweptMode, int reportedScans, int numScans, int numSteps,
                        int currentScanNumber, int receivedIndex);

/// How long after the START acknowledgement a positive index can still be the previous
/// run's stale value. Bounds isStaleStartupFrame() so that missing LabVIEW's readiness
/// signal or every pre-image (e.g. because of a long AcqStartDelay) can only ever delay
/// frame acceptance by this much, never stall the acquisition.
static const double STARTUP_STALE_WINDOW_S = 5.0;

/**
 * Decide whether a GET_ACQ_STATS header seen right after START is a stale value left over
 * from the previous acquisition (to be ignored and re-polled) rather than a real frame.
 *
 * Applies only while nothing has been accepted yet in this acquisition
 * (@p nothingAccepted: Swept -- no pre-image or frame processed; Fixed-like -- neither the
 * index-0 readiness signal nor a frame processed) and only within
 * STARTUP_STALE_WINDOW_S of the START acknowledgement. Index 0 and negative indices are
 * never stale here (they are the readiness signal / pre-images).
 *
 * Swept: stale if it carries a non-zero activeScan in a non-standby state, or if LabVIEW
 * reports pre-images for this configuration (@p totPreImages > 0), since a real first frame
 * then always follows the pre-images.
 * Fixed / FixedTrigd / Dither: stale if LabVIEW reports the moving state (2) -- the state
 * stale previous-run headers carry. A real first frame (running, or standby after a fast
 * completion) is accepted even if the readiness signal was missed.
 *
 * @param sweptMode          True for Swept, false for Fixed / FixedTrigd / Dither.
 * @param nothingAccepted    True while nothing has been accepted in this acquisition
 *                           (see above); the guard never applies otherwise.
 * @param receivedIndex      Frame index of the GET_ACQ_STATS header.
 * @param receivedActScan    Scan field (active scan) of the GET_ACQ_STATS header.
 * @param acquisitionState   State field: 0 standby, 1 running, 2 moving.
 * @param totPreImages       Number of pre-images LabVIEW reports per Swept scan
 *                           (0 if none or not Swept).
 * @param secondsSinceStart  Time since the START acknowledgement; negative if unknown,
 *                           which disables the guard.
 * @return true if the header should be ignored as stale and LabVIEW re-polled.
 */
bool isStaleStartupFrame(bool sweptMode, bool nothingAccepted,
                         int receivedIndex, int receivedActScan, int acquisitionState,
                         int totPreImages, double secondsSinceStart);

#endif // ACQUISITION_COUNTERS_H
