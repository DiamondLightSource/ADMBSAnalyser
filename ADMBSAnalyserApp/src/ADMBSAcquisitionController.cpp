// ADMBSAcquisitionController.cpp
//
// Acquisition state-machine and command member functions of ADMBSAnalyser,
// grouped in a separate translation unit for readability. The class declaration
// remains in ADMBSAnalyser.h; no new class is introduced here.
//
// Task entry points:
//   ADMBSAnalyserTask()          - main acquisition state-machine loop
//   ADMBSAnalyserLiveDataTask()  - live-preview data streaming loop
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
//   processNewIndex()                   - validate and dispatch a newly-changed frame index
//                                          (msgId correlation upstream only ensures the reply
//                                          matches the request, not that its content is current)

#include <iostream>
#include <string>
#include <vector>
#include <epicsTime.h>
#include <epicsThread.h>
#include <epicsEvent.h>
#include "ADMBSAnalyser.h"
#include "AcquisitionCounters.h"

// Fixed, FixedTrigd, and Dither modes share the same frame-index/scan-boundary behaviour
// here, as opposed to Swept; of the four acquisition modes (see AcqModeList), only Swept
// needs different handling throughout this file.
static bool isFixedLikeMode(const std::string &mode)
{
    return mode != "Swept";
}


// ============================================================================
// Acquisition command methods
// ============================================================================

asynStatus ADMBSAnalyser::startAcquisition()
{
    DEBUG(5, "ADMBSAnalyser::startAcquisition() has been called.");

    DEBUG(2, "Starting acquisition...");

    // Reconnect the data port before sending START to LabVIEW.
    // The data socket (port 1235) is otherwise idle between acquisitions and
    // LabVIEW may silently drop it due to an application-level idle timeout.
    // A fresh TCP connection immediately before START ensures LabVIEW is ready
    // to push data headers as soon as GET_ACQ_STATS arrives.
    DEBUG(2, "Reconnecting data port before START to avoid LabVIEW idle-timeout.");
    connectData();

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
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
    DEBUG(3, "Start Acquisition Command: " << cmd);
    haveStartAckTime_ = false;
    status = asynWriteRead(cmd, EA_MAX_STRING);
    if (!status) {
        epicsTimeGetCurrent(&startAckTime_);
        haveStartAckTime_ = true;
    }

    // LabVIEW continues streaming on the live data port during an acquisition,
    // so enable the flag to reflect that live data is active.
    setIntegerParam(ADMBSAnalyserLiveDataEnabled_, 1);
    callParamCallbacks();

    return status;
}


