// test_AcquisitionCounters.cpp
//
// Standalone unit tests for advanceAcquisitionCounters().
//
// Build:  make  (see Makefile in this directory)
// Run:    ./test_AcquisitionCounters

#include <cassert>
#include <iostream>
#include <string>
#include "../../ADMBSAnalyserApp/src/AcquisitionCounters.h"

// ---------------------------------------------------------------------------
// Minimal test harness
// ---------------------------------------------------------------------------

static int g_tests  = 0;
static int g_passed = 0;

#define CHECK(cond) do { \
    ++g_tests; \
    if (cond) { \
        ++g_passed; \
    } else { \
        std::cerr << "FAIL  " << __FILE__ << ":" << __LINE__ \
                  << "  " #cond "\n"; \
    } \
} while (0)

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static AcquisitionCounterState fixedInitialState()
{
    // State at acquisition start in Fixed/Dither mode:
    // currentScanNumber is 1 because the main loop does currentScanNumber++
    // once after the start event fires.
    AcquisitionCounterState s;
    s.imageAcqCounter       = 0;
    s.currentScanNumber     = 1;
    s.previousScanNumber    = 0;
    s.currentScanStepNumber = 1;
    return s;
}

static AcquisitionCounterState sweptInitialState()
{
    AcquisitionCounterState s;
    s.imageAcqCounter       = 0;
    s.currentScanNumber     = 1;
    s.previousScanNumber    = 0;
    s.currentScanStepNumber = -1;   // initial marker for swept mode
    return s;
}

// ---------------------------------------------------------------------------
// Test: Fixed mode, single scan (numScans=1)
// ---------------------------------------------------------------------------
static void test_fixed_single_scan()
{
    AcquisitionCounterState s = fixedInitialState();

    bool scanCompleted = advanceAcquisitionCounters(s, 1, 1, 1, "Fixed");

    CHECK(s.imageAcqCounter       == 1);
    CHECK(s.currentScanNumber     == 1);   // already at numScans, no further increment
    CHECK(s.previousScanNumber    == 1);   // scan boundary captured
    CHECK(s.currentScanStepNumber == 1);
    CHECK(scanCompleted                );

    // Acquisition-complete condition used by the main loop:
    // (previousScanNumber == currentScanNumber) && (numScans != 0)
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Fixed mode, 3 scans
// ---------------------------------------------------------------------------
static void test_fixed_three_scans()
{
    const int numScans = 3;
    AcquisitionCounterState s = fixedInitialState();

    // Frame 1
    bool sc1 = advanceAcquisitionCounters(s, numScans, 1, 1, "Fixed");
    CHECK(s.imageAcqCounter    == 1);
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 1);
    CHECK(sc1                       );

    // Frame 2
    bool sc2 = advanceAcquisitionCounters(s, numScans, 1, 2, "Fixed");
    CHECK(s.imageAcqCounter    == 2);
    CHECK(s.currentScanNumber  == 3);
    CHECK(s.previousScanNumber == 2);
    CHECK(sc2                       );

    // Frame 3 (last): currentScanNumber already == numScans, no further increment
    bool sc3 = advanceAcquisitionCounters(s, numScans, 1, 3, "Fixed");
    CHECK(s.imageAcqCounter    == 3);
    CHECK(s.currentScanNumber  == 3);
    CHECK(s.previousScanNumber == 3);
    CHECK(sc3                       );

    // Acquisition-complete condition holds
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Fixed mode, imageAcqCounter tracks total frames (drives progress bar)
// ---------------------------------------------------------------------------
static void test_fixed_progress_counter()
{
    const int numScans = 5;
    AcquisitionCounterState s = fixedInitialState();

    for (int i = 1; i <= numScans; ++i) {
        advanceAcquisitionCounters(s, numScans, 1, i, "Fixed");
        CHECK(s.imageAcqCounter == i);
        // Progress formula: imageAcqCounter * 100 / totSteps
        CHECK((s.imageAcqCounter * 100 / numScans) == (i * 100 / numScans));
    }

    CHECK(s.imageAcqCounter == numScans);
}

// ---------------------------------------------------------------------------
// Test: Dither mode (same arithmetic as Fixed)
// ---------------------------------------------------------------------------
static void test_dither_mode()
{
    const int numScans = 2;
    AcquisitionCounterState s = fixedInitialState();

    advanceAcquisitionCounters(s, numScans, 1, 1, "Dither");
    CHECK(s.imageAcqCounter    == 1);
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 1);

    advanceAcquisitionCounters(s, numScans, 1, 2, "Dither");
    CHECK(s.imageAcqCounter    == 2);
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 2);

    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Fixed mode, infinite acquisition (numScans=0)
