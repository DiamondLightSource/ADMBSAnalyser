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
// Test: Fixed mode, unlimited acquisition (numScans=0)
//
// There is no cap: the scan number follows the frame index. The main loop's
// completion check is guarded by (numScans != 0), so the acquisition continues
// indefinitely.
// ---------------------------------------------------------------------------
static void test_fixed_infinite()
{
    AcquisitionCounterState s = fixedInitialState();

    for (int i = 1; i <= 5; ++i) {
        bool sc = advanceAcquisitionCounters(s, 0, 1, i, "Fixed");
        CHECK(sc                           );   // scan boundary every frame in Fixed
        CHECK(s.imageAcqCounter    == i    );
        CHECK(s.previousScanNumber == i    );
        CHECK(s.currentScanNumber  == i + 1);
        CHECK(s.previousScanNumber != s.currentScanNumber);
    }
}

// ---------------------------------------------------------------------------
// Test: Fixed-like, unlimited, with missed frames: the scan number stays consistent
// with the index (previously it stayed at 1, then jumped to a skipped-to index).
// ---------------------------------------------------------------------------
static void test_fixed_infinite_with_missed_frames()
{
    AcquisitionCounterState s = fixedInitialState();

    advanceAcquisitionCounters(s, 0, 1, 1, "Dither");
    advanceAcquisitionCounters(s, 0, 1, 2, "Dither");
    CHECK(s.currentScanNumber == 3);

    bool sc = advanceAcquisitionCounters(s, 0, 1, 7, "Dither");   // 3..6 missed
    CHECK(sc);
    CHECK(s.imageAcqCounter    == 3);
    CHECK(s.previousScanNumber == 7);
    CHECK(s.currentScanNumber  == 8);

    sc = advanceAcquisitionCounters(s, 0, 1, 250, "Dither");
    CHECK(sc);
    CHECK(s.previousScanNumber == 250);
    CHECK(s.currentScanNumber  == 251);
}

