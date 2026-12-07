// ADMBAcquisitionController.cpp
//
// Acquisition state-machine and command member functions of ADMBAnalyser,
// grouped in a separate translation unit for readability. The class declaration
// remains in ADMBAnalyser.h; no new class is introduced here.
//
// Task entry points:
//   ADMBAnalyserTask()          - main acquisition state-machine loop
//   ADMBAnalyserLiveDataTask()  - live-preview data streaming loop
//
// Acquisition command methods:
//   startAcquisition()          - send start command to LabVIEW
//   stopAcquisition()           - send stop command and reset status
//   getAcquisitionStats()       - request acquisition status via JSON
//   getAcquisitionImage()       - request current image frame via JSON
//   getLastBuffer()             - fetch LabVIEW's currently held image while idle (post IOC-restart recovery)
//   detectorOff()               - send detector-off command to LabVIEW
//
// State-machine helper methods:
//   processReceivedImageIndex()         - validate index, handle pre-images and frame skips
//   handleMultiImageSequence()          - decide continue/stop for multi-image mode
//   handleAcquisitionStatsError()       - handle errors from stats query
//   readAcquisitionStats()              - thin wrapper around asynDataStatsWriteRead
//   handleAbortAfterScan()              - check and action abort-after-scan condition
//   handleImageDataReading()            - read frame, update timing and progress
//   handleAcquisitionEndSequence()      - stop acquisition and signal stop event
//   initAcquisitionParameters()         - initialise mode/step/scan counters before START
//   handleUnchangedIndexConditions()    - detect terminal/watchdog on unchanged index
//   processNewIndex()                   - gate, guard and dispatch a new frame index
//   waitForLabViewActScansReset()       - pre-poll: wait for actScans==0 before entering data loop (all modes)

#include <iostream>
#include <string>
#include <vector>
#include <epicsTime.h>
#include <epicsThread.h>
#include <epicsEvent.h>
#include "ADMBAnalyser.h"
#include "AcquisitionCounters.h"


// ============================================================================
// Acquisition command methods
// ============================================================================