//
// currentScanNumber < 0 is always false, so the scan counter never advances.
// The acquisition-complete condition in the main loop is guarded by
// (numScans != 0), so the acquisition continues indefinitely.
// ---------------------------------------------------------------------------
static void test_fixed_infinite()
{
    AcquisitionCounterState s = fixedInitialState();

    for (int i = 1; i <= 5; ++i) {
        bool sc = advanceAcquisitionCounters(s, 0, 1, i, "Fixed");
        CHECK(sc                       );   // scan boundary every frame in Fixed
        CHECK(s.imageAcqCounter    == i);
        CHECK(s.currentScanNumber  == 1);   // never increments (1 < 0 is false)
        CHECK(s.previousScanNumber == 1);
    }
}

// ---------------------------------------------------------------------------
// Test: Swept mode, 2 scans × 3 steps
// ---------------------------------------------------------------------------
static void test_swept_two_scans_three_steps()
{
    const int numScans = 2;
    const int numSteps = 3;
    AcquisitionCounterState s = sweptInitialState();

    // index 0 – step 1 of scan 1 (not a scan boundary)
    bool sc0 = advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    CHECK(!sc0);
    CHECK(s.imageAcqCounter       == 1);
    CHECK(s.currentScanNumber     == 1);
    CHECK(s.previousScanNumber    == 0);
    CHECK(s.currentScanStepNumber == 1);

    // index 1 – step 2 of scan 1 (not a scan boundary)
    bool sc1 = advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    CHECK(!sc1);
    CHECK(s.imageAcqCounter       == 2);
    CHECK(s.currentScanNumber     == 1);
    CHECK(s.previousScanNumber    == 0);
    CHECK(s.currentScanStepNumber == 2);

    // index 2 – last step of scan 1 → scan boundary, advance to scan 2
    bool sc2 = advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    CHECK(sc2);
    CHECK(s.imageAcqCounter       == 3);
    CHECK(s.currentScanNumber     == 2);   // advanced
    CHECK(s.previousScanNumber    == 1);   // captured before advance
    CHECK(s.currentScanStepNumber == -1);  // swept scan-boundary marker

    // index 3 – step 1 of scan 2 (not a scan boundary)
    // currentScanNumber (2) is already == numScans (2), so it is not incremented
    // further, but currentScanStepNumber still advances for the final scan.
    bool sc3 = advanceAcquisitionCounters(s, numScans, numSteps, 3, "Swept");
    CHECK(!sc3);
    CHECK(s.imageAcqCounter       == 4);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanStepNumber == 1);   // updated during the final scan too

    // index 4 – step 2 of scan 2
    bool sc4 = advanceAcquisitionCounters(s, numScans, numSteps, 4, "Swept");
    CHECK(!sc4);
    CHECK(s.imageAcqCounter       == 5);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanStepNumber == 2);

    // index 5 – last step of scan 2 → scan boundary, already at numScans
    bool sc5 = advanceAcquisitionCounters(s, numScans, numSteps, 5, "Swept");
    CHECK(sc5);
    CHECK(s.imageAcqCounter       == 6);
    CHECK(s.currentScanNumber     == 2);   // already == numScans, not incremented
    CHECK(s.previousScanNumber    == 2);   // completion condition holds

    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Swept mode, single scan (numScans=1, numSteps=4)