asynStatus ADMBSAnalyser::stopAcquisition()
{
    DEBUG(5, "ADMBSAnalyser::stopAcquisition() has been called.");

    DEBUG(2, "Stopping acquisition...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->stopAcq(jg->currentCommandIndex() + 1));
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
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


asynStatus ADMBSAnalyser::getAcquisitionStats()
{
    DEBUG(5, "ADMBSAnalyser::getAcquisitionStats() has been called.");

    DEBUG(2, "Getting acquisition statuses...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->getAcqStats(jg->currentCommandIndex()+1));
    lastAcqStatsMsgId_ = jg->currentCommandIndex();  // correlated against the response's msgId
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
    DEBUG(3, "Get Acquisition Status Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBSAnalyser::getAcquisitionImage()
{
    DEBUG(5, "ADMBSAnalyser::getAcquisitionImage() has been called.");

    DEBUG(3, "Getting acquisition image...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->getImg(jg->currentCommandIndex()+1));
    lastImgMsgId_ = jg->currentCommandIndex();  // correlated against the response's msgId
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
    DEBUG(3, "Get Image Acquisition Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBSAnalyser::getLastBuffer()
{
    DEBUG(5, "ADMBSAnalyser::getLastBuffer() has been called.");
    DEBUG(2, "Requesting last image buffer held in LabVIEW memory...");

    // Reject a concurrent call while this IOC is driving an acquisition.
    // ADAcquire alone does not establish whether LabVIEW is idle after an IOC restart.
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
    getIntegerParam(ADMBSAnalyserConnected_, &connected);
    getIntegerParam(ADMBSAnalyserDataConnected_, &dataConnected);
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


asynStatus ADMBSAnalyser::detectorOff()
{
    DEBUG(5, "ADMBSAnalyser::detectorOff() has been called.");

    DEBUG(2, "Switching detector off...");

    asynStatus status = asynSuccess;

    // Skip the network round-trip if we already know the detector is off
    if (!detectorIsOn_) {
        DEBUG(3, "DetectorOff skipped — detector already off");
        return status;
    }

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->detectorOff(jg->currentCommandIndex()+1));
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
    DEBUG(3, "Detector Off Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    if (!status)
        detectorIsOn_ = false;

    return status;
}



asynStatus ADMBSAnalyser::startLiveData()
{
    DEBUG(5, "ADMBSAnalyser::startLiveData() has been called.");

    // Check the current state of the Live Acquisition enabled flag
    int liveDataEnabled;
    getIntegerParam(ADMBSAnalyserLiveDataEnabled_, &liveDataEnabled);
    
    asynStatus status = asynSuccess;
    if (!liveDataEnabled) {
        DEBUG(2, "Starting live data...");
        char cmd[EA_MAX_STRING];
        std::string jsonOut(jg->startLiveData(jg->currentCommandIndex() + 1));
        snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
        DEBUG(3, "Start Live Data Command: " << cmd);
        status = asynWriteRead(cmd, EA_MAX_STRING);
        if (!status) {
            setIntegerParam(ADMBSAnalyserLiveDataEnabled_, 1);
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
asynStatus ADMBSAnalyser::processReceivedImageIndex(int receivedIndex, int &currentIndex, int &nextIndex, int &lastIndex,
                                                    int &currentScanNumber, int &currentPreImage, int &totPreImages,
                                                    int numSteps, std::string &mode, int &/*acquisitionState*/)
{
    DEBUG(5, "ADMBSAnalyser::processReceivedImageIndex() has been called.");

    if (receivedIndex < currentIndex) {
        // Check if we are receiving negative frames (pre-images in swept mode)
        if (receivedIndex < 0) {
            DEBUG(4, "Swept mode acquisition: current scan=" << currentScanNumber << ", current pre-image=" << receivedIndex);
            // Update the total number of pre-images making up the current scan
            if (totPreImages == 0) {
                totPreImages = -receivedIndex;
            }
            // Update the pre-image acquisition progress bar -- except for an index -1 that does
            // not follow another pre-image: LabVIEW can report a transient -1 just before a
            // sweep's last frame, and a stale -1 right after START (lastIndex still the start-up
            // sentinel); either would show PreProgress_RBV at 100% for one poll. A genuine final
            // pre-image -1 follows another pre-image.
            currentPreImage = totPreImages + receivedIndex + 1;
            bool genuinePreImage = (receivedIndex < -1) ||
                                   (lastIndex < 0 && lastIndex != SWEPT_INIT_SENTINEL);
            if (genuinePreImage) {
                int pct = currentPreImage * 100 / totPreImages;
                if (pct < 0)   pct = 0;     // a stale first pre-image index can exceed totPreImages
                if (pct > 100) pct = 100;
                setIntegerParam(ADMBSAnalyserPreProgress_, pct);
                callParamCallbacks();
                DEBUG(2, "Swept mode, acquisition of pre-image " << currentPreImage << " completed.");
            } else {
                DEBUG(2, "Ignoring transient/stale pre-image index -1 (previous index "
                      << lastIndex << ") for pre-progress.");
            }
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

        // A1Soft can report a shifted index at the end of a swept scan.
        if ((currentIndex + 1) % numSteps == 0) {  // last frame of the scan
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
            // Scan numbers are not adjusted here: advanceAcquisitionCounters() derives them
            // from the index of the frame actually read, in every mode.
        }
    }
    else {
        // Case we're interested in: (receivedIndex == currentIndex)
        DEBUG(3, "Expected data frame has been received.");
        nextIndex = currentIndex + 1;
    }

    // Holding back a final frame until LabVIEW reports it ready is done by re-polling in
    // processNewIndex(), before this function is called.
    DEBUG(4, "Scan completion progress: receivedIndex=" << receivedIndex);

    return asynSuccess;
}


// Helper method: Handle multi-image acquisition sequence
// -> tracks image completion
// -> decides whether to continue or stop
// -> re-initializes if multiple images needed
// Returns true if the calling loop should 'continue' (restart failed — abandon
// the current iteration), false otherwise.
bool ADMBSAnalyser::handleMultiImageSequence(int &acquire, int &imageCounter, int &numImages, int &imageMode,
                                            int &numScans, int &previousScanNumber, int &currentScanNumber,
                                            int &currentIndex, int &lastIndex, int &receivedIndex,
                                            int &currentPreImage, int &imageAcqCounter, std::string &mode)
{
    DEBUG(5, "ADMBSAnalyser::handleMultiImageSequence() has been called.");

    if ((previousScanNumber == currentScanNumber) && (numScans != 0)) {
        imageCounter++;
        setIntegerParam(ADNumImagesCounter, imageCounter);
        // All numScans scans of this image are done (completion is derived from the frame
        // index, so it is exact). Publish the final count here as the standby terminal paths
        // do: the stats header that completed the image may not have been able to raise
        // CompletedScans_RBV that far (see boundCompletedScans()).
        setIntegerParam(ADMBSAnalyserCompletedScans_, numScans);

        getIntegerParam(ADImageMode, &imageMode);
        getIntegerParam(ADNumImages, &numImages);
        // Check if acquisition is done or whether acquisition of multiple images is required.
        if ((imageMode == ADImageSingle) ||
            ((imageMode == ADImageMultiple) && (imageCounter >= numImages))) {
            DEBUG(2, "Acquisition succeeded: mode=" << mode << ", " << numImages << " image(s) made of " << previousScanNumber << " scan(s) each.");
            setIntegerParam(ADAcquire, 0);
            setIntegerParam(ADStatus, ADStatusIdle);
            setIntegerParam(ADMBSAnalyserLiveDataEnabled_, 0);
            callParamCallbacks();
            acquire = 0;
        } else {
            // Inform the Labview software to start acquiring again
            DEBUG(2, "Experiment yet incomplete. " << imageCounter << "/" << numImages << " images done, starting acquisition again.");
            currentIndex = (mode == "Swept") ? 0 : 1;
            lastIndex = (mode == "Swept") ? SWEPT_INIT_SENTINEL : -1;  // -1 so index-0 readiness signal passes the guard
            receivedIndex = 0;
            currentPreImage = 0;
            imageAcqCounter = 0;
            previousScanNumber = 0;
            currentScanNumber = 1;
            last_scan_ = false;
            // CompletedScans_RBV only ever increases within an image (processNewIndex()), so
            // restart it for the next image of a Multiple-mode sequence.
            setIntegerParam(ADMBSAnalyserCompletedScans_, 0);
            if (startAcquisition()) {
                setIntegerParam(ADAcquire, 0);
                setIntegerParam(ADStatus, ADStatusError);
                setIntegerParam(ADMBSAnalyserLiveDataEnabled_, 0);
                setStringParam(ADStatusMessage, "ERROR: Could not start acquisition again");
                callParamCallbacks();
                DEBUG(0, "Acquisition failed: mode=" << mode << ", could not restart for image " << imageCounter + 1 << ".");
                return true;  // caller should skip remaining processing for this iteration
            }
            // Same rationale as the initial start: drain any bytes that arrived on the
            // data port between START's ack and now, before the restart's first poll.
            {
                DriverUnlockGuard unlockForIO(this);
                this->flushData();
            }
        }
    }
    return false;
}


// Helper method: Handle errors from acquisition stats query
asynStatus ADMBSAnalyser::handleAcquisitionStatsError(int connectionStatus, const std::string &mode)
{
    DEBUG(5, "ADMBSAnalyser::handleAcquisitionStatsError() has been called.");

    if (connectionStatus == asynTimeout) {
        // Data port timed out: LabVIEW has not pushed the first frame header yet.
        // This is normal at the very start of an acquisition (e.g. frames=50ms exposure).
        // Return success so the acquisition loop keeps polling.
        DEBUG(2, "Data port timeout: LabVIEW frame not ready yet, continuing to poll.");
        return asynSuccess;
    }
    if (connectionStatus != 0) {
        DEBUG(0, "Acquisition failed: mode=" << mode << ", image acquisition status query to Labview has failed.");
        setIntegerParam(ADAcquire, 0);
        setIntegerParam(ADStatus, ADStatusError);
        setStringParam(ADStatusMessage, "ERROR: failed stats command");
        return asynError;
    }
    return asynSuccess;
}


// Helper method: Read acquisition statistics from protocol
asynStatus ADMBSAnalyser::readAcquisitionStats(int &acquisitionState, int &receivedIndex, int &receivedActScan)
{
    DEBUG(5, "ADMBSAnalyser::readAcquisitionStats() has been called.");

    asynStatus status = asynDataStatsWriteRead(&acquisitionState, &receivedIndex, &receivedActScan);
    if (!status) {
        DEBUG(4, "Acquisition running with status=" << acquisitionState << " and image index=" << receivedIndex);
    }
    return status;
}


// Helper method: Handle abort after scan logic
//
// acquire and numScans are intentionally unused: this function stops acquisition directly
// via setIntegerParam(ADAcquire, 0) rather than through the acquire reference. Confirmed
// (by tracing the call site in ADMBSAnalyserTask()) that this is not stale-reference bug:
// the very next call after this one, handleAcquisitionEndSequence(acquire), immediately
// re-reads ADAcquire via getIntegerParam() into the same local variable before using it.
void ADMBSAnalyser::handleAbortAfterScan(int &abortAfterScan, int &abortScanNumber, int &/*acquire*/,
                                        std::string &mode, int completedScans, int /*numScans*/)
{
    DEBUG(5, "ADMBSAnalyser::handleAbortAfterScan() has been called.");

    getIntegerParam(ADMBSAnalyserAbortAfterScan_, &abortAfterScan);

    if (abortAfterScan != 0) {
        if ((mode == "Swept") && (abortScanNumber == -1)) {
            abortScanNumber = completedScans + 1;
            DEBUG(2, "Setting abort current scan number to :" << abortScanNumber);
        } else if (isFixedLikeMode(mode) || (abortScanNumber == completedScans)) {
            DEBUG(1, "Aborting after scan " << completedScans << " - set acquire off");
            DEBUG(2, "Acquisition partially succeeded: mode=" << mode << ", aborted after scan "
                  << completedScans << ", image completed with " << completedScans << " scan(s).");
            setIntegerParam(ADAcquire, 0);
        }
    }
}


// Helper method: Handle image data reading and processing
asynStatus ADMBSAnalyser::handleImageDataReading(AcquisitionFrameState &frameState, int &receivedIndex,
                                                int numSteps, int numScans, int totSteps, std::string &mode)
{
    DEBUG(5, "ADMBSAnalyser::handleImageDataReading() has been called.");

    // A1Soft resets Image32Main to 0 for the last scan in fixed mode (see dataCallback() and
    // documentation/Interface_Improvement_Suggestions.md); flag it here so dataCallback()
    // knows to apply the substract_images() correction.
    if (isFixedLikeMode(mode) && (frameState.currentScanNumber == numScans)) {
        last_scan_ = true;
        DEBUG(4, "Last scan iteration detected.");
    }

    // Read image data if available.
    asynStatus status = asynDataWriteRead(frameState.currentIndex, &receivedIndex);

    // Update the measurement time progress following data reading.
    epicsTimeGetCurrent(&scanCurrent_);
    double time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
    setDoubleParam(ADMBSAnalyserAcquireTime_, time_diff);
    time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
    setDoubleParam(ADMBSAnalyserScanTime_, time_diff);

    // If no error returned from data reading process, then update the acquisition parameters.
    if (!status) {
        DEBUG(2, "Successful data frame read for image index " << receivedIndex << ".");
        // Pre-images (negative index) have been consumed from the socket but must not be
        // counted as real acquisition frames: skip all counter and scan-state updates.
        if (receivedIndex < 0) {
            DEBUG(2, "Pre-image frame (index=" << receivedIndex << ") consumed; skipping counter updates.");

            // Swept: a pre-image after real frames proves the previous scan has finished. If its
            // last frame was missed (frequent with short exposures), the scan boundary would
            // otherwise only be recognised at the next scan's first real frame, leaving
            // CurrentStepNumber_RBV/CurrentScanNumber_RBV on the old scan through all of these
            // pre-images. currentIndex-1 is the last real index this acquisition accepted.
            // Index -1 is excluded: besides being the last pre-image (by which time the first
            // pre-image has long since marked the boundary), LabVIEW can report a transient -1
            // just before a sweep's last frame, which would otherwise mark the scan complete one
            // frame early.
            if (mode == "Swept" && receivedIndex < -1 &&
                frameState.imageAcqCounter > 0 && frameState.currentScanStepNumber != -1) {
                AcquisitionCounterState counters = { frameState.imageAcqCounter, frameState.currentScanNumber,
                                                     frameState.previousScanNumber, frameState.currentScanStepNumber };
                bool newlyCompleted = markSweptScanBoundary(counters, numScans, numSteps, frameState.currentIndex - 1);
                frameState.previousScanNumber    = counters.previousScanNumber;
                frameState.currentScanNumber     = counters.currentScanNumber;
                frameState.currentScanStepNumber = counters.currentScanStepNumber;
                if (newlyCompleted) {
                    DEBUG(2, "Scan " << frameState.previousScanNumber << " completed (last frame missed; "
                          << "detected from pre-image " << receivedIndex << ").");
                    // Same timing side effects as a normally-detected boundary, except
                    // PreProgress_RBV, which processReceivedImageIndex() has just set for this
                    // very pre-image.
                    setDoubleParam(ADMBSAnalyserLastScanTime_, time_diff);
                    epicsTimeGetCurrent(&scanStart_);
                    detectorIsOn_ = true;
                }
                setIntegerParam(ADMBSAnalyserStepNumber_, frameState.currentScanStepNumber);
                setIntegerParam(ADMBSAnalyserScanNumber_, frameState.currentScanNumber);
            }
            return asynSuccess;
        }

        // Index used for the Swept scan/step derivation. receivedIndex is now the data frame's
        // own index, which is normally the stats index or one ahead (LabVIEW can move on between
        // GET_ACQ_STATS and GET_IMAGE), and can be the previous scan's last frame re-delivered
        // during pre-images. Anything outside [currentIndex-1, currentIndex+1] is untrustworthy
        // (such as LabVIEW's index shifted by a whole scan, see processReceivedImageIndex()), so
        // clamp to that window.
        int frameIndex = receivedIndex;
        if (frameIndex > frameState.currentIndex + 1) {
            DEBUG(1, "Data frame index " << receivedIndex << " too far ahead of expected "
                  << frameState.currentIndex << "; using expected index for scan/step counters.");
            frameIndex = frameState.currentIndex;
        } else if (frameIndex < frameState.currentIndex - 1) {
            frameIndex = frameState.currentIndex - 1;
        }
        // Only the stats path (which waits for state 0 at the final index, see processNewIndex())
        // may complete a finite acquisition: a data frame one ahead of the stats index that is the
        // final frame may still be "moving", and completing on it would end the acquisition
        // without publishing the final image.
        {
            const int finalIndex = (mode == "Swept") ? totSteps - 1 : totSteps;
            if (totSteps > 0 && frameIndex == finalIndex && frameState.currentIndex < frameIndex) {
                frameIndex = frameState.currentIndex;
            }
        }

        // Advance the pure counters (no EPICS side-effects).
        AcquisitionCounterState counters = { frameState.imageAcqCounter, frameState.currentScanNumber,
                                             frameState.previousScanNumber, frameState.currentScanStepNumber };
        bool scanCompleted = advanceAcquisitionCounters(counters, numScans, numSteps, frameIndex, mode);

        // Write back to caller variables.
        frameState.imageAcqCounter       = counters.imageAcqCounter;
        frameState.previousScanNumber    = counters.previousScanNumber;
        frameState.currentScanNumber     = counters.currentScanNumber;
        frameState.currentScanStepNumber = counters.currentScanStepNumber;

        // Update EPICS parameters.
        // ProgressCounter_RBV/NumExposuresCounter_RBV: frames actually processed by the driver
        // (deliberately shows how many frames are missed). ProgressPct_RBV: LabVIEW's
        // position in the acquisition, from the frame index (Swept 0-based, Fixed-like 1-based),
        // so it reaches 100% however many frames were missed.
        setIntegerParam(ADNumExposuresCounter, frameState.imageAcqCounter);
        if (totSteps > 0) {
            int framesDone = (mode == "Swept") ? frameIndex + 1 : frameIndex;
            if (framesDone < 0)        framesDone = 0;
            if (framesDone > totSteps) framesDone = totSteps;
            setIntegerParam(ADMBSAnalyserProgressPct_, (int)((long long)framesDone * 100 / totSteps));
        }
        setIntegerParam(ADMBSAnalyserProgressCounter_, frameState.imageAcqCounter);

        // Check if the current scan has completed
        if (scanCompleted) {
            setDoubleParam(ADMBSAnalyserLastScanTime_, time_diff);
            epicsTimeGetCurrent(&scanStart_);
            setIntegerParam(ADMBSAnalyserPreProgress_, 0);
            // LabVIEW automatically reapplies detector voltages after each scan
            // completes (ready for the next scan or the end of the acquisition),
            // so the detector is on again from this point.
            detectorIsOn_ = true;
        }

        setIntegerParam(ADMBSAnalyserStepNumber_, frameState.currentScanStepNumber);
        setIntegerParam(ADMBSAnalyserScanNumber_, frameState.currentScanNumber);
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
void ADMBSAnalyser::handleAcquisitionEndSequence(int &acquire)
{
    DEBUG(5, "ADMBSAnalyser::handleAcquisitionEndSequence() has been called.");

    getIntegerParam(ADAcquire, &acquire);
    if (!acquire) {
        DEBUG(2, "Acquisition loop - stopAcquisition() called");
        stopAcquisition();
        setIntegerParam(ADMBSAnalyserLiveDataEnabled_, 0);
        callParamCallbacks();
        epicsEventSignal(this->stopEventId_);
    }
}


// Helper method: Initialise mode-specific acquisition parameters before sending START.
// Reads numSteps/numScans/acqMode from the EAVariable map, computes totSteps and the
// starting index values, then pushes the initial values to all relevant EPICS params.
void ADMBSAnalyser::initAcquisitionParameters(
        std::string &mode, int &numSteps, int &numScans, int &totSteps,
        int &currentIndex, int &lastIndex, int &currentScanStepNumber,
        int imageAcqCounter, int imageCounter, int currentScanNumber,
        int &totPreImages)
{
    DEBUG(5, "ADMBSAnalyser::initAcquisitionParameters() has been called.");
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
    if (isFixedLikeMode(mode)) {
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
        lastIndex = SWEPT_INIT_SENTINEL;  // Reset to sentinel so the init signal from LabVIEW is not mistaken for a new frame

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

    // From here on, TotSteps_RBV is driver-owned; stop letting raw LabVIEW 'totSteps'
    // updates (different semantics per mode) overwrite it via updateParameters().
    totStepsSeeded_ = true;

    setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
    setIntegerParam(ADNumImagesCounter, imageCounter);
    setIntegerParam(ADMBSAnalyserScanNumber_, currentScanNumber);
    // Push the mode's starting step number now (-1 for Swept) so CurrentStepNumber_RBV
    // already reads -1 while the first scan's pre-images are being consumed; otherwise it
    // stays at the idle-branch reset value of 0 until the first real frame is processed,
    // since pre-image frames don't go through the normal counter-update path.
    setIntegerParam(ADMBSAnalyserStepNumber_, currentScanStepNumber);
    setIntegerParam(ADMBSAnalyserProgressCounter_, 0);
    setIntegerParam(ADMBSAnalyserTotalProgress_, totSteps);
    // Reset all three timing readbacks (TotalTime_RBV, ScanTime_RBV, LastScanTime_RBV) so a
    // new measurement never starts out showing the previous measurement's values.
    setDoubleParam(ADMBSAnalyserAcquireTime_, 0);
    setDoubleParam(ADMBSAnalyserScanTime_, 0);
    setDoubleParam(ADMBSAnalyserLastScanTime_, 0);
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
//   - Swept watchdog: LabVIEW stuck in STANDBY at the initialisation sentinel
//     (SWEPT_INIT_SENTINEL), indicating the acquisition was aborted on the LabVIEW side.
void ADMBSAnalyser::handleUnchangedIndexConditions(
        int receivedIndex, int totSteps, int acquisitionState, int receivedActScan,
        int numScans, std::string &mode,
        int &previousScanNumber, int currentScanNumber,
        int &stuckSentinelCount, int &acquire)
{
    DEBUG(5, "ADMBSAnalyser::handleUnchangedIndexConditions() has been called.");
    DEBUG(4, "Received image index is unchanged, Labview data frame hasn't updated yet.");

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
        DEBUG(2, "Swept acquisition complete: LabVIEW STANDBY at last index "
              << receivedIndex << " (totSteps=" << totSteps
              << "), actScans=" << receivedActScan);
        // Align scan counters so the end-of-acquisition check fires
        // on the very next loop iteration.
        previousScanNumber = currentScanNumber;
        // LabVIEW reports all scans done; the final frame may never have been processed as a
        // new index, so set CompletedScans_RBV here too.
        setIntegerParam(ADMBSAnalyserCompletedScans_, numScans);
    }
    // Terminal condition for Fixed/Dither/FixedTrigd modes: the acquisition
    // completed so fast that the C++ side never observed intermediate frames.
    // LabVIEW is already in STANDBY at the final index with all scans done.
    // This is the non-Swept equivalent of the Swept terminal condition above.
    else if (isFixedLikeMode(mode) && numScans > 0 &&
             receivedIndex == totSteps &&
             acquisitionState == 0 &&
             receivedActScan >= numScans) {
        DEBUG(2, "Fixed/Dither acquisition complete: LabVIEW STANDBY at final index "
              << receivedIndex << " (totSteps=" << totSteps
              << "), actScans=" << receivedActScan);
        previousScanNumber = currentScanNumber;
        setIntegerParam(ADMBSAnalyserCompletedScans_, numScans);
    }
    // Watchdog: if LabVIEW reports standby (State=0) while the index is
    // still at the swept-mode initialization sentinel, the acquisition has
    // been aborted on the LabVIEW side (typically because the data-port
    // TCP connection was stale).
    else if (mode == "Swept" && receivedIndex == SWEPT_INIT_SENTINEL && acquisitionState == 0) {
        stuckSentinelCount++;
        if (stuckSentinelCount > 50) {
            stuckSentinelTriggerCount_++;
            setIntegerParam(ADMBSAnalyserStuckCount_, stuckSentinelTriggerCount_);
            DEBUG(0, "Acquisition failed: mode=Swept, LabVIEW stuck in standby at sentinel index "
                  << SWEPT_INIT_SENTINEL << ". Data port may have been stale — check connectData() reconnection.");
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
//                  (frame was filtered out or not ready yet).
// Returns false — processing completed normally (or ended in error with acquire set to 0).
//
// msgId correlation in asynDataStatsWriteRead() (see readStatsFrame()) only guarantees
// that each StatsFrame is the reply to the request just sent. It does not guarantee the
// contents belong to the current acquisition: LabVIEW may report cached state from the
// previous one, so content-level staleness checks are still needed here.
//
// Responsibilities:
//   - Guard against processing the final frame before LabVIEW's completion flag is ready.
//   - Delegate index validation and pre-image handling to processReceivedImageIndex().
//   - Trigger the data read via getAcquisitionImage() + handleImageDataReading().
//   - Update lastIndex and emit summary diagnostics.
bool ADMBSAnalyser::processNewIndex(
        AcquisitionFrameState &frameState, int receivedIndex, int totSteps,
        int acquisitionState, int receivedActScan, int numScans, std::string &mode,
        int numSteps, int /*imageMode*/, int numImages)
{
    DEBUG(5, "ADMBSAnalyser::processNewIndex() has been called.");
    DEBUG(2, "Image index has been updated; index " << receivedIndex << " has been received.");
    DEBUG(3, "\treceivedIndex=" << receivedIndex << ", currentIndex=" << frameState.currentIndex << ", lastIndex=" << frameState.lastIndex);
    DEBUG(3, "Acquisition loop: activeScan=" << receivedActScan << ", imageIndex=" << receivedIndex << ", statusFlag=" << acquisitionState);

    // Sanity check: LabVIEW can never legitimately report more completed scans than
    // this acquisition requested (numScans is refreshed from the EAVariable before
    // every call, so this is always the current, correct bound). A violation
    // therefore means a LabVIEW-side reporting bug (or leftover state from a prior run).
    if (numScans > 0 && receivedActScan > numScans) {
        DEBUG(1, "Ignoring implausible actScan " << receivedActScan << " (> configured numScans "
              << numScans << "); re-polling.");
        frameState.lastIndex = receivedIndex;
        return true;
    }

    // In Fixed/Dither/FixedTrigd modes LabVIEW emits a stats header with index=0 as an
    // acquisition-start readiness signal — not a data frame.  Consume it unconditionally.
    if (isFixedLikeMode(mode) && receivedIndex == 0) {
        DEBUG(2, "Consuming index-0 LabVIEW readiness signal (Fixed/Dither mode).");
        frameState.lastIndex = 0;
        return true;
    }

    // Start-up: right after START, LabVIEW can still report the previous acquisition's index
    // (Swept: with or without a non-zero activeScan; Fixed-like: the previous run's final index,
    // moving). Accepting it would push currentIndex past the real frames (Swept) or count the
    // previous run's scans towards this one, ending the acquisition early (Fixed-like).
    // "Nothing accepted yet" means lastIndex/currentIndex still hold their initial values --
    // a processed pre-image (Swept) or the index-0 readiness signal (Fixed-like) moves
    // lastIndex on. The decision itself (isStaleStartupFrame(), unit-tested) is bounded to a
    // short window after the START acknowledgement, so a missed readiness signal or missed
    // pre-images can only delay frame acceptance, never stall the acquisition.
    {
        bool swept = (mode == "Swept");
        bool nothingAccepted = swept
            ? (frameState.lastIndex == SWEPT_INIT_SENTINEL && frameState.currentIndex == 0)
            : (frameState.lastIndex == -1 && frameState.currentIndex == 1);
        double sinceStart = -1.0;
        if (haveStartAckTime_) {
            epicsTimeStamp now;
            epicsTimeGetCurrent(&now);
            sinceStart = epicsTimeDiffInSeconds(&now, &startAckTime_);
        }
        if (isStaleStartupFrame(swept, nothingAccepted, receivedIndex, receivedActScan,
                                acquisitionState, frameState.totPreImages, sinceStart)) {
            DEBUG(2, "Ignoring stale previous-run frame at " << mode << " start: index " << receivedIndex
                  << ", activeScan=" << receivedActScan << ", state=" << acquisitionState
                  << ", " << sinceStart << " s after START; re-polling.");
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
    // The final index is totSteps for Fixed-like modes (1-based) but totSteps-1 for Swept
    // (0-based). Waiting for state 0 matters in Swept too: the final frame can be reported
    // while LabVIEW is still moving (state 2), and frames in that state are not published.
    const int finalIndex = (mode == "Swept") ? totSteps - 1 : totSteps;
    // totSteps > 0: with numScans=0 (unlimited) there is no final frame, and for Swept
    // finalIndex would be -1, i.e. the last pre-image, which must not be held back.
    if ((totSteps > 0) && (receivedIndex == finalIndex) && (acquisitionState)) {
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
    if (mode == "Swept" && receivedIndex >= 0 && receivedIndex < frameState.currentIndex) {
        DEBUG(2, "LabVIEW actScan timing shift: received index " << receivedIndex
              << ", expected " << frameState.currentIndex
              << " — stale frame index, re-polling for correct index.");
        return true;
    }

    // CompletedScans_RBV: driven from the GET_ACQ_STATS header's scan field, which changes to N
    // at scan N's last frame and is available on every poll. Only stats frames that survived
    // every stale/not-ready filter above get here (a stale start-up frame can still report the
    // previous run's final count), and the PV never moves backwards within an image.
    {
        // Limits are in boundCompletedScans() (AcquisitionCounters, unit-tested).
        int completed = boundCompletedScans(mode == "Swept", receivedActScan, numScans, numSteps,
                                            frameState.currentScanNumber, receivedIndex);
        int shown = 0;
        getIntegerParam(ADMBSAnalyserCompletedScans_, &shown);
        if (completed > shown) {
            setIntegerParam(ADMBSAnalyserCompletedScans_, completed);
        }
    }

    // Process received image index (validation, pre-image handling, error recovery)
    if (processReceivedImageIndex(receivedIndex, frameState.currentIndex, frameState.nextIndex, frameState.lastIndex,
                                  frameState.currentScanNumber, frameState.currentPreImage, frameState.totPreImages,
                                  numSteps, mode, acquisitionState) == asynSuccess) {
        if (!getAcquisitionImage()) {
            // Try to read and process image data
            if (handleImageDataReading(frameState, receivedIndex, numSteps, numScans,
                                       totSteps, mode) == asynSuccess) {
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
                if (frameState.nextIndex == frameState.currentIndex && receivedIndex >= 0) {
                    // Pre-image stats path, but data socket delivered a real frame.
                    frameState.currentIndex = receivedIndex + 1;
                } else {
                    frameState.currentIndex = frameState.nextIndex;
                }
                callParamCallbacks();
                jg->refresh();
            } else {
                DEBUG(0, "Acquisition failed: mode=" << mode << ", could not retrieve the image, breaking out of the acquisition.");
                setIntegerParam(ADAcquire, 0);
                frameState.acquire = 0;
            }
            callParamCallbacks();
        }
    }

    frameState.lastIndex = receivedIndex;
    DEBUG(3, "Latest acquisition scan parameters:");
    DEBUG(3, "\tnumSteps=" << numSteps << ", currentIndex=" << frameState.currentIndex << ", receivedIndex=" << receivedIndex);
    DEBUG(3, "\tnumScans=" << numScans << ", previousScanNumber=" << frameState.previousScanNumber << ", currentScanNumber=" << frameState.currentScanNumber);
    DEBUG(3, "\tnumImages=" << numImages << ", imageAcqCounter=" << frameState.imageAcqCounter);

    return false;
}


// ============================================================================
// Task entry points
// ============================================================================

void ADMBSAnalyser::ADMBSAnalyserTask()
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
    DEBUG(2, "ADMBSAnalyserTask running...");
    epicsTimeStamp timeStamp;
    epicsTimeGetCurrent(&timeStamp);
    int status = asynSuccess;
    int acquire, currentIndex, nextIndex, receivedIndex, acquisitionState, receivedActScan;
    int lastIndex = SWEPT_INIT_SENTINEL;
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
    int stuckSentinelCount = 0;        // watchdog: consecutive polls seeing SWEPT_INIT_SENTINEL with State=0
    std::string mode = "";
    epicsTimeStamp lastPollTime;        // time of the last GET_ACQ_STATS request, for adaptive pacing

    while (firstConnect_ && !shutdownRequested_) {
        status = epicsEventWaitWithTimeout(stopEventId_, 1);
    }
    if (shutdownRequested_) {
        DEBUG(2, "ADMBSAnalyserTask: shutdown requested before the initial connection completed, exiting task.");
        return;
    }

    currentIndex = 0;
    // Always overwritten by processReceivedImageIndex() before being read inside
    // processNewIndex() (see AcquisitionFrameState); given an explicit initial value here
    // only so that invariant no longer relies on the compiler being unable to see it across
    // the by-value struct copy at the processNewIndex() call site.
    nextIndex = 0;
    this->lock();

    while (!shutdownRequested_) {
        getIntegerParam(ADAcquire, &acquire);

        // -------------------------------------------------------------------
        // Idle branch: reset all state and block until a start command arrives.
        // -------------------------------------------------------------------
        if (!acquire) {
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
            setIntegerParam(ADMBSAnalyserImageIndex_, 0);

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
            // Not wrapped in DriverUnlockGuard: on the shutdownRequested_ path below this
            // returns deliberately still unlocked (the thread is exiting for good, so there
            // is nothing left to reacquire the lock for), which a guard would silently undo.
            this->unlock();
            callParamCallbacks();
            DEBUG(3, "Waiting for the acquisition to be started...");
            status = epicsEventWait(this->startEventId_);
            if (shutdownRequested_) {
                // shutdown() signals startEventId_ to unblock this wait rather than leaving
                // the task parked here until process exit; the driver lock is not held at
                // this point (released by this->unlock() above), so just return directly.
                DEBUG(2, "ADMBSAnalyserTask: shutdown requested while idle, exiting task.");
                return;
            }
            DEBUG(2, "Start of the acquisition has been triggered...");
            currentScanNumber++;
            abortScanNumber = -1;

            // Record the start time of a scan
            epicsTimeGetCurrent(&scanStart_);
            epicsTimeGetCurrent(&acquireStart_);
            epicsTimeGetCurrent(&lastPollTime);

            // Flush the data channel (called without the driver lock since it may
            // block for up to one data-port timeout waiting for stale data to drain).
            DEBUG(2, "Flushing stale data from socket");
            this->flushData();

            // Acquire the driver lock for all parameter operations and the START command.
            this->lock();
            setIntegerParam(ADMBSAnalyserProgressPct_, 0);
            setIntegerParam(ADMBSAnalyserPreProgress_, 0);
            setIntegerParam(ADMBSAnalyserStepNumber_, 0);
            setIntegerParam(ADMBSAnalyserScanNumber_, 0);
            setIntegerParam(ADMBSAnalyserCompletedScans_, 0);
            setIntegerParam(ADMBSAnalyserAbortAfterScan_, 0);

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
            DEBUG(2, "Sending start to LabVIEW application");
            if (!startAcquisition()) {
                setIntegerParam(ADAcquire, 1);
                setIntegerParam(ADStatus, ADStatusAcquire);
                double exposureTime;
                getDoubleParam(ADAcquireTime, &exposureTime);
                DEBUG(2, "Acquisition started: mode=" << mode << ", numScans=" << numScans
                      << (mode == "Swept" ? (std::string(", numSteps=") + std::to_string(numSteps)) : std::string())
                      << ", exposureTime=" << exposureTime << "s");
            } else {
                setIntegerParam(ADAcquire, 0);
                setIntegerParam(ADStatus, ADStatusError);
                setStringParam(ADStatusMessage, "ERROR: Could not start acquisition");
                callParamCallbacks();
                DEBUG(0, "Acquisition failed to start: mode=" << mode << ", reverting to idle mode.");
                continue;
            }

            DEBUG(2, "Start acquisition complete, entering data loop");

            // Give LabVIEW time to prime its data port before the first poll.
            // Increase ADMBSAnalyser_ACQ_START_DELAY (seconds) to test this.
            double acqStartDelay;
            getDoubleParam(ADMBSAnalyserAcqStartDelay_, &acqStartDelay);
            if (acqStartDelay > 0.0) {
                DEBUG(2, "Startup delay: waiting " << acqStartDelay << " s for LabVIEW to initialise data streaming.");
                DriverUnlockGuard unlockForSleep(this);
                epicsThreadSleep(acqStartDelay);
            }

            // Drain any bytes that arrived on the data port between the pre-START
            // flushData() and now — otherwise they shift the alignment of the very
            // first stats/image header this acquisition reads.
            {
                DriverUnlockGuard unlockForIO(this);
                this->flushData();
            }
        }

        // -------------------------------------------------------------------
        // Acquiring branch: poll LabVIEW for new frames and update counters.
        // -------------------------------------------------------------------
        else {
            if (ADMBSAnalyserParamsInstantiated_) {
                // Refresh numScans from the EAVariable in case it was changed mid-acquisition.
                // totSteps must be kept consistent so that all terminal conditions
                // (handleUnchangedIndexConditions, processNewIndex) and the scan counter
                // cap in advanceAcquisitionCounters all use the updated value.
                {
                    int newNumScans = getEAParam("numScans")->getIntValue();
                    if (newNumScans != numScans) {
                        DEBUG(2, "numScans updated mid-acquisition: " << numScans << " -> " << newNumScans);
                        numScans = newNumScans;
                        totSteps = (mode == "Swept") ? numScans * numSteps : numScans;
                        setIntegerParam(ADMBSAnalyserTotalProgress_, totSteps);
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
                                             currentPreImage, imageAcqCounter, mode))
                    continue;

                callParamCallbacks();

                // Poll LabVIEW for new frame data if the acquisition is still running.
                if (acquire) {
                    // Pace GET_ACQ_STATS polling: with no delay here, the driver can send
                    // requests far faster than LabVIEW can answer them (control-port round
                    // trips are a few ms, so this loop can spin at hundreds of Hz), building
                    // an ever-growing backlog of unanswered requests -- observed as stale
                    // msgId mismatches and occasional all-zero/invalid stats headers.
                    // Sleep only for whatever's left of the interval since the last poll,
                    // so an iteration that already spent time on GET_IMAGE/image processing
                    // doesn't also pay the full sleep on top.
                    epicsTimeStamp pollNow;
                    epicsTimeGetCurrent(&pollNow);
                    double sinceLastPoll = epicsTimeDiffInSeconds(&pollNow, &lastPollTime);
                    double remaining = ACQ_STATS_POLL_INTERVAL - sinceLastPoll;
                    if (remaining > 0.0) {
                        DriverUnlockGuard unlockForSleep(this);
                        epicsThreadSleep(remaining);
                    }
                    epicsTimeGetCurrent(&lastPollTime);

                    DEBUG(4, "Acquisition on-going, waiting to receive image from the Labview application.");
                    if (!getAcquisitionStats()) {
                        // Read image data statuses
                        status = readAcquisitionStats(acquisitionState, receivedIndex, receivedActScan);

                        if (!status) {
                            // Raw LabVIEW-reported index (pre-images included, before any
                            // skip/staleness validation) so users can monitor swept-mode
                            // pre-frame progress and detect LabVIEW getting stuck.
                            setIntegerParam(ADMBSAnalyserImageIndex_, receivedIndex);

                            // Same wire value as CompletedScans_RBV (see FrameProtocol.cpp),
                            // just sourced from GET_ACQ_STATS instead of GET_IMAGE; this call
                            // adds no extra round trip since receivedActScan is already read
                            // by readAcquisitionStats() above. Raw, unvalidated, like ImageIndex_RBV.
                            setEAParam("actScans", receivedActScan);
                            setIntegerParam(ActScans, receivedActScan);

                            if (receivedIndex != lastIndex) {
                                // A new frame index is available — validate and process it.
                                // frameState bundles the loop's acquisition-tracking locals (see
                                // AcquisitionFrameState in ADMBSAnalyser.h); all fields are copied
                                // back unconditionally afterward since processNewIndex() mutates
                                // them regardless of its return value (which only controls
                                // whether this iteration should 'continue' immediately).
                                AcquisitionFrameState frameState = {
                                    lastIndex, currentIndex, nextIndex, currentScanNumber,
                                    previousScanNumber, currentScanStepNumber, currentPreImage,
                                    totPreImages, imageAcqCounter, acquire
                                };
                                bool skipRestOfLoop = processNewIndex(frameState, receivedIndex, totSteps,
                                                                      acquisitionState, receivedActScan,
                                                                      numScans, mode, numSteps, imageMode, numImages);
                                lastIndex             = frameState.lastIndex;
                                currentIndex           = frameState.currentIndex;
                                nextIndex               = frameState.nextIndex;
                                currentScanNumber       = frameState.currentScanNumber;
                                previousScanNumber      = frameState.previousScanNumber;
                                currentScanStepNumber   = frameState.currentScanStepNumber;
                                currentPreImage         = frameState.currentPreImage;
                                totPreImages            = frameState.totPreImages;
                                imageAcqCounter         = frameState.imageAcqCounter;
                                acquire                 = frameState.acquire;
                                if (skipRestOfLoop)
                                    continue;
                            } else {
                                // Index unchanged — check for terminal and watchdog conditions.
                                handleUnchangedIndexConditions(receivedIndex, totSteps, acquisitionState,
                                                               receivedActScan, numScans, mode,
                                                               previousScanNumber, currentScanNumber,
                                                               stuckSentinelCount, acquire);
                            }

                            // Check for abort after scan condition
                            int completedScans;
                            getIntegerParam(ADMBSAnalyserCompletedScans_, &completedScans);
                            handleAbortAfterScan(abortAfterScan, abortScanNumber, acquire, mode, completedScans, numScans);

                        } else if (handleAcquisitionStatsError(status, mode) != asynSuccess) {
                            // Error already handled in helper
                        }

                        callParamCallbacks();
                        handleAcquisitionEndSequence(acquire);
                    } else {
                        DEBUG(0, "Acquisition failed: mode=" << mode << ", image acquisition status query to Labview has failed.");
                        setIntegerParam(ADAcquire, 0);
                        setIntegerParam(ADStatus, ADStatusError);
                        setStringParam(ADStatusMessage, "ERROR: failed stats command");
                        setIntegerParam(ADMBSAnalyserLiveDataEnabled_, 0);
                    }

                    callParamCallbacks();
                }
            }
        }
    }
    // Reached only via shutdownRequested_ becoming true while this thread held the driver
    // lock (acquired before the while loop and re-acquired after every blocking wait inside
    // it) -- release it before returning so the lock isn't left held forever.
    this->unlock();
    DEBUG(2, "ADMBSAnalyserTask: shutdown requested, exiting task.");
}


void ADMBSAnalyser::ADMBSAnalyserLiveDataTask()
/**
 * Live-preview streaming loop: while enabled, continuously polls the live-data channel and
 * pushes frames to the live NDArray plugin, independently of the main acquisition state
 * machine in ADMBSAnalyserTask().
 */
{
    DEBUG(2, "ADMBSAnalyserLiveDataTask running...");
    int status = asynSuccess;
    int connected;

    while (!shutdownRequested_) {
        getIntegerParam(ADMBSAnalyserConnected_, &connected);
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
    DEBUG(2, "ADMBSAnalyserLiveDataTask: shutdown requested, exiting task.");
}