// ---------------------------------------------------------------------------
// Test: Fixed-like, finite, with missed frames: completes exactly at the final index,
// whatever was missed before it.
// ---------------------------------------------------------------------------
static void test_fixed_missed_frames_complete_at_final_index()
{
    const int numScans = 100;
    AcquisitionCounterState s = fixedInitialState();

    advanceAcquisitionCounters(s, numScans, 1, 1, "Fixed");
    advanceAcquisitionCounters(s, numScans, 1, 4, "Fixed");     // 2, 3 missed
    CHECK(s.previousScanNumber == 4);
    CHECK(s.currentScanNumber  == 5);

    advanceAcquisitionCounters(s, numScans, 1, 97, "Fixed");    // many missed
    CHECK(s.previousScanNumber != s.currentScanNumber);
    CHECK(s.currentScanNumber  == 98);

    bool sc = advanceAcquisitionCounters(s, numScans, 1, 100, "Fixed");   // 98, 99 missed
    CHECK(sc);
    CHECK(s.previousScanNumber == 100);
    CHECK(s.currentScanNumber  == 100);
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Fixed-like – index 0 (readiness) and re-delivered frames change nothing.
// ---------------------------------------------------------------------------
static void test_fixed_index0_and_redelivered_frames()
{
    const int numScans = 5;
    AcquisitionCounterState s = fixedInitialState();

    bool sc = advanceAcquisitionCounters(s, numScans, 1, 0, "Fixed");
    CHECK(!sc);
    CHECK(s.previousScanNumber == 0);
    CHECK(s.currentScanNumber  == 1);

    advanceAcquisitionCounters(s, numScans, 1, 3, "Fixed");
    sc = advanceAcquisitionCounters(s, numScans, 1, 3, "Fixed");   // same frame again
    CHECK(!sc);
    sc = advanceAcquisitionCounters(s, numScans, 1, 2, "Fixed");   // older frame
    CHECK(!sc);
    CHECK(s.previousScanNumber == 3);
    CHECK(s.currentScanNumber  == 4);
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

    // Run for two scans worth of frames (6 frames, indices 0-5). With numScans=0 there is no
    // cap: the scan number follows the frame index, and the main loop's completion check is
    // bypassed by its (numScans != 0) guard, so the acquisition continues indefinitely.
    for (int i = 0; i < 2 * numSteps; ++i) {
        advanceAcquisitionCounters(s, 0, numSteps, i, "Swept");
        CHECK(s.currentScanNumber == i / numSteps + 1 + ((i % numSteps == numSteps - 1) ? 1 : 0));
    }

    CHECK(s.imageAcqCounter    == 2 * numSteps);
    CHECK(s.previousScanNumber == 2);
    CHECK(s.currentScanNumber  == 3);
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
// Test: Swept mode – frames skipped by the driver must not delay scan boundaries.
//
// With short exposures a GET_IMAGE round trip can exceed the frame period, so the driver
// may miss frames. Scan/step are derived from the frame's cumulative index, so a skip that
// lands on a scan's last frame is a genuine boundary, and completion happens exactly at
// the final scan's last frame.
// ---------------------------------------------------------------------------
static void test_swept_skip_lands_on_scan_boundary()
{
    const int numScans = 3;
    const int numSteps = 3;
    AcquisitionCounterState s = sweptInitialState();

    // Scan 1 normal: 0, 1, 2
    advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 1, "Swept");
    bool sc = advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    CHECK(sc);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanStepNumber == -1);

    // Frames 3 and 4 missed; frame 5 is scan 2's last step -> boundary.
    sc = advanceAcquisitionCounters(s, numScans, numSteps, 5, "Swept");
    CHECK(sc);
    CHECK(s.imageAcqCounter       == 4);   // frames actually read
    CHECK(s.currentScanNumber     == 3);
    CHECK(s.previousScanNumber    == 2);
    CHECK(s.currentScanStepNumber == -1);
    CHECK(s.previousScanNumber != s.currentScanNumber);   // not complete

    // Scan 3: frame 6 read, frame 7 missed, frame 8 (final) read -> completion.
    sc = advanceAcquisitionCounters(s, numScans, numSteps, 6, "Swept");
    CHECK(!sc);
    CHECK(s.currentScanStepNumber == 1);
    CHECK(s.previousScanNumber != s.currentScanNumber);
    sc = advanceAcquisitionCounters(s, numScans, numSteps, 8, "Swept");
    CHECK(sc);
    CHECK(s.imageAcqCounter    == 6);
    CHECK(s.currentScanNumber  == 3);
    CHECK(s.previousScanNumber == 3);
    CHECK(s.previousScanNumber == s.currentScanNumber);   // complete
}

// ---------------------------------------------------------------------------
// Test: Swept – last frame of a scan missed; the next scan's first real frame still
// completes the previous scan and shows the right step.
// ---------------------------------------------------------------------------
static void test_swept_missed_last_frame_detected_by_next_scan()
{
    const int numScans = 3;
    const int numSteps = 4;
    AcquisitionCounterState s = sweptInitialState();

    advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");   // 1 missed
    CHECK(s.currentScanStepNumber == 3);
    CHECK(s.currentScanNumber     == 1);

    // Frame 3 (scan 1 last) missed; frame 5 = scan 2 step 2.
    bool sc = advanceAcquisitionCounters(s, numScans, numSteps, 5, "Swept");
    CHECK(sc);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.currentScanStepNumber == 2);

    // Next frame in the same scan is not a new boundary.
    sc = advanceAcquisitionCounters(s, numScans, numSteps, 6, "Swept");
    CHECK(!sc);
    CHECK(s.currentScanStepNumber == 3);
}

// ---------------------------------------------------------------------------
// Test: Swept – first pre-image after a missed last frame marks the boundary
// (markSweptScanBoundary), so the step reads -1 through the pre-images.
// ---------------------------------------------------------------------------
static void test_swept_preimage_marks_boundary()
{
    const int numScans = 3;
    const int numSteps = 1000;
    AcquisitionCounterState s = sweptInitialState();

    advanceAcquisitionCounters(s, numScans, numSteps, 0, "Swept");
    advanceAcquisitionCounters(s, numScans, numSteps, 997, "Swept");
    CHECK(s.currentScanStepNumber == 998);

    // Frames 998/999 missed, pre-images of scan 2 begin; last real index accepted = 997.
    bool nc = markSweptScanBoundary(s, numScans, numSteps, 997);
    CHECK(nc);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.currentScanStepNumber == -1);

    // Repeated for every following pre-image: idempotent.
    nc = markSweptScanBoundary(s, numScans, numSteps, 997);
    CHECK(!nc);
    CHECK(s.currentScanNumber == 2);

    // Scan 2's first real frame: no second boundary.
    bool sc = advanceAcquisitionCounters(s, numScans, numSteps, 1000, "Swept");
    CHECK(!sc);
    CHECK(s.currentScanStepNumber == 1);
    CHECK(s.previousScanNumber    == 1);
}