// ---------------------------------------------------------------------------
static void test_swept_single_scan()
{
    const int numScans = 1;
    const int numSteps = 4;
    AcquisitionCounterState s = sweptInitialState();

    // Steps 0-2: not a scan boundary
    for (int i = 0; i < numSteps - 1; ++i) {
        bool sc = advanceAcquisitionCounters(s, numScans, numSteps, i, "Swept");
        CHECK(!sc);
        CHECK(s.currentScanNumber == 1);
    }

    // Last step
    bool sc = advanceAcquisitionCounters(s, numScans, numSteps, numSteps - 1, "Swept");
    CHECK(sc);
    CHECK(s.imageAcqCounter    == numSteps);
    CHECK(s.currentScanNumber  == 1);
    CHECK(s.previousScanNumber == 1);

    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Swept mode, infinite acquisition (numScans=0)
// ---------------------------------------------------------------------------
static void test_swept_infinite()
{
    const int numSteps = 3;
    AcquisitionCounterState s = sweptInitialState();

    // Run for two "would-be" scans worth of frames (6 frames, indices 0-5)
    for (int i = 0; i < 2 * numSteps; ++i) {
        advanceAcquisitionCounters(s, 0, numSteps, i, "Swept");
        CHECK(s.currentScanNumber == 1);   // never increments (1 < 0 is false)
    }

    CHECK(s.imageAcqCounter == 2 * numSteps);
}

// ---------------------------------------------------------------------------
// Test: Two consecutive fixed-mode acquisitions (3 scans each)
//
// Verifies that counters reach the expected completion state after the first
// acquisition, are reset to the correct initial state (matching the main
// loop reset sequence), and then track correctly through the second
// acquisition.
// ---------------------------------------------------------------------------
static void test_fixed_consecutive_acquisitions()
{
    const int numScans = 3;

    // ---- First acquisition ----
    AcquisitionCounterState s = fixedInitialState();

    for (int i = 1; i <= numScans; ++i) {
        advanceAcquisitionCounters(s, numScans, 1, i, "Fixed");
    }

    // End state: completion condition holds
    CHECK(s.imageAcqCounter    == numScans);
    CHECK(s.currentScanNumber  == numScans);
    CHECK(s.previousScanNumber == numScans);
    CHECK(s.previousScanNumber == s.currentScanNumber);

    // ---- Reset between acquisitions ----
    // Mirrors the main loop: all counters zeroed, then currentScanNumber++
    // and currentScanStepNumber set to 1 for Fixed/Dither mode.
    s = fixedInitialState();

    CHECK(s.imageAcqCounter       == 0);
    CHECK(s.currentScanNumber     == 1);
    CHECK(s.previousScanNumber    == 0);
    CHECK(s.currentScanStepNumber == 1);

    // ---- Second acquisition ----
    for (int i = 1; i <= numScans; ++i) {
        advanceAcquisitionCounters(s, numScans, 1, i, "Fixed");

        // imageAcqCounter always equals the number of frames received so far.
        CHECK(s.imageAcqCounter == i);
        // In Fixed mode a scan boundary is crossed on every frame,
        // so previousScanNumber trails currentScanNumber by one step
        // until the last frame where they converge.
        if (i < numScans) {
            CHECK(s.currentScanNumber  == i + 1);
            CHECK(s.previousScanNumber == i    );
        } else {
            // Last frame: currentScanNumber stays at numScans, previousScanNumber catches up.
            CHECK(s.currentScanNumber  == numScans);
            CHECK(s.previousScanNumber == numScans);
        }
    }

    // End state mirrors the first acquisition exactly.
    CHECK(s.imageAcqCounter    == numScans);
    CHECK(s.currentScanNumber  == numScans);
    CHECK(s.previousScanNumber == numScans);
    CHECK(s.previousScanNumber == s.currentScanNumber);
}



// ---------------------------------------------------------------------------
// Test: Swept mode with numSteps=1 (every frame is a scan boundary)
// ---------------------------------------------------------------------------
static void test_swept_numsteps_one()
{
    const int numScans = 3;
    const int numSteps = 1;
    AcquisitionCounterState s = sweptInitialState();

    // index 0: 1%1==0 → boundary; current 1<3 → advance to 2
    bool sc0 = advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    CHECK(sc0);
    CHECK(s.imageAcqCounter       == 1);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanStepNumber == -1);

    // index 1: 2%1==0 → boundary; current 2<3 → advance to 3
    bool sc1 = advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    CHECK(sc1);
    CHECK(s.imageAcqCounter       == 2);
    CHECK(s.currentScanNumber     == 3);
    CHECK(s.previousScanNumber    == 2);
    CHECK(s.currentScanStepNumber == -1);

    // index 2: 3%1==0 → boundary; current already == numScans, no further advance
    bool sc2 = advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    CHECK(sc2);
    CHECK(s.imageAcqCounter       == 3);
    CHECK(s.currentScanNumber     == 3);
    CHECK(s.previousScanNumber    == 3);

    // Completion condition holds
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Swept mode, 3 scans × 2 steps
// ---------------------------------------------------------------------------
static void test_swept_three_scans()
{
    const int numScans = 3;
    const int numSteps = 2;
    AcquisitionCounterState s = sweptInitialState();

    // Scan 1 step 1: index 0 → not a boundary
    bool sc0 = advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    CHECK(!sc0);
    CHECK(s.currentScanNumber     == 1);
    CHECK(s.currentScanStepNumber == 1);

    // Scan 1 boundary: index 1 → boundary, advance to scan 2
    bool sc1 = advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    CHECK(sc1);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanStepNumber == -1);

    // Scan 2 step 1: index 2 → not a boundary
    bool sc2 = advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    CHECK(!sc2);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.currentScanStepNumber == 1);

    // Scan 2 boundary: index 3 → boundary, advance to scan 3
    bool sc3 = advanceAcquisitionCounters(s, numScans, numSteps, 3, "Swept");
    CHECK(sc3);
    CHECK(s.currentScanNumber     == 3);
    CHECK(s.previousScanNumber    == 2);
    CHECK(s.currentScanStepNumber == -1);

    // Scan 3 step 1: index 4 → not a boundary; currentScanNumber already at
    // numScans so it doesn't advance further, but the step counter still does
    bool sc4 = advanceAcquisitionCounters(s, numScans, numSteps, 4, "Swept");
    CHECK(!sc4);
    CHECK(s.currentScanNumber     == 3);
    CHECK(s.previousScanNumber    == 2);   // not yet updated
    CHECK(s.currentScanStepNumber == 1);   // updated during the final scan too

    // Scan 3 last step: index 5 → boundary, already at numScans
    bool sc5 = advanceAcquisitionCounters(s, numScans, numSteps, 5, "Swept");
    CHECK(sc5);
    CHECK(s.imageAcqCounter       == 6);
    CHECK(s.currentScanNumber     == 3);
    CHECK(s.previousScanNumber    == 3);

    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Two consecutive swept acquisitions (2 scans × 2 steps each)
