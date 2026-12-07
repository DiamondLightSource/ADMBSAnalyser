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
//   detectorOff()               - send detector-off command to LabVIEW
//   detectorAutoOff()           - conditional detector-off (checks override flag)
//
// State-machine helper methods:
//   handleAcquisitionWaitingState()     - reset counters and wait for start event
//   processReceivedImageIndex()         - validate index, handle pre-images and frame skips
//   readAndProcessImage()               - request + read a full image frame
//   updateAcquisitionProgressCounters() - update scan/exposure counters and progress bars
//   handleMultiImageSequence()          - decide continue/stop for multi-image mode
//   handleAcquisitionStatsError()       - handle errors from stats query
//   readAcquisitionStats()              - thin wrapper around asynDataStatsWriteRead
//   handleAbortAfterScan()              - check and action abort-after-scan condition
//   handleImageDataReading()            - read frame, update timing and progress
//   handleAcquisitionEndSequence()      - stop acquisition and signal stop event

#include <iostream>
#include <string>
#include <vector>
#include <epicsTime.h>
#include <epicsThread.h>
#include <epicsEvent.h>
#include "ADMBAnalyser.h"


// ============================================================================
// Acquisition command methods
// ============================================================================

asynStatus ADMBAnalyser::startAcquisition()
{
    DEBUG(5, "ADMBAnalyser::startAcquisition() has been called.");

    DEBUG(0, "Starting acquisition...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->startAcq(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Start Acquisition Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::stopAcquisition()
{
    DEBUG(5, "ADMBAnalyser::stopAcquisition() has been called.");

    DEBUG(0, "Stopping acquisition...");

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

    DEBUG(0, "Getting acquisition image...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->getImg(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Get Image Acquisition Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::detectorOff()
{
    DEBUG(5, "ADMBAnalyser::detectorOff() has been called.");

    DEBUG(2, "Switching detector off...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::string jsonOut(jg->detectorOff(jg->currentCommandIndex()+1));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Detector Off Command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::detectorAutoOff()
{
    DEBUG(5, "ADMBAnalyser::detectorAutoOff() has been called.");

    asynStatus status = asynSuccess;

    // Check we are not acquiring
    int isAcquiring;
    getIntegerParam(ADAcquire, &isAcquiring);
    if (isAcquiring){
        // Do not send the auto detectorOff during an acquisition
        DEBUG(0, "Auto detectorOff not active during an acquisition");
        return status;
    }

    // Check the flag override flag is not set
    int detOffOverride;
    getIntegerParam(ADMBAnalyserDetOffOverride_, &detOffOverride);
    if (detOffOverride){
        // Do not send the auto detectorOff if the override is active
        DEBUG(0, "Auto detectorOff not active due to override");
        return status;
    }

    DEBUG(2, "Auto detectorOff executing...");
    status = detectorOff();

    return status;
}


// ============================================================================
// State-machine helper methods
// ============================================================================

// Helper method: Handle acquisition waiting state (acquire=0) - initializes parameters and waits for start
// -> resets parameters and waits for start signal
// -> initializes energy scales and counters
// -> sets up acquisition mode and parameters
void ADMBAnalyser::handleAcquisitionWaitingState(int &acquire, int &pauseAcquire,
                                                  int &currentIndex, int &receivedIndex,
                                                  int &currentPreImage, int &totPreImages,
                                                  int &previousScanNumber, int &currentScanNumber,
                                                  int &currentScanStepNumber, int &imageCounter,
                                                  int &imageAcqCounter, int &numImages,
                                                  int &numSteps, int &numScans, int &totSteps,
                                                  int &arrayCounter)
{
    DEBUG(5, "ADMBAnalyser::handleAcquisitionWaitingState() has been called.");

    // Reset the paused state in case the previous acquisition had been paused
    int status = 0;
    status |= setIntegerParam(ADMBAnalyserPauseAcq_, 0);
    jg->reset_image_index();
    setEAParam("actScans", 0);
    receivedIndex = 0;
    currentIndex = 0;
    totPreImages = 0;
    currentPreImage = 0;
    previousScanNumber = 0;
    currentScanNumber = 0;
    currentScanStepNumber = 0;
    imageAcqCounter = 0;
    imageCounter = 0;
    last_scan_ = false;

    if (!status) {
        setStringParam(ADStatusMessage, "Waiting for the acquire command");
        setIntegerParam(ADAcquire, 0);
        int adstatus;
        getIntegerParam(ADStatus, &adstatus);
        if (adstatus != ADStatusAborted && adstatus != ADStatusError)
            setIntegerParam(ADStatus, ADStatusIdle);
    }

    // Wait for a semaphore that is given when the acquisition is started.
    this->unlock();
    callParamCallbacks();
    DEBUG(0, "Waiting for the acquisition to be started...");
    epicsEventWait(this->startEventId_);
    DEBUG(0, "Start of the acquisition has been triggered...");
    currentScanNumber++;

    // Record the start time of a scan
    epicsTimeGetCurrent(&scanStart_);
    epicsTimeGetCurrent(&acquireStart_);

    // Flush the data channel
    DEBUG(0, "Flushing stale data from socket");
    this->flushData();
    setIntegerParam(ADMBAnalyserProgressPct_, 0);
    setIntegerParam(ADMBAnalyserPreProgress_, 0);
    setIntegerParam(ADMBAnalyserStepNumber_, 0);
    setIntegerParam(ADMBAnalyserScanNumber_, 0);
    setIntegerParam(ADMBAnalyserCompletedScans_, 0);
    setIntegerParam(ADMBAnalyserAbortAfterScan_, 0);

    // Trigger the Labview application to start
    DEBUG(0, "Sending start to LabVIEW application");
    this->lock();
    if (!startAcquisition()) {
        setIntegerParam(ADAcquire, 1);
        setIntegerParam(ADStatus, ADStatusAcquire);
    }
    else {
        setIntegerParam(ADAcquire, 0);
        setIntegerParam(ADStatus, ADStatusError);
        setStringParam(ADStatusMessage, "ERROR: Could not start acquisition");
        callParamCallbacks();
        DEBUG(0, "Start acquisition failed, reverting to idle mode.");
        return;
    }

    // Update acquisition and progress parameters
    DEBUG(1, "Initialising acquisition and progress parameters.");

    numSteps = getEAParam("numSteps")->getIntValue();
    if (numSteps < 1) {
        numSteps = 1;
        setEAParam("numSteps", numSteps);
    }

    numScans = getEAParam("numScans")->getIntValue();

    // Indexing is different for the different modes.
    // In fixed or dither mode, the first frame is index 1; in swept mode, the first frame is index 0.
    std::string mode = getEAParam("acqMode")->getStringValue();
    if (mode == "Fixed" || mode == "Dither") {
        totSteps = numScans;
        currentIndex = 1;
        currentScanStepNumber = 1;
    } else {
        totSteps = numScans * numSteps;
        currentIndex = 0;
        currentScanStepNumber = -1;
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
    DEBUG(4, "Acquisition parameters: steps=" << numSteps << ", scans=" << numScans << ", totSteps=" << totSteps);
    callParamCallbacks();

    setEnergyScales();

    DEBUG(0, "Start acquisition complete, entering data loop");
}


// Helper method: Process when a new image index is received
// -> handles pre-images in swept mode (negative indices)
// -> detects missing frames with recovery
// -> manages out-of-order detection
asynStatus ADMBAnalyser::processReceivedImageIndex(int receivedIndex, int &currentIndex, int &nextIndex, int &lastIndex,
                                                    int &currentScanNumber, int &currentPreImage, int &totPreImages,
                                                    int numSteps, std::string &mode, int &acquisitionState)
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
            DEBUG(0, "ERROR: the image index received from Labview is somehow below what is expected.");
        }
        return asynSuccess;
    }
    else if (receivedIndex > currentIndex) {
        DEBUG(0, "ERROR: the image index received from Labview is somehow above what is expected.");
        DEBUG(0, "Received index " << receivedIndex << " from Labview, expected index " << currentIndex);

        // Try to overcome bug where last index from previous scan is received before first expected index
        if (currentIndex == 0) {
            DEBUG(0, "Ignoring Labview image with index " << receivedIndex << " as probably last scan's frame!");
            return asynError;
        }
        else if ((currentIndex + 1) % numSteps == 0) {  // last frame of the scan
            DEBUG(0, "Labview scan failed on last image of scan " << currentScanNumber << " by returning wrong index.");
            if (receivedIndex == (lastIndex + numSteps)) {
                DEBUG(0, "Labview bug where frame index is shifted by an entire scan of " << numSteps << " frames.");
            }
            nextIndex = currentIndex + 1;
            receivedIndex = currentIndex;
        }
        else {
            int skip = receivedIndex - currentIndex;
            DEBUG(0, "Missing " << skip << " frame(s) at index " << currentIndex << " in " << mode << " mode.");
            currentIndex = receivedIndex;
            nextIndex = receivedIndex + 1;
            if (mode != "Swept") { currentScanNumber = receivedIndex; }
        }
    }
    else {
        // Case we're interested in: (receivedIndex == currentIndex)
        DEBUG(1, "Expected data frame has been received.");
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


// Helper method: Read and process acquired image
// -> requests image from Labview
// -> reads via asyn protocol
// -> updates timing information
asynStatus ADMBAnalyser::readAndProcessImage(int currentIndex, int &receivedIndex, int &imageAcqCounter,
                                              int &previousScanNumber, int &currentScanNumber, int &currentScanStepNumber,
                                              int numSteps, int numScans, int totSteps, int &numImages, int imageMode,
                                              std::string &mode)
{
    DEBUG(5, "ADMBAnalyser::readAndProcessImage() has been called.");

    // Check if the full scan has completed
    if (!getAcquisitionImage()) {
        // Overcome issue from A1Soft about Image32Main being reset in fixed mode for the last scan
        if ((mode != "Swept") && (currentScanNumber == numScans)) {
            last_scan_ = true;
            DEBUG(4, "Last scan iteration detected.");
        }

        // Read image data if available.
        asynStatus status = asynDataWriteRead(currentIndex, &receivedIndex);

        // Update the measurement time progress following data reading.
        epicsTimeGetCurrent(&scanCurrent_);
        // Update the total acquisition time.
        double time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
        setDoubleParam(ADMBAnalyserAcquireTime_, time_diff);
        // Update the current scan time.
        time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
        setDoubleParam(ADMBAnalyserScanTime_, time_diff);

        // If no error returned from data reading process, then update the acquisition parameters.
        if (!status) {
            DEBUG(0, "Successful data frame read for image index " << receivedIndex << ".");
            return asynSuccess;
        }
        else if (status == 1) {
            DEBUG(0, "Timeout error, image data not available to read yet.");
        }
        else {
            DEBUG(0, "Failed to retrieve the image, breaking out of the acquisition");
        }
    }
    return asynError;
}


// Helper method: Update progress counters after successful image read
// -> updates exposure and image counters
// -> manages scan completion tracking
// -> updates progress bars
void ADMBAnalyser::updateAcquisitionProgressCounters(int imageAcqCounter, int totSteps, int &currentScanNumber,
                                                      int numScans, int numSteps, int currentIndex, int nextIndex,
                                                      int &currentScanStepNumber, int &previousScanNumber)
{
    DEBUG(5, "ADMBAnalyser::updateAcquisitionProgressCounters() has been called.");

    imageAcqCounter++;
    setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
    if (totSteps > 0) {
        // Update progress bar only if not in infinite acquisition mode (i.e. scan=0).
        setIntegerParam(ADMBAnalyserProgressPct_, (imageAcqCounter * 100 / totSteps));
    }
    setIntegerParam(ADMBAnalyserProgressCounter_, imageAcqCounter);

    // Check if the current scan has completed
    std::string mode = getEAParam("acqMode")->getStringValue();
    if ((mode != "Swept") || (imageAcqCounter % numSteps == 0)) {
        // Update the scan counter.
        previousScanNumber = currentScanNumber;
        // Reset the start time of the next scan.
        epicsTimeGetCurrent(&scanStart_);
        // Reset the preimage counters for the swept mode.
        setIntegerParam(ADMBAnalyserPreProgress_, 0);
    }

    // Update the image acquisition progress
    if (currentScanNumber < numScans) {
        if (mode == "Swept") {
            if ((nextIndex % numSteps) == 0) {
                currentScanStepNumber = -1;
                currentScanNumber++;
            } else {
                currentScanStepNumber = (currentIndex % numSteps) + 1;
            }
        } else {
            currentScanStepNumber = 1;
            currentScanNumber++;
        }
    }
    setIntegerParam(ADMBAnalyserStepNumber_, currentScanStepNumber);
    setIntegerParam(ADMBAnalyserScanNumber_, currentScanNumber);
}


// Helper method: Handle multi-image acquisition sequence
// -> tracks image completion
// -> decides whether to continue or stop
// -> re-initializes if multiple images needed
void ADMBAnalyser::handleMultiImageSequence(int &acquire, int &imageCounter, int &numImages, int &imageMode,
                                            int &numScans, int &previousScanNumber, int &currentScanNumber,
                                            int &currentIndex, int &lastIndex, int &receivedIndex,
                                            int &currentPreImage, int &imageAcqCounter, std::string &mode)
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
            DEBUG(0, "Acquisition completed with " << numImages << " image(s) made of " << previousScanNumber << " scan(s) each.");
            setIntegerParam(ADAcquire, 0);
            setIntegerParam(ADStatus, ADStatusIdle);
            acquire = 0;
            detectorAutoOff();
        } else {
            // Inform the Labview software to start acquiring again
            DEBUG(0, "Experiment yet incomplete. " << imageCounter << "/" << numImages << " images done, starting acquisition again.");
            currentIndex = (mode == "Swept") ? 0 : 1;
            lastIndex = 0;
            receivedIndex = 0;
            currentPreImage = 0;
            imageAcqCounter = 0;
            previousScanNumber = 0;
            currentScanNumber = 1;
            last_scan_ = false;
            if (startAcquisition()) {
                setIntegerParam(ADAcquire, 0);
                setIntegerParam(ADStatus, ADStatusError);
                setStringParam(ADStatusMessage, "ERROR: Could not start acquisition again");
                callParamCallbacks();
                DEBUG(0, "Acquisition failed to start for image " << imageCounter + 1 << ".");
            }
        }
    }
}


// Helper method: Handle errors from acquisition stats query
asynStatus ADMBAnalyser::handleAcquisitionStatsError(int connectionStatus)
{
    DEBUG(5, "ADMBAnalyser::handleAcquisitionStatsError() has been called.");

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
            DEBUG(0, "Aborting after scan " << completedScans << "- turn on detector override and set acquire off");
            setIntegerParam(ADMBAnalyserDetOffOverride_, 0);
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
        DEBUG(0, "Successful data frame read for image index " << receivedIndex << ".");
        // Pre-images (negative index) have been consumed from the socket but must not be
        // counted as real acquisition frames: skip all counter and scan-state updates.
        if (receivedIndex < 0) {
            DEBUG(2, "Pre-image frame (index=" << receivedIndex << ") consumed; skipping counter updates.");
            return asynSuccess;
        }
        imageAcqCounter++;
        setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
        if (totSteps > 0) {
            setIntegerParam(ADMBAnalyserProgressPct_, (imageAcqCounter * 100 / totSteps));
        }
        setIntegerParam(ADMBAnalyserProgressCounter_, imageAcqCounter);

        // Check if the current scan has completed
        if ((mode != "Swept") || (imageAcqCounter % numSteps == 0)) {
            previousScanNumber = currentScanNumber;
            setDoubleParam(ADMBAnalyserLastScanTime_, time_diff);
            epicsTimeGetCurrent(&scanStart_);
            setIntegerParam(ADMBAnalyserPreProgress_, 0);
        }

        // Update the image acquisition progress
        if (currentScanNumber < numScans) {
            if (mode == "Swept") {
                if (((currentIndex + 1) % numSteps) == 0) {
                    currentScanStepNumber = -1;
                    currentScanNumber++;
                } else {
                    currentScanStepNumber = (currentIndex % numSteps) + 1;
                }
            } else {
                currentScanStepNumber = 1;
                currentScanNumber++;
            }
        }
        setIntegerParam(ADMBAnalyserStepNumber_, currentScanStepNumber);
        setIntegerParam(ADMBAnalyserScanNumber_, currentScanNumber);
        return asynSuccess;
    }
    else if (status == 1) {
        DEBUG(0, "Timeout error, image data not available to read yet.");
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
        DEBUG(0, "Acquisition loop - stopAcquisition() called");
        stopAcquisition();
        detectorAutoOff();
        epicsEventSignal(this->stopEventId_);
    }
}


// ============================================================================
// Task entry points
// ============================================================================

void ADMBAnalyser::ADMBAnalyserTask()
/**
 * This thread calls computeImage to compute new image data and does the callbacks to send it to higher layers.
 * It implements the logic for single, multiple or continuous acquisition.
 */
{
    DEBUG(1, "ADMBAnalyserTask running...");
    epicsTimeStamp timeStamp;
    epicsTimeGetCurrent(&timeStamp);
    int status = asynSuccess;
    int acquire, pauseAcquire, currentIndex, nextIndex, receivedIndex, acquisitionState, receivedActScan;
    int lastIndex = -1033;      // same value as the one hardcoded in Labview to signal the sweep scan initalisation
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
    std::string mode = "";

    while (firstConnect_) {
        status = epicsEventWaitWithTimeout(stopEventId_, 1);
    }

    currentIndex = 0;
    this->lock();

    while (1) {
        getIntegerParam(ADAcquire, &acquire);
        getIntegerParam(ADMBAnalyserPauseAcq_, &pauseAcquire);

        // If we are not acquiring or encountered a problem, then reset the parameters and wait for the start command.
        if (!acquire){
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
            last_scan_ = false;

            if(!status){
                setStringParam(ADStatusMessage, "Waiting for the acquire command");
                setIntegerParam(ADAcquire, 0);
                int adstatus;
                getIntegerParam(ADStatus, &adstatus);
                if (adstatus != ADStatusAborted && adstatus != ADStatusError)
                setIntegerParam(ADStatus, ADStatusIdle);
            }

            // Wait for a semaphore that is given when the acquisition is started.
            this->unlock();
            callParamCallbacks();
            DEBUG(0, "Waiting for the acquisition to be started...");
            status = epicsEventWait(this->startEventId_);
            DEBUG(0, "Start of the acquisition has been triggered...");
            currentScanNumber++;
            abortScanNumber = -1;

            // Record the start time of a scan
            epicsTimeGetCurrent(&scanStart_);
            epicsTimeGetCurrent(&acquireStart_);

            // Flush the data channel
            DEBUG(0, "Flushing stale data from socket");
            this->flushData();
            setIntegerParam(ADMBAnalyserProgressPct_, 0);
            setIntegerParam(ADMBAnalyserPreProgress_, 0);
            setIntegerParam(ADMBAnalyserStepNumber_, 0);
            setIntegerParam(ADMBAnalyserScanNumber_, 0);
            setIntegerParam(ADMBAnalyserCompletedScans_, 0);
            setIntegerParam(ADMBAnalyserAbortAfterScan_, 0);

            // Trigger the Labview application to start
            DEBUG(0, "Sending start to LabVIEW application");
            this->lock();
            if (!startAcquisition()) {
                setIntegerParam(ADAcquire, 1);
                setIntegerParam(ADStatus, ADStatusAcquire);
            }
            else {
                setIntegerParam(ADAcquire, 0);
                setIntegerParam(ADStatus, ADStatusError);
                setStringParam(ADStatusMessage, "ERROR: Could not start acquisition");
                callParamCallbacks();
                DEBUG(0, "Start acquisition failed, reverting to idle mode.");
                continue;
            }

            // Update acquisition and progress parameters
            DEBUG(1, "Initialising acquisition and progress parameters.");

            numSteps = getEAParam("numSteps")->getIntValue();
            if (numSteps < 1) {
                numSteps = 1;
                setEAParam("numSteps",numSteps);
            }

            numScans = getEAParam("numScans")->getIntValue();

            // Indexing is different for the different modes.
            // In fixed or dither mode, the first frame is index 1; in swept mode, the first frame is index 0.
            mode = getEAParam("acqMode")->getStringValue();
            if (mode == "Fixed"  || mode == "Dither"){
                totSteps = numScans;
                currentIndex = 1;
                currentScanStepNumber = 1;
                lastIndex = 0;
            } else {
                totSteps = numScans * numSteps;
                currentIndex = 0;
                currentScanStepNumber = -1;
            }
            DEBUG(2, "Current index reset to value " << currentIndex << " for acquisition mode " << mode );

            setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
            setIntegerParam(ADNumImagesCounter, imageCounter);
            setIntegerParam(ADMBAnalyserScanNumber_, currentScanNumber);
            setIntegerParam(ADMBAnalyserProgressCounter_, 0);
            setIntegerParam(ADMBAnalyserTotalProgress_, totSteps);
            setDoubleParam(ADMBAnalyserAcquireTime_, 0);
            setDoubleParam(ADMBAnalyserScanTime_, 0);
            setIntegerParam(TotSteps, totSteps);
            DEBUG(4, "Acquisition parameters: steps=" << numSteps << ", scans=" << numScans << ", totSteps=" << totSteps);
            callParamCallbacks();

            setEnergyScales();

            DEBUG(0, "Start acquisition complete, entering data loop");
        }

        // If we are already acquiring (acquire=1), then get image and update counters.
        else {

            if (!pauseAcquire && ADMBAnalyserParamsInstantiated_) {
                setStringParam(ADStatusMessage, "Acquiring data...");
                DEBUG(2, "Acquiring data... attempting to read image index " << currentIndex);
                DEBUG(2, "\tprevious scan=" << previousScanNumber << ", current scan=" << currentScanNumber << ", current scan step=" << currentScanStepNumber);
                DEBUG(2, "\timage counter=" << imageCounter << ", acquisition counter=" << imageAcqCounter << ", array counter=" << arrayCounter);

                if ((previousScanNumber == currentScanNumber) && (numScans != 0)) {
                    imageCounter++;
                    setIntegerParam(ADNumImagesCounter, imageCounter);

                    getIntegerParam(ADImageMode, &imageMode);
                    getIntegerParam(ADNumImages, &numImages);
                    // Check if acquisition is done or whether acquisition of multiple images is required.
                    if ((imageMode == ADImageSingle) ||
                    ((imageMode == ADImageMultiple) && (imageCounter >= numImages))) {
                        DEBUG(0, "Acquisition completed with " << numImages << " image(s) made of "<< previousScanNumber << " scan(s) each.");
                        setIntegerParam(ADAcquire, 0);
                        setIntegerParam(ADStatus, ADStatusIdle);
                        acquire = 0;
                        detectorAutoOff();
                    } else {
                        // Inform the Labview software to start acquiring again
                        DEBUG(0, "Experiment yet incomplete. " << imageCounter << "/" << numImages << " images done, starting acquisition again.");
                        currentIndex = (mode == "Swept") ? 0 : 1;
                        lastIndex = 0;
                        receivedIndex = 0;
                        currentPreImage = 0;
                        imageAcqCounter = 0;
                        previousScanNumber = 0;
                        currentScanNumber = 1;
                        last_scan_ = false;
                        if (startAcquisition()) {
                            setIntegerParam(ADAcquire, 0);
                            setIntegerParam(ADStatus, ADStatusError);
                            setStringParam(ADStatusMessage, "ERROR: Could not start acquisition again");
                            callParamCallbacks();
                            DEBUG(0, "Acquisition failed to start for image " << imageCounter + 1 << ".");
                            continue;
                        }
                    }
                }
                callParamCallbacks();

                // If image acquisition hasn't completed yet:
                if (acquire) {
                    DEBUG(4, "Acquisition on-going, waiting to receive image from the Labview application.");
                    if (!getAcquisitionStats()) {
                        // Read image data statuses
                        status = readAcquisitionStats(acquisitionState, receivedIndex, receivedActScan);

                        if (!status) {
                            if (receivedIndex != lastIndex) {
                                DEBUG(1, "Image index has been updated; index " << receivedIndex << " has been received.");
                                DEBUG(2, "\treceivedIndex=" << receivedIndex << ", currentIndex=" << currentIndex << ", lastIndex=" << lastIndex);
                                if (mode == "Swept") {
                                    DEBUG(2, "Swept mode loop: activeScan=" << receivedActScan << ", imageIndex=" << receivedIndex << ", statusFlag=" << acquisitionState);
                                } else {
                                    DEBUG(2, "Fixed/Dither mode loop: activeScan=" << receivedActScan << ", imageIndex=" << receivedIndex << ", statusFlag=" << acquisitionState);
                                }

                                // Process received image index (validation, pre-image handling, error recovery)
                                if (processReceivedImageIndex(receivedIndex, currentIndex, nextIndex, lastIndex,
                                                             currentScanNumber, currentPreImage, totPreImages,
                                                             numSteps, mode, acquisitionState) == asynSuccess) {

                                    // Check if the full scan has completed
                                    if ((receivedIndex == totSteps) && (acquisitionState)) {
                                        DEBUG(3, "Final image data but A1Soft completion flag not ready.");
                                        // Do NOT update lastIndex so the next poll re-enters this block
                                        // and reads the frame once acquisitionState drops to 0.
                                        continue;
                                    } else if (!getAcquisitionImage()) {
                                        // Try to read and process image data
                                        if (handleImageDataReading(currentIndex, receivedIndex, imageMode, numSteps, numScans,
                                                                  totSteps, mode, currentScanNumber, previousScanNumber,
                                                                  currentScanStepNumber, imageAcqCounter) == asynSuccess) {
                                            currentIndex = nextIndex;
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

                                DEBUG(3, "Latest acquisition scan parameters:")
                                DEBUG(3, "\tnumSteps=" << numSteps << ", currentIndex=" << currentIndex << ", receivedIndex=" << receivedIndex);
                                DEBUG(3, "\tnumScans=" << numScans << ", previousScanNumber=" << previousScanNumber << ", currentScanNumber=" << currentScanNumber);
                                DEBUG(3, "\tnumImages=" << numImages << ", imageAcqCounter=" << imageAcqCounter);

                            } else {
                                DEBUG(4, "Received image index is unchanged, Labview data frame hasn't updated yet.");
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
            if (!status){
                DEBUG(3, "Live image data read was successful.");
            } else {
                DEBUG(3, "Live image data read failed.");
                epicsThreadSleep(0.1);
            }
        } else {
            epicsThreadSleep(0.1);
        }
    }
}