// ---------------------------------------------------------------------------
// Test: markSweptScanBoundary can never complete the acquisition, and ignores
// start-up pre-images before any real frame.
// ---------------------------------------------------------------------------
static void test_swept_preimage_boundary_guards()
{
    const int numScans = 2;
    const int numSteps = 10;
    AcquisitionCounterState s = sweptInitialState();

    // Start-up pre-image (no real frame yet).
    CHECK(!markSweptScanBoundary(s, numScans, numSteps, -1));
    CHECK(s.currentScanNumber     == 1);
    CHECK(s.currentScanStepNumber == -1);

    // In the final scan, a (stale) pre-image must not complete the acquisition.
    advanceAcquisitionCounters(s, numScans, numSteps, 9, "Swept");    // scan 1 done
    advanceAcquisitionCounters(s, numScans, numSteps, 15, "Swept");   // scan 2 step 6
    CHECK(!markSweptScanBoundary(s, numScans, numSteps, 15));
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.currentScanStepNumber == 6);
    CHECK(s.previousScanNumber != s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Swept – a frame re-delivered by LabVIEW (a scan's last frame returned again
// during the next scan's pre-images) never moves the counters backwards.
// ---------------------------------------------------------------------------
static void test_swept_redelivered_frame_harmless()
{
    const int numScans = 3;
    const int numSteps = 4;
    AcquisitionCounterState s = sweptInitialState();

    for (int i = 0; i < 4; ++i) advanceAcquisitionCounters(s, numScans, numSteps, i, "Swept");
    CHECK(s.currentScanNumber == 2);
    CHECK(s.currentScanStepNumber == -1);

    // Same last frame delivered again: no new boundary, still -1.
    bool sc = advanceAcquisitionCounters(s, numScans, numSteps, 3, "Swept");
    CHECK(!sc);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.previousScanNumber    == 1);
    CHECK(s.currentScanStepNumber == -1);

    // An older mid-scan frame from scan 1 does not overwrite the step either.
    advanceAcquisitionCounters(s, numScans, numSteps, 5, "Swept");   // scan 2 step 2
    sc = advanceAcquisitionCounters(s, numScans, numSteps, 2, "Swept");
    CHECK(!sc);
    CHECK(s.currentScanNumber     == 2);
    CHECK(s.currentScanStepNumber == 2);
}

// ---------------------------------------------------------------------------
// Test: Dither – a stale start-up frame that got through cannot end the run early.
//
// The stale start-up filter is the main protection. As a second line of defence, the
// index-based counters never move backwards and only complete at index numScans, so even a
// counted stale frame (the previous run's final index 3 in a new 5-scan run) cannot
// complete the acquisition before LabVIEW's real frame 5.
// ---------------------------------------------------------------------------
static void test_dither_stale_frame_would_complete_early()
{
    const int numScans = 5;
    AcquisitionCounterState s = fixedInitialState();

    advanceAcquisitionCounters(s, numScans, 1, 3, "Dither");   // stale previous-run frame
    CHECK(s.currentScanNumber == 4);

    for (int i = 1; i <= 4; ++i) {                              // LabVIEW's real frames 1..4
        advanceAcquisitionCounters(s, numScans, 1, i, "Dither");
        CHECK(s.previousScanNumber != s.currentScanNumber);
    }
    advanceAcquisitionCounters(s, numScans, 1, 5, "Dither");   // real final frame
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: Dither – with the stale frame filtered, counters complete exactly at the last
// real frame.
// ---------------------------------------------------------------------------
static void test_dither_filtered_start_completes_at_last_frame()
{
    const int numScans = 5;
    AcquisitionCounterState s = fixedInitialState();

    // Stale header (index 3, moving) right after START: filtered, counters untouched.
    CHECK(isStaleStartupFrame(false, true, 3, 3, 2, 0, 0.01));

    for (int i = 1; i <= numScans; ++i) {
        advanceAcquisitionCounters(s, numScans, 1, i, "Dither");
        if (i < numScans) CHECK(s.previousScanNumber != s.currentScanNumber);
    }
    CHECK(s.imageAcqCounter    == numScans);
    CHECK(s.previousScanNumber == numScans);
    CHECK(s.previousScanNumber == s.currentScanNumber);
}

// ---------------------------------------------------------------------------
// Test: isStaleStartupFrame – Fixed-like modes.
// ---------------------------------------------------------------------------
static void test_stale_startup_fixed_like()
{
    // Previous run's final index while moving, right after START: stale.
    CHECK( isStaleStartupFrame(false, true, 5, 5, 2, 0, 0.02));

    // Readiness signal missed: a real first frame in the running state is still accepted,
    // so the driver never depends on seeing index 0.
    CHECK(!isStaleStartupFrame(false, true, 1, 1, 1, 0, 1.5));

    // Fast completion (whole run finished between polls): standby frame accepted.
    CHECK(!isStaleStartupFrame(false, true, 5, 5, 0, 0, 0.5));

    // Index 0 is the readiness signal, never stale.
    CHECK(!isStaleStartupFrame(false, true, 0, 0, 1, 0, 0.01));

    // Once anything has been accepted (readiness or a frame), never stale -- a moving state
    // between scans is normal.
    CHECK(!isStaleStartupFrame(false, false, 2, 2, 2, 0, 0.5));

    // Outside the window (e.g. a long AcqStartDelay) or with no START time: never stale,
    // so a moving frame can never be held back indefinitely.
    CHECK(!isStaleStartupFrame(false, true, 1, 1, 2, 0, STARTUP_STALE_WINDOW_S + 0.1));
    CHECK(!isStaleStartupFrame(false, true, 1, 1, 2, 0, -1.0));
}

// ---------------------------------------------------------------------------
// Test: isStaleStartupFrame – Swept.
// ---------------------------------------------------------------------------
static void test_stale_startup_swept()
{
    // Previous run's index with a non-zero activeScan, not standby: stale.
    CHECK( isStaleStartupFrame(true, true, 2999, 3, 2, 0, 0.01));

    // Stale index with activeScan=0, running, when pre-images are expected: stale.
    CHECK( isStaleStartupFrame(true, true, 499, 0, 1, 15, 0.02));

    // No pre-images expected and activeScan=0: a genuinely missed frame 0 -> accepted.
    CHECK(!isStaleStartupFrame(true, true, 1, 0, 1, 0, 0.5));

    // Pre-images (negative) and index 0 are never stale.
    CHECK(!isStaleStartupFrame(true, true, -158, 0, 1, 158, 0.01));
    CHECK(!isStaleStartupFrame(true, true, 0, 0, 1, 158, 1.2));

    // After a pre-image or frame has been accepted: never stale.
    CHECK(!isStaleStartupFrame(true, false, 1, 0, 1, 158, 1.5));

    // All pre-images missed (e.g. long AcqStartDelay): once the window has expired, real
    // frames are accepted -- including later scans' frames with a non-zero activeScan --
    // so the acquisition cannot stall.
    CHECK(!isStaleStartupFrame(true, true, 150, 0, 1, 158, STARTUP_STALE_WINDOW_S + 0.1));
    CHECK(!isStaleStartupFrame(true, true, 1200, 1, 1, 158, STARTUP_STALE_WINDOW_S + 0.1));
    CHECK(!isStaleStartupFrame(true, true, 1200, 1, 1, 158, -1.0));
}

// ---------------------------------------------------------------------------
// Test: boundCompletedScans – Fixed-like modes.
//
// After missed frames the driver's currentScanNumber lags behind the stats index until the
// header has been processed, so it must not bound the completed count in these modes: the
// stats header that reports all scans done must be able to show numScans.
// ---------------------------------------------------------------------------
static void test_completed_scans_fixed_like()
{
    const int numScans = 100;

    // Final header (index 100, scan field 100) while currentScanNumber is still 99 because
    // the previous frame was read as 98: shows 100, not 99.
    CHECK(boundCompletedScans(false, 100, numScans, 1, 99, 100) == 100);

    // Index jumped from 97 to 100 (frames missed): still 100.
    CHECK(boundCompletedScans(false, 100, numScans, 1, 98, 100) == 100);

    // Mid-run: the reported count is shown as is.
    CHECK(boundCompletedScans(false, 42, numScans, 1, 43, 42) == 42);

    // Bounded by the received index and by numScans, never negative.
    CHECK(boundCompletedScans(false, 7, numScans, 1, 1, 5) == 5);
    CHECK(boundCompletedScans(false, 120, numScans, 1, 100, 120) == numScans);
    CHECK(boundCompletedScans(false, -1, numScans, 1, 1, 1) == 0);

    // numScans = 0 (unlimited): no numScans cap.
    CHECK(boundCompletedScans(false, 250, 0, 1, 250, 250) == 250);
}

// ---------------------------------------------------------------------------
// Test: boundCompletedScans – Swept.
// ---------------------------------------------------------------------------
static void test_completed_scans_swept()
{
    const int numScans = 3;
    const int numSteps = 1000;

    // Stale pre-image header right after START carrying the previous run's count: during
    // scan 1's pre-images no scan can be complete, so it shows 0 (and cannot latch at 3).
    CHECK(boundCompletedScans(true, 3, numScans, numSteps, 1, -1) == 0);
    CHECK(boundCompletedScans(true, 0, numScans, numSteps, 1, -794) == 0);

    // Real frames of scan 1: at most 0 until its last frame, which allows 1.
    CHECK(boundCompletedScans(true, 1, numScans, numSteps, 1, 500) == 0);
    CHECK(boundCompletedScans(true, 1, numScans, numSteps, 1, 999) == 1);

    // Scan 2's pre-images (scan 2 in progress): 1. If scan 1's last frame was missed the
    // driver's scan number is still 1 on the first pre-image header, so it lags until the
    // next header, never overshoots.
    CHECK(boundCompletedScans(true, 1, numScans, numSteps, 2, -650) == 1);
    CHECK(boundCompletedScans(true, 1, numScans, numSteps, 1, -650) == 0);

    // Final frame: field 3 at index 2999, even if the previous frame read was much earlier.
    CHECK(boundCompletedScans(true, 3, numScans, numSteps, 3, 2999) == 3);

    // Capped at numScans.
    CHECK(boundCompletedScans(true, 5, numScans, numSteps, 3, 2999) == 3);

    // numSteps < 1 treated as 1.
    CHECK(boundCompletedScans(true, 2, numScans, 0, 3, 1) == 2);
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
    test_fixed_infinite_with_missed_frames();
    test_fixed_missed_frames_complete_at_final_index();
    test_fixed_index0_and_redelivered_frames();
    test_swept_two_scans_three_steps();
    test_swept_single_scan();
    test_swept_infinite();
    test_fixed_consecutive_acquisitions();
    test_swept_numsteps_one();
    test_swept_three_scans();
    test_swept_consecutive_acquisitions();
    test_swept_skip_lands_on_scan_boundary();
    test_swept_missed_last_frame_detected_by_next_scan();
    test_swept_preimage_marks_boundary();
    test_swept_preimage_boundary_guards();
    test_swept_redelivered_frame_harmless();
    test_unknown_mode_treated_as_fixed();
    test_dither_stale_frame_would_complete_early();
    test_dither_filtered_start_completes_at_last_frame();
    test_stale_startup_fixed_like();
    test_stale_startup_swept();
    test_completed_scans_fixed_like();
    test_completed_scans_swept();

    if (g_passed == g_tests) {
        std::cout << "All " << g_tests << " checks passed.\n";
        return 0;
    } else {
        std::cout << (g_tests - g_passed) << "/" << g_tests << " checks FAILED.\n";
        return 1;
    }
}