// ---------------------------------------------------------------------------
static void test_swept_consecutive_acquisitions()
{
    const int numScans = 2;
    const int numSteps = 2;

    // ---- First acquisition ----
    AcquisitionCounterState s = sweptInitialState();
    advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 3, "Swept");

    CHECK(s.imageAcqCounter    == 4);
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 2);
    CHECK(s.previousScanNumber == s.currentScanNumber);

    // ---- Reset ----
    s = sweptInitialState();
    CHECK(s.imageAcqCounter       == 0);
    CHECK(s.currentScanNumber     == 1);
    CHECK(s.previousScanNumber    == 0);
    CHECK(s.currentScanStepNumber == -1);

    // ---- Second acquisition ----
    advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 1);

    advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 3, "Swept");
    CHECK(s.imageAcqCounter    == 4);
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 2);
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Swept mode – frame skip that lands on a scan boundary must NOT trigger
// premature acquisition completion.
//
// Root cause of the bug: when LabVIEW skips frames and the skip-recovery path
// in processReceivedImageIndex() advances currentIndex, the index-based
// boundary condition ((currentIndex+1)%numSteps==0) fires even though fewer
// than numSteps frames have actually been received.  Once currentScanNumber
// reaches numScans prematurely, the very next scan-boundary event (however
// triggered) sets previousScanNumber==currentScanNumber → false completion.
//
// Fix: drive both scanCompleted and currentScanNumber++ from
// imageAcqCounter%numSteps instead of currentIndex, so that skip recovery
// cannot trigger spurious scan-boundary events.
//
// Scenario: 5 scans × 3 steps.  Frames 0-2 arrive normally (scan 1).
// LabVIEW then skips frame 3 and sends frame 5.  With the index-based guard
// (currentIndex=5, (5+1)%3==0) this would immediately increment
// currentScanNumber to 3 and set previousScanNumber=2 — but imageAcqCounter
// is only 4 (not a multiple of 3), so the imageAcqCounter-based condition
// correctly does NOT fire.  currentScanNumber stays at 2 and the scan
// boundary fires properly when the 6th received frame arrives.
// ---------------------------------------------------------------------------
static void test_swept_skip_lands_on_scan_boundary()
{
    const int numScans = 5;
    const int numSteps = 3;
    AcquisitionCounterState s = sweptInitialState();

    // --- Scan 1: frames 0, 1, 2 arrive normally ---
    advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    // Scan 1 complete: imageAcqCounter=3, 3%3==0 → boundary
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 1);
    CHECK(s.imageAcqCounter    == 3);

    // --- LabVIEW skips frame 3 and delivers frame 5 (a scan-boundary index) ---
    // processReceivedImageIndex() sets currentIndex=5 via skip recovery;
    // handleImageDataReading() calls advanceAcquisitionCounters with currentIndex=5.
    // imageAcqCounter becomes 4 after the increment; 4%3 != 0 → NO boundary.
    // currentScanNumber must stay at 2 (not jump to 3 as the old index-based
    // code would do).
    advanceAcquisitionCounters(s, numScans, numSteps, 5, "Swept");
    CHECK(s.imageAcqCounter    == 4);
    CHECK(s.currentScanNumber  == 2);   // NOT incremented — imageAcqCounter%3 != 0
    CHECK(s.previousScanNumber == 1);   // unchanged

    // Key assertion: counters must NOT be equal here (would mean false completion)
    CHECK(s.previousScanNumber != s.currentScanNumber);

    // --- One more frame (index 6); imageAcqCounter=5, 5%3!=0 ---
    advanceAcquisitionCounters(s, numScans, numSteps, 6, "Swept");
    CHECK(s.imageAcqCounter    == 5);
    CHECK(s.currentScanNumber  == 2);
    CHECK(s.previousScanNumber == 1);

    // --- imageAcqCounter=6: 6%3==0 → real scan boundary ---
    advanceAcquisitionCounters(s, numScans, numSteps, 7, "Swept");
    CHECK(s.imageAcqCounter    == 6);
    CHECK(s.currentScanNumber  == 3);
    CHECK(s.previousScanNumber == 2);
    CHECK(s.previousScanNumber != s.currentScanNumber);  // no false completion

    // --- Continue: 3 more frames → imageAcqCounter=9, boundary at 9 ---
    advanceAcquisitionCounters(s, numScans, numSteps, 8, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 9, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 10, "Swept");  // imageAcqCounter=9
    CHECK(s.imageAcqCounter    == 9);
    CHECK(s.currentScanNumber  == 4);
    CHECK(s.previousScanNumber == 3);
    CHECK(s.previousScanNumber != s.currentScanNumber);  // scan 3 done, not 4

    // --- frames 11,12,13: counters 10,11,12 — boundary at counter=12 ---
    // With 2 frames skipped, total received = 13 (not 15),
    // so prev==cur never fires here.  Completion comes via STANDBY detection
    // in handleUnchangedIndexConditions in the real driver.
    advanceAcquisitionCounters(s, numScans, numSteps, 11, "Swept");  // counter=10, no boundary
    advanceAcquisitionCounters(s, numScans, numSteps, 12, "Swept");  // counter=11, no boundary
    advanceAcquisitionCounters(s, numScans, numSteps, 13, "Swept");  // counter=12, boundary
    CHECK(s.imageAcqCounter    == 12);
    CHECK(s.currentScanNumber  == 5);
    CHECK(s.previousScanNumber == 4);   // prev != cur — no false completion
    CHECK(s.previousScanNumber != s.currentScanNumber);

    advanceAcquisitionCounters(s, numScans, numSteps, 14, "Swept");  // counter=13, last frame
    CHECK(s.imageAcqCounter    == 13);
    CHECK(s.currentScanNumber  == 5);
    CHECK(s.previousScanNumber == 4);   // still no false completion
    CHECK(s.previousScanNumber != s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Unknown mode string is treated the same as Fixed
// ---------------------------------------------------------------------------
static void test_unknown_mode_treated_as_fixed()
{
    AcquisitionCounterState s = fixedInitialState();

    // Any mode string that is not "Swept" behaves like Fixed.
    bool sc = advanceAcquisitionCounters(s, 2, 1, 1, "Dithered_Custom");
    CHECK(sc);                            // always a boundary in non-Swept mode
    CHECK(s.currentScanNumber     == 2);  // advances like Fixed
    CHECK(s.currentScanStepNumber == 1);  // always 1 in Fixed-like mode
}

int main()
{
    test_fixed_single_scan();
    test_fixed_three_scans();
    test_fixed_progress_counter();
    test_dither_mode();
    test_fixed_infinite();
    test_swept_two_scans_three_steps();
    test_swept_single_scan();
    test_swept_infinite();
    test_fixed_consecutive_acquisitions();
    test_swept_numsteps_one();
    test_swept_three_scans();
    test_swept_consecutive_acquisitions();
    test_swept_skip_lands_on_scan_boundary();
    test_unknown_mode_treated_as_fixed();

    if (g_passed == g_tests) {
        std::cout << "All " << g_tests << " checks passed.\n";
        return 0;
    } else {
        std::cout << (g_tests - g_passed) << "/" << g_tests << " checks FAILED.\n";
        return 1;
    }
}