asynStatus ADMBAnalyser::startAcquisition()
{
    DEBUG(5, "ADMBAnalyser::startAcquisition() has been called.");

    DEBUG(1, "Starting acquisition...");

    // Reconnect the data port before sending START to LabVIEW.
    // The data socket (port 1235) is otherwise idle between acquisitions and
    // LabVIEW may silently drop it due to an application-level idle timeout.
    // A fresh TCP connection immediately before START ensures LabVIEW is ready
    // to push data headers as soon as GET_ACQ_STATS arrives.
    DEBUG(1, "Reconnecting data port before START to avoid LabVIEW idle-timeout.");
    // connectData();

    // Release stale NDArray data from the previous scan so no plugin can read
    // old image content during the window before the first new frame arrives.
    // pArrays[0] = ImageBuff (accumulated), pArrays[2] = Image32Main (per-scan).
    for (int i : {0, 2}) {
        if (this->pArrays[i]) {
            this->pArrays[i]->release();
            this->pArrays[i] = nullptr;
        }
    }
    DEBUG(2, "Flushed stale image NDArrays before START.");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->startAcq(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Start Acquisition Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    // LabVIEW continues streaming on the live data port during an acquisition,
    // so enable the flag to reflect that live data is active.
    setIntegerParam(ADMBAnalyserLiveDataEnabled_, 1);
    callParamCallbacks();

    return status;
}


asynStatus ADMBAnalyser::stopAcquisition()
{
    DEBUG(5, "ADMBAnalyser::stopAcquisition() has been called.");

    DEBUG(1, "Stopping acquisition...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->stopAcq(jg->currentCommandIndex() + 1));
    sprintf(cmd, jsonOut.c_str());
    DEBUG(3, "Stop Acquisition Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    setIntegerParam(ADStatus, ADStatusIdle);
    setStringParam(ADStatusMessage, "Acquisition stopped, waiting for the acquire command");
    int numScans = getEAParam("numScans")->getIntValue();
    setEAParam("actScans", numScans);
    setIntegerParam(ActScans, numScans);
    callParamCallbacks();

    return status;
}


asynStatus ADMBAnalyser::getAcquisitionStats()
{
    DEBUG(5, "ADMBAnalyser::getAcquisitionStats() has been called.");

    DEBUG(2, "Getting acquisition statuses...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->getAcqStats(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Get Acquisition Status Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::getAcquisitionImage()
{
    DEBUG(5, "ADMBAnalyser::getAcquisitionImage() has been called.");

    DEBUG(3, "Getting acquisition image...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->getImg(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Get Image Acquisition Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::getLastBuffer()
{
    DEBUG(5, "ADMBAnalyser::getLastBuffer() has been called.");
    DEBUG(1, "Requesting last image buffer held in LabVIEW memory...");

    // Reject a concurrent call while this IOC is itself driving an acquisition
    // (e.g. via ADMBAnalyserTask()); the LabVIEW-side acqState check below is what
    // actually guards against a prior IOC crash leaving a stale ADAcquire=0.
    int acquiring;
    getIntegerParam(ADAcquire, &acquiring);
    if (acquiring) {
        DEBUG(0, "Cannot fetch last buffer while an acquisition is running.");
        setStringParam(ADStatusMessage, "ERROR: Cannot fetch last buffer while acquiring");
        callParamCallbacks();
        return asynError;
    }

    // Check if the IOC is connected to LabVIEW control and data ports before attempting to fetch the last buffer.
    int connected, dataConnected;
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    getIntegerParam(ADMBAnalyserDataConnected_, &dataConnected);
    if (!connected || !dataConnected) {
        DEBUG(0, "Cannot fetch last buffer: not connected to LabVIEW control/data port.");
        setStringParam(ADStatusMessage, "ERROR: Not connected to LabVIEW");
        callParamCallbacks();
        return asynError;
    }

    // Ask LabVIEW (JSON, control port) for its currently held image, then pull the
    // pixel data over the data port using the same path as a normal acquisition frame
    // read; this populates Image32Main/ImageBuff via dataCallback() as if the IOC had
    // never restarted.
    asynStatus status = asynSuccess;
    int receivedIndex;
    if (!getAcquisitionImage()) {
        // Read image data if available.
        status = asynDataWriteRead(0, &receivedIndex);
        if (status == asynTimeout) {
            DEBUG(0, "TIMEOUT: Failed to read last image buffer data from LabVIEW.");
            setStringParam(ADStatusMessage, "ERROR: Timeout reading last image buffer data");
        }
        else if (status != asynSuccess) {
            DEBUG(0, "Failed to read last image buffer data from LabVIEW.");
            setStringParam(ADStatusMessage, "ERROR: Failed to read last image buffer data");
        }
        DEBUG(0, "Last image buffer retrieved successfully (index=" << receivedIndex << ").");
        setStringParam(ADStatusMessage, "Last image buffer retrieved");
    } else {
        DEBUG(0, "Failed to request last image buffer from LabVIEW.");
        setStringParam(ADStatusMessage, "ERROR: Failed to request last image buffer");
        status = asynError;
    }
    callParamCallbacks();
    return status;
}


asynStatus ADMBAnalyser::detectorOff()
{
    DEBUG(5, "ADMBAnalyser::detectorOff() has been called.");

    DEBUG(2, "Switching detector off...");

    asynStatus status = asynSuccess;

    // Skip the network round-trip if we already know the detector is off
    if (!detectorIsOn_) {
        DEBUG(3, "DetectorOff skipped — detector already off");
        return status;
    }

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->detectorOff(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Detector Off Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    if (!status)
        detectorIsOn_ = false;

    return status;
}



asynStatus ADMBAnalyser::startLiveData()
{
    DEBUG(5, "ADMBAnalyser::startLiveData() has been called.");

    // Check the current state of the Live Acquisition enabled flag
    int liveDataEnabled;
    getIntegerParam(ADMBAnalyserLiveDataEnabled_, &liveDataEnabled);
    
    asynStatus status = asynSuccess;
    if (!liveDataEnabled) {
        DEBUG(1, "Starting live data...");
        char cmd[EA_MAX_STRING];
        std::string jsonOut(jg->startLiveData(jg->currentCommandIndex() + 1));
        sprintf(cmd, jsonOut.c_str());
        DEBUG(3, "Start Live Data Command: " << cmd);
        status = asynWriteRead(cmd, EA_MAX_STRING);
        if (!status) {
            setIntegerParam(ADMBAnalyserLiveDataEnabled_, 1);
            callParamCallbacks();
        } else {
            DEBUG(0, "startLiveData: STARTLD command failed, live data NOT enabled.");
        }
    }

    return status;
}

// ============================================================================
// State-machine helper methods
// ============================================================================

// Helper method: Process when a new image index is received
// -> handles pre-images in swept mode (negative indices)
// -> detects missing frames with recovery
// -> manages out-of-order detection
asynStatus ADMBAnalyser::processReceivedImageIndex(int receivedIndex, int &currentIndex, int &nextIndex, int &lastIndex,
                                                    int &currentScanNumber, int &currentPreImage, int &totPreImages,
                                                    int numSteps, std::string &mode, int &acquisitionState,
                                                    int maxPlausibleIndex)
{
    DEBUG(5, "ADMBAnalyser::processReceivedImageIndex() has been called.");

    if (receivedIndex < currentIndex) {
        // Check if we are receiving negative frames (pre-images in swept mode)
        if (receivedIndex < 0) {
            DEBUG(4, "Swept mode acquisition: current scan=" << currentScanNumber << ", current pre-image=" << receivedIndex);
            // Update the total number of pre-images making up the current scan
            if (totPreImages == 0) {
                totPreImages = -receivedIndex;
            }
            // Update the pre-image acquisition progress bar
            currentPreImage = totPreImages + receivedIndex + 1;
            setIntegerParam(ADMBAnalyserPreProgress_, (currentPreImage * 100 / totPreImages));
            callParamCallbacks();
            DEBUG(2, "Swept mode, acquisition of pre-image " << currentPreImage << " completed.");
            // Do not advance the frame index; the next real frame still starts at currentIndex.
            nextIndex = currentIndex;
        } else {
            DEBUG(2, "Frame index below expected: received " << receivedIndex
                  << ", expected >= " << currentIndex << "; ignoring.");
        }
        return asynSuccess;
    }
    else if (receivedIndex > currentIndex) {
        // Index is ahead of expected — either fast-completion recovery (caller already
        // logged the context) or a genuine LabVIEW frame skip.  Not an error per se.
        DEBUG(2, "Frame index ahead of expected: received " << receivedIndex
              << ", expected " << currentIndex << ".");

        // Guard against a stale leftover frame from the tail of the PREVIOUS acquisition
        // slipping through as the very first real frame of this one (data-port backlog
        // not fully drained by flushData()). Only relevant right at the start of a scan;
        // unlike the old unconditional "currentIndex==0" guard this removed, rejection here
        // is time-bounded so it cannot permanently trap the state machine — LabVIEW's own
        // genuine index will always satisfy the plausibility bound once real time passes.
        if (currentIndex == 0 && receivedIndex > maxPlausibleIndex) {
            DEBUG(2, "Ignoring implausible index " << receivedIndex << " (max plausible "
                  << maxPlausibleIndex << ") -- likely stale frame from previous acquisition.");
            return asynError;
        }
        else if ((currentIndex + 1) % numSteps == 0) {  // last frame of the scan
            DEBUG(1, "Labview scan failed on last image of scan " << currentScanNumber << " by returning wrong index.");
            if (receivedIndex == (lastIndex + numSteps)) {
                DEBUG(1, "Labview bug where frame index is shifted by an entire scan of " << numSteps << " frames.");
            }
            nextIndex = currentIndex + 1;
            receivedIndex = currentIndex;
        }
        else {
            int skip = receivedIndex - currentIndex;
            DEBUG(1, "Skipping " << skip << " frame(s) at index " << currentIndex << " in " << mode << " mode.");
            currentIndex = receivedIndex;
            nextIndex = receivedIndex + 1;
            if (mode != "Swept") { currentScanNumber = receivedIndex; }
        }
    }
    else {
        // Case we're interested in: (receivedIndex == currentIndex)
        DEBUG(3, "Expected data frame has been received.");
        nextIndex = currentIndex + 1;
    }

    // Check if the full scan has completed
    DEBUG(4, "Scan completion progress: receivedIndex=" << receivedIndex);
    if ((receivedIndex == lastIndex + numSteps) && (acquisitionState)) {
        DEBUG(3, "Final image data but A1Soft completion flag not ready.");
        return asynError;
    }

    return asynSuccess;
}


// Helper method: Handle multi-image acquisition sequence
// -> tracks image completion
// -> decides whether to continue or stop
// -> re-initializes if multiple images needed
// Returns true if the calling loop should 'continue' (restart failed — abandon
// the current iteration), false otherwise.
bool ADMBAnalyser::handleMultiImageSequence(int &acquire, int &imageCounter, int &numImages, int &imageMode,
                                            int &numScans, int &previousScanNumber, int &currentScanNumber,
                                            int &currentIndex, int &lastIndex, int &receivedIndex,
                                            int &currentPreImage, int &imageAcqCounter, std::string &mode,
                                            bool &labviewReady)
{
    DEBUG(5, "ADMBAnalyser::handleMultiImageSequence() has been called.");

    if ((previousScanNumber == currentScanNumber) && (numScans != 0)) {
        imageCounter++;
        setIntegerParam(ADNumImagesCounter, imageCounter);

        getIntegerParam(ADImageMode, &imageMode);
        getIntegerParam(ADNumImages, &numImages);
        // Check if acquisition is done or whether acquisition of multiple images is required.
        if ((imageMode == ADImageSingle) ||
            ((imageMode == ADImageMultiple) && (imageCounter >= numImages))) {
            DEBUG(1, "Acquisition completed with " << numImages << " image(s) made of " << previousScanNumber << " scan(s) each.");
            setIntegerParam(ADAcquire, 0);
            setIntegerParam(ADStatus, ADStatusIdle);
            setIntegerParam(ADMBAnalyserLiveDataEnabled_, 0);
            callParamCallbacks();
            acquire = 0;
        } else {
            // Inform the Labview software to start acquiring again
            DEBUG(1, "Experiment yet incomplete. " << imageCounter << "/" << numImages << " images done, starting acquisition again.");
            currentIndex = (mode == "Swept") ? 0 : 1;
            lastIndex = (mode == "Swept") ? -1033 : -1;  // -1 so index-0 readiness signal passes the guard
            receivedIndex = 0;
            currentPreImage = 0;
            imageAcqCounter = 0;
            previousScanNumber = 0;
            currentScanNumber = 1;
            last_scan_ = false;
            if (startAcquisition()) {
                setIntegerParam(ADAcquire, 0);
                setIntegerParam(ADStatus, ADStatusError);
                setIntegerParam(ADMBAnalyserLiveDataEnabled_, 0);
                setStringParam(ADStatusMessage, "ERROR: Could not start acquisition again");
                callParamCallbacks();
                DEBUG(0, "Acquisition failed to start for image " << imageCounter + 1 << ".");
                return true;  // caller should skip remaining processing for this iteration
            }
            labviewReady = false;
        }
    }
    return false;
}


// Helper method: Handle errors from acquisition stats query
asynStatus ADMBAnalyser::handleAcquisitionStatsError(int connectionStatus)
{
    DEBUG(5, "ADMBAnalyser::handleAcquisitionStatsError() has been called.");

    if (connectionStatus == asynTimeout) {
        // Data port timed out: LabVIEW has not pushed the first frame header yet.
        // This is normal at the very start of an acquisition (e.g. frames=50ms exposure).
        // Return success so the acquisition loop keeps polling.
        DEBUG(2, "Data port timeout: LabVIEW frame not ready yet, continuing to poll.");
        return asynSuccess;
    }
    if (connectionStatus != 0) {
        DEBUG(0, "ERROR: image acquisition status query to Labview has failed.");
        setIntegerParam(ADAcquire, 0);
        setIntegerParam(ADStatus, ADStatusError);
        setStringParam(ADStatusMessage, "ERROR: failed stats command");
        return asynError;
    }
    return asynSuccess;
}


// Helper method: Read acquisition statistics from protocol
asynStatus ADMBAnalyser::readAcquisitionStats(int &acquisitionState, int &receivedIndex, int &receivedActScan)
{
    DEBUG(5, "ADMBAnalyser::readAcquisitionStats() has been called.");

    asynStatus status = asynDataStatsWriteRead(&acquisitionState, &receivedIndex, &receivedActScan);
    if (!status) {
        DEBUG(4, "Acquisition running with status=" << acquisitionState << " and image index=" << receivedIndex);
    }
    return status;
}


// Helper method: Handle abort after scan logic
void ADMBAnalyser::handleAbortAfterScan(int &abortAfterScan, int &abortScanNumber, int &acquire,
                                        std::string &mode, int completedScans, int numScans)
{
    DEBUG(5, "ADMBAnalyser::handleAbortAfterScan() has been called.");

    getIntegerParam(ADMBAnalyserAbortAfterScan_, &abortAfterScan);

    if (abortAfterScan != 0) {
        if ((mode == "Swept") && (abortScanNumber == -1)) {
            abortScanNumber = completedScans + 1;
            DEBUG(2, "Setting abort current scan number to :" << abortScanNumber);
        } else if ((mode != "Swept") || ((mode == "Swept") && (abortScanNumber == completedScans))) {
            DEBUG(1, "Aborting after scan " << completedScans << " - set acquire off");
            setIntegerParam(ADAcquire, 0);
        }
    }
}


// Helper method: Handle image data reading and processing
asynStatus ADMBAnalyser::handleImageDataReading(int currentIndex, int &receivedIndex, int imageMode,
                                                int numSteps, int numScans, int totSteps, std::string &mode,
                                                int &currentScanNumber, int &previousScanNumber, int &currentScanStepNumber,
                                                int &imageAcqCounter)
{
    DEBUG(5, "ADMBAnalyser::handleImageDataReading() has been called.");

    // Overcome issue from A1Soft about Image32Main being reset in fixed mode for the last scan
    if ((mode != "Swept") && (currentScanNumber == numScans)) {
        last_scan_ = true;
        DEBUG(4, "Last scan iteration detected.");
    }

    // Read image data if available.
    asynStatus status = asynDataWriteRead(currentIndex, &receivedIndex);

    // Update the measurement time progress following data reading.
    epicsTimeGetCurrent(&scanCurrent_);
    double time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
    setDoubleParam(ADMBAnalyserAcquireTime_, time_diff);
    time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
    setDoubleParam(ADMBAnalyserScanTime_, time_diff);

    // If no error returned from data reading process, then update the acquisition parameters.
    if (!status) {
        DEBUG(2, "Successful data frame read for image index " << receivedIndex << ".");
        // Pre-images (negative index) have been consumed from the socket but must not be
        // counted as real acquisition frames: skip all counter and scan-state updates.
        if (receivedIndex < 0) {
            DEBUG(2, "Pre-image frame (index=" << receivedIndex << ") consumed; skipping counter updates.");
            return asynSuccess;
        }

        // Advance the pure counters (no EPICS side-effects).
        AcquisitionCounterState counters = { imageAcqCounter, currentScanNumber,
                                             previousScanNumber, currentScanStepNumber };
        bool scanCompleted = advanceAcquisitionCounters(counters, numScans, numSteps, currentIndex, mode);

        // Write back to caller variables.
        imageAcqCounter       = counters.imageAcqCounter;
        previousScanNumber    = counters.previousScanNumber;
        currentScanNumber     = counters.currentScanNumber;
        currentScanStepNumber = counters.currentScanStepNumber;

        // Update EPICS parameters.
        setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
        if (totSteps > 0) {
            setIntegerParam(ADMBAnalyserProgressPct_, (imageAcqCounter * 100 / totSteps));
        }
        setIntegerParam(ADMBAnalyserProgressCounter_, imageAcqCounter);

        // Check if the current scan has completed
        if (scanCompleted) {
            setDoubleParam(ADMBAnalyserLastScanTime_, time_diff);
            epicsTimeGetCurrent(&scanStart_);
            setIntegerParam(ADMBAnalyserPreProgress_, 0);
            // LabVIEW automatically reapplies detector voltages after each scan
            // completes (ready for the next scan or the end of the acquisition),
            // so the detector is on again from this point.
            detectorIsOn_ = true;
        }

        setIntegerParam(ADMBAnalyserStepNumber_, currentScanStepNumber);
        setIntegerParam(ADMBAnalyserScanNumber_, currentScanNumber);
        return asynSuccess;
    }
    else if (status == 1) {
        DEBUG(2, "Timeout error, image data not available to read yet.");
    }
    else {
        DEBUG(0, "Failed to retrieve the image.");
    }
    return status;
}


// Helper method: Handle acquisition end sequence (stop and cleanup)
void ADMBAnalyser::handleAcquisitionEndSequence(int &acquire)
{
    DEBUG(5, "ADMBAnalyser::handleAcquisitionEndSequence() has been called.");

    getIntegerParam(ADAcquire, &acquire);
    if (!acquire) {
        DEBUG(1, "Acquisition loop - stopAcquisition() called");
        stopAcquisition();
        setIntegerParam(ADMBAnalyserLiveDataEnabled_, 0);
        callParamCallbacks();
        epicsEventSignal(this->stopEventId_);
    }
}


// Helper method: Initialise mode-specific acquisition parameters before sending START.
// Reads numSteps/numScans/acqMode from the EAVariable map, computes totSteps and the
// starting index values, then pushes the initial values to all relevant EPICS params.
void ADMBAnalyser::initAcquisitionParameters(
        std::string &mode, int &numSteps, int &numScans, int &totSteps,
        int &currentIndex, int &lastIndex, int &currentScanStepNumber,
        int imageAcqCounter, int imageCounter, int currentScanNumber,
        int &totPreImages)
{
    DEBUG(5, "ADMBAnalyser::initAcquisitionParameters() has been called.");
    DEBUG(2, "Initialising acquisition and progress parameters.");

    numSteps = getEAParam("numSteps")->getIntValue();
    if (numSteps < 1) {
        numSteps = 1;
        setEAParam("numSteps", numSteps);
    }

    numScans = getEAParam("numScans")->getIntValue();

    // Indexing differs between modes.
    // Fixed/FixedTrigd/Dither: first real frame is index 1; each scan is a single step.
    // Swept: first real frame is index 0; pre-images carry negative indices.
    mode = getEAParam("acqMode")->getStringValue();
    if (mode == "Fixed" || mode == "FixedTrigd" || mode == "Dither") {
        totSteps = numScans;
        currentIndex = 1;
        currentScanStepNumber = 1;
        lastIndex = -1;  // -1 so LabVIEW's index-0 readiness signal passes the receivedIndex!=lastIndex guard
    } else {
        // Note: LabVIEW's own 'totSteps' field = pre-images + acquisition images
        // (e.g. 15 pre-images + 40 steps = 55).  The driver's totSteps counts
        // only real acquisition frames across all scans (numScans * numSteps),
        // which is the correct value for progress tracking and end-condition detection.
        totSteps = numScans * numSteps;
        currentIndex = 0;
        currentScanStepNumber = -1;
        lastIndex = -1033;  // Reset to sentinel so the init signal from LabVIEW is not mistaken for a new frame

        // Pre-compute the number of negative (pre-image) frames per scan from LabVIEW's
        // totSteps EA parameter.  LabVIEW reports totSteps = pre-frames + numSteps (per scan),
        // so numNegFrames = labviewTotSteps - numSteps.  Initialising totPreImages here means
        // PreProgress_RBV can be updated correctly from the very first pre-frame received,
        // without waiting for the first negative index to reveal the count dynamically.
        int labviewTotSteps = getEAParam("totSteps")->getIntValue();
        int expectedNegFrames = labviewTotSteps - numSteps;
        totPreImages = (expectedNegFrames > 0) ? expectedNegFrames : 0;
        DEBUG(2, "Swept mode: labviewTotSteps=" << labviewTotSteps
              << ", numSteps=" << numSteps
              << ", expectedNegFrames=" << expectedNegFrames
              << ", totPreImages=" << totPreImages);
    }
    DEBUG(2, "Current index reset to value " << currentIndex << " for acquisition mode " << mode);

    setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
    setIntegerParam(ADNumImagesCounter, imageCounter);
    setIntegerParam(ADMBAnalyserScanNumber_, currentScanNumber);
    setIntegerParam(ADMBAnalyserProgressCounter_, 0);
    setIntegerParam(ADMBAnalyserTotalProgress_, totSteps);
    setDoubleParam(ADMBAnalyserAcquireTime_, 0);
    setDoubleParam(ADMBAnalyserScanTime_, 0);
    setIntegerParam(TotSteps, totSteps);
    DEBUG(4, "Acquisition parameters: steps=" << (mode == "Swept" ? numSteps : 1)
          << ", scans=" << numScans << ", totSteps=" << totSteps);
    callParamCallbacks();
}


// Helper method: Handle terminal and watchdog conditions when the frame index is unchanged.
// Called from the acquisition polling loop when receivedIndex == lastIndex.
//
// Conditions handled:
//   - Swept mode terminal: LabVIEW STANDBY at last valid index (totSteps-1) with all scans done.
//   - Fixed/Dither terminal: LabVIEW STANDBY at final index (totSteps) with all scans done
//     (fast-completion path — intermediate frames were never observed by the driver).
//   - Swept watchdog: LabVIEW stuck in STANDBY at the initialisation sentinel (-1033),
//     indicating the acquisition was aborted on the LabVIEW side.
void ADMBAnalyser::handleUnchangedIndexConditions(
        int receivedIndex, int totSteps, int acquisitionState, int receivedActScan,
        int numScans, std::string &mode,
        int &previousScanNumber, int currentScanNumber,
        int &stuckSentinelCount, int &acquire,
        bool labviewReady)
{
    DEBUG(5, "ADMBAnalyser::handleUnchangedIndexConditions() has been called.");
    DEBUG(4, "Received image index is unchanged, Labview data frame hasn't updated yet.");

    // Suppress terminal and watchdog checks until LabVIEW has confirmed it is running
    // the new acquisition (actScans reset to 0).  Before that point any matching index
    // or state values are stale leftovers from the previous acquisition; acting on them
    // would prematurely end the acquisition before it has begun.
    if (!labviewReady) {
        DEBUG(2, "Suppressing terminal/watchdog check: LabVIEW not yet confirmed ready (actScans not 0).");
        return;
    }

    // Terminal condition for swept mode: LabVIEW returns to STANDBY
    // (State=0) at the last valid frame index (totSteps-1) with all
    // requested scans completed (actScans == numScans).
    // LabVIEW indices are 0-based so the final index is totSteps-1,
    // not totSteps.  Once this triple condition is seen in the
    // unchanged-index path, the acquisition is complete.
    if (mode == "Swept" && numScans > 0 &&
        receivedIndex == totSteps - 1 &&
        acquisitionState == 0 &&
        receivedActScan >= numScans) {
        DEBUG(1, "Swept acquisition complete: LabVIEW STANDBY at last index "
              << receivedIndex << " (totSteps=" << totSteps
              << "), actScans=" << receivedActScan);
        // Align scan counters so the end-of-acquisition check fires
        // on the very next loop iteration.
        previousScanNumber = currentScanNumber;
    }
    // Terminal condition for Fixed/Dither/FixedTrigd modes: the acquisition
    // completed so fast that the C++ side never observed intermediate frames.
    // LabVIEW is already in STANDBY at the final index with all scans done.
    // This is the non-Swept equivalent of the Swept terminal condition above.
    else if (mode != "Swept" && numScans > 0 &&
             receivedIndex == totSteps &&
             acquisitionState == 0 &&
             receivedActScan >= numScans) {
        DEBUG(1, "Fixed/Dither acquisition complete: LabVIEW STANDBY at final index "
              << receivedIndex << " (totSteps=" << totSteps
              << "), actScans=" << receivedActScan);
        previousScanNumber = currentScanNumber;
    }
    // Watchdog: if LabVIEW reports standby (State=0) while the index is
    // still at the swept-mode initialization sentinel, the acquisition has
    // been aborted on the LabVIEW side (typically because the data-port
    // TCP connection was stale).
    else if (mode == "Swept" && receivedIndex == -1033 && acquisitionState == 0) {
        stuckSentinelCount++;
        if (stuckSentinelCount > 50) {
            DEBUG(0, "Swept acquisition aborted: LabVIEW stuck in standby at sentinel index -1033."
                  " Data port may have been stale — check connectData() reconnection.");
            setIntegerParam(ADAcquire, 0);
            setIntegerParam(ADStatus, ADStatusError);
            setStringParam(ADStatusMessage, "ERROR: LabVIEW swept acq aborted (data port stale?)");
            acquire = 0;
        }
    } else {
        stuckSentinelCount = 0;
    }
}


// Helper method: Process a newly changed frame index from LabVIEW.
// Called from the acquisition polling loop when receivedIndex != lastIndex.
//
// Returns true  — the outer while(1) loop should 'continue' to the next iteration
//                  (frame was filtered out, not ready yet, or readiness signal consumed).
// Returns false — processing completed normally (or ended in error with acquire set to 0).
//
// Responsibilities:
//   - Gate on labviewReady: discard stale frames until LabVIEW resets actScans to 0,
//     confirming the new acquisition is live (all modes).
//   - Guard against processing the final frame before LabVIEW's completion flag is ready.
//   - Delegate index validation and pre-image handling to processReceivedImageIndex().
//   - Trigger the data read via getAcquisitionImage() + handleImageDataReading().
//   - Update lastIndex and emit summary diagnostics.
bool ADMBAnalyser::processNewIndex(
        bool &labviewReady, int &lastIndex, int &currentIndex, int &nextIndex,
        int receivedIndex, int totSteps, int acquisitionState, int receivedActScan,
        int numScans, std::string &mode, int numSteps, int imageMode, int numImages,
        int &currentScanNumber, int &previousScanNumber,
        int &currentScanStepNumber, int &currentPreImage, int &totPreImages,
        int &imageAcqCounter, int &acquire)
{
    DEBUG(5, "ADMBAnalyser::processNewIndex() has been called.");
    DEBUG(2, "Image index has been updated; index " << receivedIndex << " has been received.");
    DEBUG(3, "\treceivedIndex=" << receivedIndex << ", currentIndex=" << currentIndex << ", lastIndex=" << lastIndex);
    DEBUG(3, "Acquisition loop: activeScan=" << receivedActScan << ", imageIndex=" << receivedIndex << ", statusFlag=" << acquisitionState);

    // In Fixed/Dither/FixedTrigd modes LabVIEW emits a stats header with index=0 as an
    // acquisition-start readiness signal — not a data frame.  Consume it unconditionally
    // so it is discarded regardless of whether labviewReady was already set true by
    // waitForLabViewActScansReset() (in which case the index=0 check inside the gate
    // below is never reached).
    if (mode != "Swept" && receivedIndex == 0) {
        DEBUG(2, "Consuming index-0 LabVIEW readiness signal (Fixed/Dither mode).");
        lastIndex = 0;
        return true;
    }

    // Gate on LabVIEW readiness for Fixed/Dither/FixedTrigd modes.
    // LabVIEW always resets actScans to 0 at the start of a new acquisition before
    // incrementing it, making it a reliable, exposure-time-independent readiness signal.
    // This replaces the former index-0 gate, which could be missed when the data socket
    // was slow to initialise on IOC startup (causing the index-0 frame to arrive before
    // the first successful poll).
    if (!labviewReady && mode != "Swept") {
        if (receivedActScan == 0) {
            DEBUG(1, "LabVIEW ready: actScans reset to 0, new acquisition is live.");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            if (receivedIndex == 0) {
                // Index 0 is a readiness signal in Fixed/Dither mode, not a data frame.
                // Consume it and re-poll for the first real frame (index 1).
                lastIndex = 0;
                return true;
            }
            // Index is already a valid data frame (e.g. fast acquisition where actScans=0
            // and index>=1 arrive in the same poll): fall through to process it.
        } else if (acquisitionState == 0 && receivedActScan >= numScans && receivedIndex == totSteps) {
            // Fast-completed acquisition: LabVIEW finished all scans before the driver
            // observed actScans=0.  Only the final frame is still in the header slot.
            DEBUG(1, "Fast-completed acquisition detected: LabVIEW finished all "
                  << numScans << " scan(s) before actScans=0 was observed (actScans=" << receivedActScan
                  << "). Recovering data for final frame " << receivedIndex
                  << "; preceding frame(s) are unavailable.");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            // Do NOT return — fall through to process this frame's image data.
        } else if (!prevAcquisitionLive_) {
            // No previous acquisition was ever live on the data port (e.g. first
            // acquisition after IOC start), so there are no stale frames from a prior
            // run to guard against.  LabVIEW may have omitted the actScans=0 reset
            // because the data port was not yet synchronised at startup.
            // Bypass the actScans=0 gate and treat this frame as live data.
            // Frame 0 (the normal readiness signal) was missed but currentIndex is
            // already 1 in Fixed/Dither mode, so processing starts correctly.
            DEBUG(3, "Bypassing actScans=0 gate: no prior acquisition was active "
                  << "(first run after IOC start).");
            DEBUG(2, "Processing frame " << receivedIndex
                  << " directly (actScans=" << receivedActScan << ").");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            // Do NOT return — fall through to process this frame.
        } else {
            // Stale header from the previous acquisition: discard it.
            DEBUG(2, "Ignoring stale frame with index " << receivedIndex
                  << " from previous acquisition (LabVIEW not yet ready, actScans=" << receivedActScan << ").");
            lastIndex = receivedIndex;
            return true;
        }
    }

    // Gate on LabVIEW readiness for Swept mode.
    // The same actScans=0 reset signals a new acquisition.  Negative frame indices
    // (pre-images) are also an unambiguous readiness signal: they can only arrive
    // after START, so they confirm the new acquisition is live even before actScans
    // advances.  Swept last-frame index is totSteps-1 (0-based), unlike Fixed/Dither
    // where it is totSteps (1-based).
    if (!labviewReady && mode == "Swept") {
        if (receivedActScan == 0) {
            DEBUG(1, "LabVIEW ready (Swept): actScans reset to 0, new acquisition is live.");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            // Fall through — frame may be a pre-image or the first real frame (index 0).
        } else if (receivedIndex < 0) {
            // Pre-image: a negative index can only appear in a new acquisition.
            DEBUG(1, "LabVIEW ready (Swept): pre-image index " << receivedIndex
                  << " confirms new acquisition is live.");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            // Fall through to process the pre-image normally.
        } else if (acquisitionState == 0 && receivedActScan >= numScans && receivedIndex == totSteps - 1) {
            // Fast-completed Swept acquisition: LabVIEW finished all scans before the
            // driver observed actScans=0.  Only the last frame is still in the header.
            DEBUG(1, "Fast-completed Swept acquisition detected: LabVIEW finished all "
                  << numScans << " scan(s) before actScans=0 was observed (actScans=" << receivedActScan
                  << "). Recovering data for final frame " << receivedIndex
                  << "; preceding frame(s) are unavailable.");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            // Do NOT return — fall through to process this frame's image data.
        } else if (!prevAcquisitionLive_) {
            // First acquisition after IOC start: no stale frames from a prior run.
            DEBUG(3, "Bypassing actScans=0 gate for Swept mode: no prior acquisition was active "
                  << "(first run after IOC start).");
            DEBUG(2, "Processing Swept frame " << receivedIndex
                  << " directly (actScans=" << receivedActScan << ").");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            // Do NOT return — fall through to process this frame.
        } else {
            // Stale header from the previous Swept acquisition: discard it.
            DEBUG(2, "Ignoring stale Swept frame with index " << receivedIndex
                  << " from previous acquisition (LabVIEW not yet ready, actScans=" << receivedActScan << ").");
            lastIndex = receivedIndex;
            return true;
        }
    }

    // If the final-frame index is visible but the LabVIEW state flag is not
    // yet ready, do not process it — just re-poll on the next iteration.
    // Critically this check must happen BEFORE processReceivedImageIndex so
    // that currentIndex / nextIndex are never mutated by the skip-frame
    // handling inside that function.  Without this guard, a stale frame
    // left in the LabVIEW cache from the previous acquisition (which carries
    // the last sequence's final index combined with a non-ready state flag)
    // would corrupt currentIndex at the very start of a new sequence,
    // causing all real intermediate frames to be misclassified and ignored.
    if ((receivedIndex == totSteps) && (acquisitionState)) {
        DEBUG(3, "Final image data but A1Soft completion flag not ready.");
        // Do NOT update lastIndex so the next poll re-enters this block
        // and reads the frame once acquisitionState drops to 0.
        return true;
    }

    // LabVIEW actScan timing bug: the last frame of each Swept scan may report a
    // stale (lower-than-expected) positive index because the actScan counter hasn't
    // updated yet (e.g. index 19 instead of 39 in a 5-scan × 20-step run).
    // Leave lastIndex unchanged and re-poll: updating it to the stale value would
    // make the guard (receivedIndex == lastIndex + numSteps) fire spuriously on the
    // correct index next poll, silently dropping that frame's image data.
    if (mode == "Swept" && receivedIndex >= 0 && receivedIndex < currentIndex) {
        DEBUG(2, "LabVIEW actScan timing shift: received index " << receivedIndex
              << ", expected " << currentIndex
              << " — stale frame index, re-polling for correct index.");
        return true;
    }

    // Physical upper bound on how many real steps LabVIEW could have completed so far,
    // used to detect a stale leftover frame from the previous acquisition (see
    // processReceivedImageIndex). Generous +50 margin absorbs polling/JSON overhead.
    epicsTimeStamp nowTime;
    epicsTimeGetCurrent(&nowTime);
    double elapsedSinceStart = epicsTimeDiffInSeconds(&nowTime, &acquireStart_);
    int exposureMs = getEAParam("frames")->getIntValue();
    if (exposureMs < 1) exposureMs = 1;
    int maxPlausibleIndex = (int)((elapsedSinceStart * 1000.0 / exposureMs) + 50);

    // Process received image index (validation, pre-image handling, error recovery)
    if (processReceivedImageIndex(receivedIndex, currentIndex, nextIndex, lastIndex,
                                  currentScanNumber, currentPreImage, totPreImages,
                                  numSteps, mode, acquisitionState, maxPlausibleIndex) == asynSuccess) {
        if (!getAcquisitionImage()) {
            // Try to read and process image data
            if (handleImageDataReading(currentIndex, receivedIndex, imageMode, numSteps, numScans,
                                       totSteps, mode, currentScanNumber, previousScanNumber,
                                       currentScanStepNumber, imageAcqCounter) == asynSuccess) {
                // Advance currentIndex based on what the data socket actually provided.
                // When stats report a pre-image but the data socket still holds the last
                // real frame of the previous scan, processReceivedImageIndex sets
                // nextIndex = currentIndex (the pre-image sentinel).  Using nextIndex here
                // would leave currentIndex stale, making scan N+1's first real frame appear
                // higher-than-expected and triggering the scan-boundary error-recovery path
                // (which then fires the A1Soft-completion guard and drops the frame).
                // Using receivedIndex+1 (the data-socket value after asynDataWriteRead)
                // ensures currentIndex advances correctly whenever a real frame was read.
                // In all other cases (normal, skip, scan-boundary recovery) nextIndex equals
                // receivedIndex+1 anyway so this change is transparent.
                if (nextIndex == currentIndex && receivedIndex >= 0) {
                    // Pre-image stats path, but data socket delivered a real frame.
                    currentIndex = receivedIndex + 1;
                } else {
                    currentIndex = nextIndex;
                }
                callParamCallbacks();
                jg->refresh();
            } else {
                DEBUG(0, "Failed to retrieve the image, breaking out of the acquisition");
                setIntegerParam(ADAcquire, 0);
                acquire = 0;
            }
            callParamCallbacks();
        }
    }

    lastIndex = receivedIndex;
    DEBUG(3, "Latest acquisition scan parameters:");
    DEBUG(3, "\tnumSteps=" << numSteps << ", currentIndex=" << currentIndex << ", receivedIndex=" << receivedIndex);
    DEBUG(3, "\tnumScans=" << numScans << ", previousScanNumber=" << previousScanNumber << ", currentScanNumber=" << currentScanNumber);
    DEBUG(3, "\tnumImages=" << numImages << ", imageAcqCounter=" << imageAcqCounter);

    return false;
}


// Pre-poll helper: wait for LabVIEW to confirm the new acquisition is live.
//
// LabVIEW always resets actScans to 0 before starting a new acquisition, making
// it a reliable, exposure-time-independent readiness signal.  Polling for this
// reset here — before the main GET_ACQ_STATS loop begins — avoids the race
// condition where a fast acquisition (< 100 ms frames) advances actScans past 0
// before the driver first polls, causing the in-loop gate to discard live frames
// as stale.
//
// On success sets labviewReady=true and prevAcquisitionLive_=true and returns true.
// On timeout returns false so the fallback gate in processNewIndex() remains active.
bool ADMBAnalyser::waitForLabViewActScansReset(bool &labviewReady)
{
    DEBUG(5, "ADMBAnalyser::waitForLabViewActScansReset() has been called.");

    // Poll 'actScans' directly via a JSON GET on the control port.
    // This is lighter than GET_ACQ_STATS + data-port read: only the one
    // parameter we actually need is fetched, and the data port is not touched.
    //
    // Fast-completion (actScans already == numScans) is deliberately NOT checked
    // here: via control-port GET, actScans could be a stale value left by
    // stopAcquisition() from the previous run.  The existing 3-condition
    // fast-completion fallback in processNewIndex() handles that case correctly.
    const double TIMEOUT_S = 2.0;
    epicsTimeStamp startTime, currentTime;
    epicsTimeGetCurrent(&startTime);
    int pollCount = 0;

    std::vector<std::string> params;
    params.push_back("actScans");

    DEBUG(1, "Pre-poll: waiting for LabVIEW to confirm acquisition start (actScans reset to 0).");

    while (true) {
        epicsTimeGetCurrent(&currentTime);
        if (epicsTimeDiffInSeconds(&currentTime, &startTime) >= TIMEOUT_S) {
            DEBUG(1, "Pre-poll: timeout after " << pollCount
                  << " poll(s) without observing actScans=0 — proceeding with fallback gate.");
            return false;
        }

        std::string jsonGet(jg->get(params));
        asynStatus st = asynWriteRead(jsonGet.c_str(), EA_MAX_STRING);
        pollCount++;

        if (st != asynSuccess) {
            DEBUG(1, "Pre-poll: GET actScans failed (status=" << st
                  << ") — proceeding with fallback gate.");
            return false;
        }

        int actScans = getEAParam("actScans")->getIntValue();
        DEBUG(3, "Pre-poll " << pollCount << ": actScans=" << actScans);

        if (actScans == 0) {
            DEBUG(1, "Pre-poll: LabVIEW confirmed ready (actScans=0) after "
                  << pollCount << " poll(s).");
            labviewReady = true;
            prevAcquisitionLive_ = true;
            return true;
        }
    }
}


// ============================================================================
// Task entry points
// ============================================================================

void ADMBAnalyser::ADMBAnalyserTask()
/**
 * Main acquisition state-machine loop.  Waits for a start command, initialises
 * acquisition parameters, then polls LabVIEW for new image frames until the
 * acquisition completes or is aborted.
 *
 * The bulk of the per-frame processing is delegated to helper methods:
 *   initAcquisitionParameters()      — initialise mode/step/scan counters and EPICS params
 *   handleMultiImageSequence()       — detect and action image-completion events
 *   processNewIndex()                — process a freshly changed frame index
 *   handleUnchangedIndexConditions() — detect terminal and watchdog conditions
 */
{
    DEBUG(1, "ADMBAnalyserTask running...");
    epicsTimeStamp timeStamp;
    epicsTimeGetCurrent(&timeStamp);
    int status = asynSuccess;
    int acquire, pauseAcquire, currentIndex, nextIndex, receivedIndex, acquisitionState, receivedActScan;
    int lastIndex = -1033;      // same value as the one hardcoded in Labview to signal the sweep scan initialisation
    int arrayCounter = 0;
    int imageAcqCounter = 0;
    int imageCounter = 0;
    int imageMode, numImages;
    int numSteps = 0;
    int numScans = 0;
    int totSteps = 0;
    int totPreImages = 0;
    int currentPreImage = 0;
    int currentScanNumber = 0;
    int previousScanNumber = 0;
    int currentScanStepNumber = 0;
    int abortAfterScan = 0;
    int abortScanNumber = 0;
    int stuckSentinelCount = 0;        // watchdog: consecutive polls seeing -1033 with State=0
    std::string mode = "";
    bool labviewReady = false;  // true once LabVIEW resets actScans to 0, signalling a new acquisition is live

    while (firstConnect_) {
        status = epicsEventWaitWithTimeout(stopEventId_, 1);
    }

    currentIndex = 0;
    this->lock();

    while (1) {
        getIntegerParam(ADAcquire, &acquire);
        getIntegerParam(ADMBAnalyserPauseAcq_, &pauseAcquire);

        // -------------------------------------------------------------------
        // Idle branch: reset all state and block until a start command arrives.
        // -------------------------------------------------------------------
        if (!acquire) {
            // Reset the paused state in case the previous acquisition had been paused
            status |= setIntegerParam(ADMBAnalyserPauseAcq_, 0);
            jg->reset_image_index();
            setEAParam("actScans", 0);
            receivedActScan = 0;
            acquisitionState = 0;
            currentIndex = 0;
            receivedIndex = 0;
            totPreImages = 0;
            currentPreImage = 0;
            previousScanNumber = 0;
            currentScanNumber = 0;
            currentScanStepNumber = 0;
            imageAcqCounter = 0;
            imageCounter = 0;
            stuckSentinelCount = 0;
            last_scan_ = false;
            setIntegerParam(ADMBAnalyserImageIndex_, 0);

            if (!status) {
                setStringParam(ADStatusMessage, "Waiting for the acquire command");
                setIntegerParam(ADAcquire, 0);
                int adstatus;
                getIntegerParam(ADStatus, &adstatus);
                if (adstatus != ADStatusAborted && adstatus != ADStatusError) {
                    setIntegerParam(ADStatus, ADStatusIdle);
                }
            }

            // Wait for a semaphore that is given when the acquisition is started.
            this->unlock();
            callParamCallbacks();
            DEBUG(3, "Waiting for the acquisition to be started...");
            status = epicsEventWait(this->startEventId_);
            DEBUG(1, "Start of the acquisition has been triggered...");
            currentScanNumber++;
            abortScanNumber = -1;

            // Record the start time of a scan
            epicsTimeGetCurrent(&scanStart_);
            epicsTimeGetCurrent(&acquireStart_);

            // Flush the data channel (called without the driver lock since it may
            // block for up to one data-port timeout waiting for stale data to drain).
            DEBUG(2, "Flushing stale data from socket");
            this->flushData();

            // Acquire the driver lock for all parameter operations and the START command.
            this->lock();
            setIntegerParam(ADMBAnalyserProgressPct_, 0);
            setIntegerParam(ADMBAnalyserPreProgress_, 0);
            setIntegerParam(ADMBAnalyserStepNumber_, 0);
            setIntegerParam(ADMBAnalyserScanNumber_, 0);
            setIntegerParam(ADMBAnalyserCompletedScans_, 0);
            setIntegerParam(ADMBAnalyserAbortAfterScan_, 0);

            // Initialise mode, index counters, and EPICS parameters before sending START.
            // All getEAParam() reads are in-memory (no network round-trip) so this adds
            // no measurable latency between the START ACK and the first stats poll.
            initAcquisitionParameters(mode, numSteps, numScans, totSteps,
                                      currentIndex, lastIndex, currentScanStepNumber,
                                      imageAcqCounter, imageCounter, currentScanNumber,
                                      totPreImages);

            setEnergyScales();

            // Trigger the Labview application to start.  All driver state is already
            // set above, so the polling loop can begin the instant the ACK is received.
            DEBUG(1, "Sending start to LabVIEW application");
            if (!startAcquisition()) {
                setIntegerParam(ADAcquire, 1);
                setIntegerParam(ADStatus, ADStatusAcquire);
                labviewReady = false;
            } else {
                setIntegerParam(ADAcquire, 0);
                setIntegerParam(ADStatus, ADStatusError);
                setStringParam(ADStatusMessage, "ERROR: Could not start acquisition");
                callParamCallbacks();
                DEBUG(0, "Start acquisition failed, reverting to idle mode.");
                continue;
            }

            DEBUG(1, "Start acquisition complete, entering data loop");

            // Give LabVIEW time to prime its data port before the first poll.
            // Increase ADMBAnalyser_ACQ_START_DELAY (seconds) to test this.
            double acqStartDelay;
            getDoubleParam(ADMBAnalyserAcqStartDelay_, &acqStartDelay);
            if (acqStartDelay > 0.0) {
                DEBUG(1, "Startup delay: waiting " << acqStartDelay << " s for LabVIEW to initialise data streaming.");
                this->unlock();
                epicsThreadSleep(acqStartDelay);
                this->lock();
            }
        }

        // -------------------------------------------------------------------
        // Acquiring branch: poll LabVIEW for new frames and update counters.
        // -------------------------------------------------------------------
        else {
            if (!pauseAcquire && ADMBAnalyserParamsInstantiated_) {
                // Refresh numScans from the EAVariable in case it was changed mid-acquisition.
                // totSteps must be kept consistent so that all terminal conditions
                // (handleUnchangedIndexConditions, processNewIndex) and the scan counter
                // cap in advanceAcquisitionCounters all use the updated value.
                {
                    int newNumScans = getEAParam("numScans")->getIntValue();
                    if (newNumScans != numScans) {
                        DEBUG(1, "numScans updated mid-acquisition: " << numScans << " -> " << newNumScans);
                        numScans = newNumScans;
                        totSteps = (mode == "Swept") ? numScans * numSteps : numScans;
                        setIntegerParam(ADMBAnalyserTotalProgress_, totSteps);
                        setIntegerParam(TotSteps, totSteps);
                    }
                }

                setStringParam(ADStatusMessage, "Acquiring data...");
                DEBUG(2, "Acquiring data... attempting to read image index " << currentIndex);
                DEBUG(2, "\tprevious scan=" << previousScanNumber << ", current scan=" << currentScanNumber << ", current scan step=" << currentScanStepNumber);
                DEBUG(2, "\timage counter=" << imageCounter << ", acquisition counter=" << imageAcqCounter << ", array counter=" << arrayCounter);

                // Check if a full image (or image sequence) has just completed.
                if (handleMultiImageSequence(acquire, imageCounter, numImages, imageMode,
                                             numScans, previousScanNumber, currentScanNumber,
                                             currentIndex, lastIndex, receivedIndex,
                                             currentPreImage, imageAcqCounter, mode,
                                             labviewReady))
                    continue;

                callParamCallbacks();

                // Pre-poll: for all acquisition modes, wait for LabVIEW to confirm
                // the new acquisition is live (actScans reset to 0) before issuing the first
                // GET_ACQ_STATS of the data loop.  This covers both the initial startAcquisition()
                // (which sets labviewReady=false) and multi-image restarts (where
                // handleMultiImageSequence() also sets labviewReady=false).
                // On timeout the fallback gate inside processNewIndex() remains active.
                if (!labviewReady) {
                    if (waitForLabViewActScansReset(labviewReady)) {
                        // The control-port actScans==0 confirmation only guarantees LabVIEW
                        // has reset its own state; it says nothing about what is still sitting
                        // unread in the data-port socket buffer. Any bytes queued there at this
                        // point were necessarily sent before the reset (separate TCP connection,
                        // FIFO), i.e. stale trailing frame(s) from the previous acquisition.
                        // Without this flush, such a stale frame can be misidentified as a
                        // fast-completed new acquisition (same numSteps/numScans as the previous
                        // run) and its stale image data gets reprocessed as if it were new,
                        // producing duplicate images across consecutive script iterations.
                        this->unlock();
                        this->flushData();
                        this->lock();
                    }
                }

                // Poll LabVIEW for new frame data if the acquisition is still running.
                if (acquire) {
                    DEBUG(4, "Acquisition on-going, waiting to receive image from the Labview application.");
                    if (!getAcquisitionStats()) {
                        // Read image data statuses
                        status = readAcquisitionStats(acquisitionState, receivedIndex, receivedActScan);

                        if (!status) {
                            // Raw LabVIEW-reported index (pre-images included, before any
                            // skip/staleness validation) so users can monitor swept-mode
                            // pre-frame progress and detect LabVIEW getting stuck.
                            setIntegerParam(ADMBAnalyserImageIndex_, receivedIndex);

                            if (receivedIndex != lastIndex) {
                                // A new frame index is available — validate and process it.
                                if (processNewIndex(labviewReady, lastIndex, currentIndex, nextIndex,
                                                    receivedIndex, totSteps, acquisitionState, receivedActScan,
                                                    numScans, mode, numSteps, imageMode, numImages,
                                                    currentScanNumber, previousScanNumber,
                                                    currentScanStepNumber, currentPreImage, totPreImages,
                                                    imageAcqCounter, acquire))
                                    continue;
                            } else {
                                // Index unchanged — check for terminal and watchdog conditions.
                                handleUnchangedIndexConditions(receivedIndex, totSteps, acquisitionState,
                                                               receivedActScan, numScans, mode,
                                                               previousScanNumber, currentScanNumber,
                                                               stuckSentinelCount, acquire,
                                                               labviewReady);
                            }

                            // Check for abort after scan condition
                            int completedScans;
                            getIntegerParam(ADMBAnalyserCompletedScans_, &completedScans);
                            handleAbortAfterScan(abortAfterScan, abortScanNumber, acquire, mode, completedScans, numScans);

                        } else if (handleAcquisitionStatsError(status) != asynSuccess) {
                            // Error already handled in helper
                        }

                        callParamCallbacks();
                        handleAcquisitionEndSequence(acquire);
                    } else {
                        DEBUG(0, "ERROR: image acquisition status query to Labview has failed.");
                        setIntegerParam(ADAcquire, 0);
                        setIntegerParam(ADStatus, ADStatusError);
                        setStringParam(ADStatusMessage, "ERROR: failed stats command");
                        setIntegerParam(ADMBAnalyserLiveDataEnabled_, 0);
                    }

                    callParamCallbacks();
                }
            }
        }
    }
}


void ADMBAnalyser::ADMBAnalyserLiveDataTask()
{
    DEBUG(1, "ADMBAnalyserLiveDataTask running...");
    int status = asynSuccess;
    int connected;

    while(1) {
        getIntegerParam(ADMBAnalyserConnected_, &connected);
        if (connected) {
            status = asynLiveDataRead();
            if (!status) {
                DEBUG(4, "Live image data read was successful.");
            } else {
                epicsThreadSleep(0.1);
            }
        } else {
            epicsThreadSleep(0.1);
        }
    }
}
