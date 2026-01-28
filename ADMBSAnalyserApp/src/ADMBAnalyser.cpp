#include <stddef.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <iostream>
#include <algorithm>
#include <iterator>
#include <sstream>
#include <typeinfo>
#include <unistd.h>
#include <arpa/inet.h>
#include <vector>
#include <ctime>
#include <utility>

#include <epicsTime.h>
#include <epicsThread.h>
#include <epicsEvent.h>
#include <epicsString.h>
#include <epicsStdio.h>
#include <epicsMutex.h>
#include <cantProceed.h>
#include <iocsh.h>

#include "ADDriver.h"
#include <epicsExport.h>
#include "rapidjson/rapidjson.h"
#include "rapidjson/document.h"

#include "ADMBAnalyser.h"
#include "EAVariable.h"

// unsigned int debug_level;
int debug_level;

static const char *driverName = "ADMBSAnalyser";

#define WRITEREAD_TIMEOUT 1.5
#define MAX_ENERGY_SCALE 100000
#define MAX_LENS_SCALE 2000
#define MAX_NO_OF_STEPS 2000


static void ADMBAnalyserTaskC(void *drvPvt)
{
    ADMBAnalyser *pPvt = (ADMBAnalyser *)drvPvt;
    pPvt->ADMBAnalyserTask();
}

static void ADMBAnalyserLiveDataTaskC(void *drvPvt)
{
    ADMBAnalyser *pPvt = (ADMBAnalyser *)drvPvt;
    pPvt->ADMBAnalyserLiveDataTask();
}

ADMBAnalyser::ADMBAnalyser(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort,
                         int maxBuffers, size_t maxMemory, int priority, int stackSize, int debugLevel)
            : ADDriver(portName, 4, 100, maxBuffers, maxMemory,
                asynEnumMask | asynFloat64ArrayMask, /* Interfaces that we implement */
                asynEnumMask | asynFloat64ArrayMask, /* Interfaces that do callbacks; No interfaces beyond those set in ADDriver.cpp */
                0, 1, /* ASYN_CANBLOCK=0, ASYN_MULTIDEVICE=0, autoConnect=1 */
                priority, stackSize)
{
    set_debug_level(debugLevel);
    
    const char *functionName = "ADMBAnalyser";

    srand(time(NULL));
    int status = asynSuccess;
    ADMBAnalyserParamsInstantiated_ = false;

    portUser_  = NULL;
    portDataUser_ = NULL;
    DEBUG(1, "portName="<<portName);
    DEBUG(1, "DriverPort="<<driverPort);
    DEBUG(1, "DriverDataPort="<<driverDataPort);
    strcpy(driverPort_, driverPort);
    strcpy(driverDataPort_, driverDataPort);
    strcpy(driverLiveDataPort_, driverLiveDataPort);
    
    this->energy_scale = (double *)calloc(MAX_ENERGY_SCALE, sizeof(epicsFloat64));
    this->lens_scale = (double *)calloc(MAX_LENS_SCALE, sizeof(epicsFloat64));

    // Create the parameters specific to the MBS electron analyser
    createEAParams();

    createParam(ADMBAnalyserConnectString,           asynParamInt32,    &ADMBAnalyserConnect_);
    createParam(ADMBAnalyserConnectedString,         asynParamInt32,    &ADMBAnalyserConnected_);
    createParam(ADMBAnalyserDataConnectedString,     asynParamInt32,    &ADMBAnalyserDataConnected_);
    createParam(ADMBAnalyserLiveDataConnectedString, asynParamInt32,    &ADMBAnalyserLiveDataConnected_);
    createParam(ADMBAnalyserPauseAcqString,          asynParamInt32,    &ADMBAnalyserPauseAcq_);
    createParam(ADMBAnalyserTotalProgressString,     asynParamInt32,    &ADMBAnalyserTotalProgress_);
    createParam(ADMBAnalyserPreProgressString,       asynParamInt32,    &ADMBAnalyserPreProgress_);
    createParam(ADMBAnalyserProgressCounterString,   asynParamInt32,    &ADMBAnalyserProgressCounter_);
    createParam(ADMBAnalyserProgressPctString,       asynParamInt32,    &ADMBAnalyserProgressPct_);
    createParam(ADMBAnalyserDetectorOffString,       asynParamInt32,    &ADMBAnalyserDetectorOff_);
    createParam(ADMBAnalyserDetOffOverrideString,    asynParamInt32,    &ADMBAnalyserDetOffOverride_);
    createParam(ADMBAnalyserEnergyScaleString,       asynParamFloat64Array,  &ADMBAnalyserEScale_);
    createParam(ADMBAnalyserLensScaleString,         asynParamFloat64Array,  &ADMBAnalyserLScale_);
    createParam(ADMBAnalyserStepNumberString,        asynParamInt32,         &ADMBAnalyserStepNumber_);
    createParam(ADMBAnalyserScanNumberString,        asynParamInt32,         &ADMBAnalyserScanNumber_);
    createParam(ADMBAnalyserScanTimeString,          asynParamFloat64,       &ADMBAnalyserScanTime_);
    createParam(ADMBAnalyserLastScanTimeString,      asynParamFloat64,       &ADMBAnalyserLastScanTime_);
    createParam(ADMBAnalyserAcquireTimeString,       asynParamFloat64,       &ADMBAnalyserAcquireTime_);
    createParam(ADMBAnalyserCompletedScansString,    asynParamInt32,         &ADMBAnalyserCompletedScans_);
    createParam(ADMBAnalyserAbortAfterScanString,    asynParamInt32,         &ADMBAnalyserAbortAfterScan_);

    /* Set some default values for parameters */
    status =  setStringParam (ADManufacturer, "MB Scientific");
    status |= setStringParam (ADModel, "Electron Analyser");
    
    char versionString[20];
    epicsSnprintf(versionString, sizeof(versionString), "%d.%d.%d", 
                  DRIVER_VERSION, DRIVER_REVISION, DRIVER_MODIFICATION);
    status |= setStringParam(NDDriverVersion, versionString);
    status |= setStringParam(ADSDKVersion, versionString);

    status |= setStringParam(ADSerialNumber, "000");
    status |= setStringParam(ADFirmwareVersion, "000");

    epicsInt32 colorMode = NDColorModeMono;
    status |= setIntegerParam(NDColorMode, colorMode);

    status |= setIntegerParam(NDDataType, 4);

    status |= setIntegerParam(ADMBAnalyserConnected_,          0);
    status |= setIntegerParam(ADMBAnalyserDataConnected_,      0);
    status |= setIntegerParam(ADMBAnalyserLiveDataConnected_,  0);
    status |= setIntegerParam(ADMBAnalyserPauseAcq_,           0);
    status |= setIntegerParam(ADMBAnalyserTotalProgress_,      0);
    status |= setIntegerParam(ADMBAnalyserPreProgress_,        0);
    status |= setIntegerParam(ADMBAnalyserProgressCounter_,    0);
    status |= setIntegerParam(ADMBAnalyserProgressPct_,        0);
    status |= setIntegerParam(NDArrayCallbacks,                1);
    status |= setIntegerParam(ADMBAnalyserDetectorOff_,        0);
    status |= setIntegerParam(ADMBAnalyserDetOffOverride_,     0);
    status |= setIntegerParam(ADMBAnalyserStepNumber_,         0);
    status |= setIntegerParam(ADMBAnalyserScanNumber_,         0);
    status |= setIntegerParam(ADMBAnalyserScanNumber_,         0);
    status |= setDoubleParam(ADMBAnalyserScanTime_,            0.0);
    status |= setDoubleParam(ADMBAnalyserLastScanTime_,        0.0);
    status |= setDoubleParam(ADMBAnalyserAcquireTime_,         0.0);
    status |= setIntegerParam(ADMBAnalyserCompletedScans_,     0);
    status |= setIntegerParam(ADMBAnalyserAbortAfterScan_,     0);

    if (status) {
        DEBUG(0, "" << functionName << ": unable to set camera parameters\n");
        return;
    }

    // Create the epicsEvents for signalling to the MBS Analyser task when acquisition starts
    this->startEventId_ = epicsEventCreate(epicsEventEmpty);
    if (!this->startEventId_){
      DEBUG(0, "" << driverName << ":" << functionName << " epicsEventCreate failure for start event\n");
      return;
    }

    // Create the epicsEvents for signalling to the MBS Analyser task when acquisition stops
    this->stopEventId_ = epicsEventCreate(epicsEventEmpty);
    if (!this->stopEventId_){
      DEBUG(0, "" << driverName << ":" << functionName << " epicsEventCreate failure for stop event\n");
      return;
    }

    // Setup flag to state this is our first connection
    firstConnect_ = true;
    this->liveMutex_ = epicsMutexCreate();
    status = makeConnection();
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " connection to MBS electron analyser failure\n");
        return;
    }

    /* Create the thread that updates the images */
    status = (epicsThreadCreate("ADMBAnalyserTask",
                                epicsThreadPriorityMedium,
                                RETURN_BUFFER_DATA*3,
                                (EPICSTHREADFUNC)ADMBAnalyserTaskC,
                                this) == NULL);
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " epicsThreadCreate failure for ADMBAnalyser task\n");
        return;
    }

    status = (epicsThreadCreate("ADMBAnalyserLiveDataTask",
                                epicsThreadPriorityMedium,
                                RETURN_BUFFER_DATA*3,
                                (EPICSTHREADFUNC)ADMBAnalyserLiveDataTaskC,
                                this) == NULL);
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " epicsThreadCreate failure for ADMBAnalyser Live Data task\n");
        return;
    }
}


ADMBAnalyser::~ADMBAnalyser()
{
    delete jg;
}


asynStatus ADMBAnalyser::readStatus()
{
    DEBUG(5, "ADMBAnalyser::readStatus() has been called.");

    int acquire;
    int connected;
    getIntegerParam(ADAcquire, &acquire);
    if (!acquire) {
        getIntegerParam(ADMBAnalyserConnected_, &connected);
        if (connected == 1) {
            this->unlock();
            DEBUG(2, "Calling getAll from readStatus");
            if (!getAll()) {
                DEBUG(3, "Read status is OK");
            } else {
                DEBUG(0, "Heartbeat failed, closing connection");
                this->disconnect();
            }
            this->lock();
        }
    }
    return asynSuccess;
}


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
    double time_diff;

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
                        status = asynDataStatsWriteRead(&acquisitionState, &receivedIndex, &receivedActScan);
                        DEBUG(4, "Acquisition running with status=" << acquisitionState << " and image index=" << receivedIndex);
                        
                        if (!status) {

                            if (receivedIndex != lastIndex) {
                                DEBUG(1, "Image index has been updated; index " << receivedIndex << " has been received.");
                                DEBUG(2, "\treceivedIndex=" << receivedIndex << ", currentIndex=" << currentIndex << ", lastIndex=" << lastIndex);
                                if (mode == "Swept") {
                                    DEBUG(2, "Swept mode loop: activeScan=" << receivedActScan << ", imageIndex=" << receivedIndex << ", statusFlag=" << acquisitionState);
                                } else {
                                    DEBUG(2, "Fixed/Dither mode loop: activeScan=" << receivedActScan << ", imageIndex=" << receivedIndex << ", statusFlag=" << acquisitionState);
                                }

                                if (receivedIndex < currentIndex) {
                                    // Check if we are receiving negative frames
                                    // In swept mode, negative index values are invalid images (pre-images); init hardcoded to -1033 in Labview.
                                    // If unlucky and the sweep scan has 1033 pre-images exactly, this first pre-image will be ignored in the progress count.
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
                                    }
                                    else {
                                        DEBUG(0, "ERROR: the image index received from Labview is somehow below what is expected.");
                                    }
                                }

                                else {

                                    // This may happen in the fixed/dither mode at high acquistition rates (<=0.1s).
                                    // TO DO: Check whether it could also happen in sweep mode?
                                    if (receivedIndex > currentIndex) {
                                        DEBUG(0, "ERROR: the image index received from Labview is somehow above what is expected.");
                                        
                                        // Try to overcome bug where last index from previous scan is received before first expected index
                                        if (currentIndex == 0) {
                                            DEBUG(0, "Ignoring Labview image with index " << receivedIndex << " as probably last scan's frame!");
                                            continue;
                                        }
                                        else if ((currentIndex + 1) % numSteps == 0)  // last frame of the scan
                                        {
                                            DEBUG(0, "Labview scan failed on last image of scan " << currentScanNumber << " by returning wrong index.")
                                            if (receivedIndex == (lastIndex + numSteps)) {
                                                DEBUG(0, "Received index " << receivedIndex << " from Labview, expected " << currentIndex);
                                                DEBUG(0, "Labview bug where frame index is shifted by an entire scan of " << numSteps << " frames.");
                                            }
                                            nextIndex = currentIndex + 1;
                                            receivedIndex = currentIndex;
                                        }
                                        
                                        else {
                                            int skip = receivedIndex - currentIndex;
                                            DEBUG(0, "Missing " << skip << " frame(s) at index " << currentIndex << " in " << mode << " mode.");

                                            // Correct expected index for next frame.
                                            currentIndex = receivedIndex;
                                            nextIndex = receivedIndex + 1;
                                            if (mode != "Swept") { currentScanNumber = receivedIndex; }
                                        }
                                    }

                                    // Case we're interested in, i.e. (receivedIndex == currentIndex)
                                    else {    
                                        DEBUG(1, "Expected data frame has been received.");
                                        // Increment expected index for next frame.
                                        nextIndex = currentIndex + 1;
                                    }

                                    // Check if the full scan has completed
                                    DEBUG(4, "Scan completion progress: receivedIndex=" << receivedIndex << ", totSteps=" << totSteps);
                                    if ((receivedIndex == totSteps) && (acquisitionState)) {
                                        DEBUG(3, "Final image data but A1Soft completion flag not ready.");
                                        continue;
                                    }

                                    // Try to capture the image data generated by the Labview application.
                                    if (!getAcquisitionImage()) {
                                        // Overcome issue from A1Soft about Image32Main being reset in fixed mode for the last scan
                                        if ((mode != "Swept") && (currentScanNumber == numScans)) {
                                            last_scan_ = true;
                                            DEBUG(4, "Last scan iteration detected.")
                                        }
                                        
                                        // Read image data if available.
                                        status = asynDataWriteRead(currentIndex, &receivedIndex);
                                        
                                        // Update the measurement time progress following data reading.
                                        epicsTimeGetCurrent(&scanCurrent_);
                                        // Update the total acquisition time.
                                        time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
                                        setDoubleParam(ADMBAnalyserAcquireTime_, time_diff);
                                        // Update the current scan time.
                                        time_diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
                                        setDoubleParam(ADMBAnalyserScanTime_, time_diff);
                                        
                                        // If no error returned from data reading process, then update the acquisition parameters.
                                        if (!status) {
                                            DEBUG(0, "Successful data frame read for image index " << receivedIndex << ".");
                                            imageAcqCounter++;
                                            setIntegerParam(ADNumExposuresCounter, imageAcqCounter);
                                            if (totSteps > 0){
                                                // Update progress bar only if not in infinite acquisition mode (i.e. scan=0).
                                                setIntegerParam(ADMBAnalyserProgressPct_, (imageAcqCounter * 100 / totSteps));
                                            }
                                            setIntegerParam(ADMBAnalyserProgressCounter_, imageAcqCounter);

                                            // Check if the current scan has completed
                                            if ((mode != "Swept") || (imageAcqCounter % numSteps == 0)) {
                                                // Update the scan counter.
                                                previousScanNumber = currentScanNumber;
                                                // Update the time record for the scan that has just completed.
                                                setDoubleParam(ADMBAnalyserLastScanTime_, time_diff);
                                                // Reset the start time of the next scan.
                                                epicsTimeGetCurrent(&scanStart_);
                                                // Reset the preimage counters for the swept mode.
                                                currentPreImage = 0;
                                                setIntegerParam(ADMBAnalyserPreProgress_, (currentPreImage * 100 / totPreImages));
                                            }

                                            // Update the image acquisition progress	
                                            if (currentScanNumber < numScans){
                                                if (mode == "Swept"){
                                                    // if ((currentIndex % numSteps) == 0){
                                                    if ((nextIndex % numSteps) == 0){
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

                                            currentIndex = nextIndex;

                                            callParamCallbacks();
                                            jg->refresh();

                                        }
                                        else if (status == 1){
                                            DEBUG(0, "Timeout error, image data not available to read yet.");
                                        }
                                        else {
                                            // TO DO: check if necessary to break out of loop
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

                            // If 'abort after scan' is set, then stop here.
                            getIntegerParam(ADMBAnalyserAbortAfterScan_, &abortAfterScan);
                            
                            if (abortAfterScan != 0) {
                                int completedScans;
                                getIntegerParam(ADMBAnalyserCompletedScans_, &completedScans);
                                if ((mode == "Swept") && (abortScanNumber == -1)) {
                                    abortScanNumber = completedScans + 1;
                                    DEBUG(2, "Setting abort current scan number to :" << abortScanNumber);
                                } else if ((mode != "Swept") || ((mode == "Swept") && (abortScanNumber == completedScans))) {
                                    DEBUG(0, "Aborting after scan " << completedScans << "- turn on detector override and set acquire off");
                                    setIntegerParam(ADMBAnalyserDetOffOverride_, 0);
                                    setIntegerParam(ADAcquire, 0);
                                }
                            }

                        } else {
                            DEBUG(0, "ERROR: updating of image acquisition statuses failed.");
                        }

                    } else {
                        DEBUG(0, "ERROR: image acquisition status query to Labview has failed.");
                        setIntegerParam(ADAcquire, 0);
                        setIntegerParam(ADStatus, ADStatusError);
                        setStringParam(ADStatusMessage, "ERROR: failed stats command");
                    }

                    callParamCallbacks();
                    
                    getIntegerParam(ADAcquire, &acquire);
                    if (!acquire) {
                        DEBUG(0, "Acquisition loop - stopAcquisition() called");
                        stopAcquisition();
                        detectorAutoOff();
                        // Send notification to waiting thread
                        epicsEventSignal(this->stopEventId_);
                    }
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


void ADMBAnalyser::setEnergyScales()
{
    DEBUG(5, "ADMBAnalyser::setEnergyScales() has been called.");

    int numSteps = getEAParam("numSteps")->getIntValue();
    if (numSteps < 1) {
        numSteps = 1;
    }

    DEBUG(1, "Setting up the Analyser energy scale.");
    memset(this->energy_scale, 0, MAX_ENERGY_SCALE);
    double escalemin = getEAParam("EScaleMin")->getDoubleValue();
    double escalemult = getEAParam("EScaleMult")->getDoubleValue();
    double *dptr = this->energy_scale;
    for (int index = 0; index < numSteps; index++) {
        *dptr = escalemin + ((double)index * escalemult);
        dptr++;
    }
    doCallbacksFloat64Array(this->energy_scale, numSteps, ADMBAnalyserEScale_, 0);

    DEBUG(1, "Setting up the Analyser lens scale.");
    memset(this->lens_scale, 0, MAX_LENS_SCALE);
    double lscalemin = getEAParam("XScaleMin")->getDoubleValue();
    double lscalemult = getEAParam("XScaleMult")->getDoubleValue();
    int numSlices = getEAParam("numSlice")->getIntValue();
    dptr = this->lens_scale;
    for (int index = 0; index < numSlices; index++) {
        *dptr = lscalemin + ((double)index * lscalemult);
        dptr++;
    }
    doCallbacksFloat64Array(this->lens_scale, numSlices, ADMBAnalyserLScale_, 0);
}


asynStatus ADMBAnalyser::getSpectra()
{
    DEBUG(5, "ADMBAnalyser::getSpectra() has been called.");

    EASpectrum Spec_EDC;
    Spec_EDC.type = EDC;
    Spec_EDC.index = 0;

    EASpectrum Spec_Y;
    Spec_Y.type = Y_DISTRIBUTION;
    Spec_Y.index = 0;

    // asynStatus status = asynSuccess;
    int status;
    char cmd[EA_MAX_STRING];

    std::string jsonOut(jg->getSpectrum(Spec_EDC));
    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, RETURN_BUFFER);

    jsonOut = jg->getSpectrum(Spec_Y);
    sprintf(cmd, jsonOut.c_str() );
    status |= asynWriteRead(cmd, RETURN_BUFFER);

    return (asynStatus)status;
}


epicsInt32 ADMBAnalyser::byteArrayToInt32(const char* byteArray)
/**
 * Convert a byte array to the equivalent epicsInt32 value.
 */
{
    epicsInt32 result;
    std::memcpy(&result, byteArray, sizeof(epicsInt32));
    // if (result) { DEBUG(5, "BYTE to INT: " << result); }
    return result;
}


void ADMBAnalyser::int32ToByteArray(epicsInt32 value, char* byteArray)
/**
 * Convert an epicsInt32 value to the equivalent byte array.
 */
{
    // if (value) { DEBUG(5, "INT to BYTE: " << value); }
    std::memcpy(byteArray, &value, sizeof(epicsInt32));
}


char* ADMBAnalyser::substract_images(const char* image1, const char* image2, int length, int dataSize)
/**
 * Get the difference between two image data arrays.
 * Required to overcome Labview Image32Main data being reset for the last scan in fixed mode.
 * 
 * @param image1 input data array to substract background from 
 * @param image2 input background data array to substract
 * @param length number of elements in the data array 
 * @param dataSize size of each element in bytes
 * 
 * @returns a new data array consisting of the difference between the two input arrays
 */
{
    DEBUG(5, "ADMBAnalyser::substract_images(const char*, const char*, int, int) has been called.");

    // Initialise 1D array which will be filled with the difference in data
    char *imageBuff_delta_ = new char[length*dataSize];

    epicsInt32 result;
    char *buff1_val = new char[dataSize];
    char *buff2_val = new char[dataSize];
    char *resultByteArray = new char[dataSize];
    for (int i = 0, n = 0; i < length; i++, n = i*dataSize) {
        // Extract corresponding byte arrays for each image
        memcpy(buff1_val, &image1[n], dataSize);
        memcpy(buff2_val, &image2[n], dataSize);
        // Convert byte arrays to epicsInt32 values and perform substraction
        result = byteArrayToInt32(buff1_val) - byteArrayToInt32(buff2_val);
        // Convert the result back to a byte array
        int32ToByteArray(result, resultByteArray);
        // Insert the resulting value array into the new substracted image array
        std::copy(&resultByteArray[0], &resultByteArray[dataSize], &imageBuff_delta_[n]);
    }
    delete[] buff1_val;
    delete[] buff2_val;
    delete[] resultByteArray;

    return imageBuff_delta_;
}


asynStatus ADMBAnalyser::dataCallback(char *pDataIn, int width, int height, int index)
{
    DEBUG(3, "ADMBAnalyser::dataCallback(char*, int, int, int) has been called.");

    DEBUG(1, "Image Data Callback...");
    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 2;
    size_t dims[ndims]; //dimentions width, height, depth etc
    int arrayCallbacks;
    int arrayCounter;
    int dataSize = sizeof(epicsInt32);
    epicsTimeStamp timeStamp;

    dims[0] = width;
    dims[1] = height;
    DEBUG(4, "Callback array dimensions: " << dims[0] << "," << dims[1]);

    // Get the current time
    epicsTimeGetCurrent(&timeStamp);
    getIntegerParam(NDArrayCounter, &arrayCounter);
    DEBUG(4, "Array counter value before data callback:" << arrayCounter);

    // Allocate a new image buffer
    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*dataSize, NULL);

    //Flip image
    char *imageBuffer = new char[width*height*dataSize];
    for (int i = 0; i < height; i++) {
        std::copy ( &pDataIn[i*width*dataSize], &pDataIn[((i+1)*width*dataSize)], &imageBuffer[((width*height)-(width*(i+1)))*dataSize] );
    }

    // Required as temporary fix to Image32Main = 0 for last scan in fixed mode (Labview design)
    if ((last_scan_) && (t_Image == t_ImageBuff)){
        DEBUG(3, "Calculating Image32Main data for the last acquisition scan.");

        char *imageBuffer2 = new char[width*height*dataSize];
        memcpy(imageBuffer2, imageBuffer, dims[0]*dims[1]*dataSize);
        int length = width * height;

        char *pImageDelta = substract_images(imageBuffer2, (char*)(this->pArrays[2]->pData), length, dataSize);
        DEBUG(4, "Overwriting last Image32Main data with corrected value.");
        memcpy(this->pArrays[2]->pData, pImageDelta, dims[0]*dims[1]*dataSize);
        
        delete[] pImageDelta;
        
        getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
        if (arrayCallbacks) {
            DEBUG(4, "NDArray callback for the corrected Image32Main data.");
            // Must release the lock to prevent a potential deadlock.
            unlock();
            doCallbacksGenericPointer(this->pArrays[2], NDArrayData, 2);
            lock();
        }
        delete[] imageBuffer2;
    }

    // Sanity check that the image contains data
    if (debug_level >= 4) {
        std::vector<char> pos_data;
        int counter = 0;
        for (char* p = imageBuffer; p != imageBuffer + sizeof(imageBuffer) / sizeof(imageBuffer[0]); ++p) {
            char val = *p;
            // std::cout << val << " ";
            if (val != '0'){
                // std::cout << "=== values: " << val << " ";
                counter++;
                pos_data.push_back(val);
            }
        }
        DEBUG(4, "Data callback: " << counter << " non-zero values received.");
    }

    // Update the NDArray data and attributes.
    memcpy(pImage->pData, imageBuffer, dims[0]*dims[1]*dataSize);
    pImage->dataType = NDInt32;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->dims[1].size = dims[1];
    pImage->dims[1].offset = 0;
    pImage->dims[1].binning = 1;
    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);
    // pImage->uniqueId = imageCounter;  // will need to pass imageCounter into this method, or just do getIntegerParam here (don't increment in this method)
    pImage->uniqueId = arrayCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    // Get any attributes that have been defined for this driver
    this->getAttributes(pImage->pAttributeList); // read from an XML file

    // Required as temporary fix to Image32Main being reset for the last scan in fixed mode
    if (!((last_scan_) && (t_Image == t_ImageMain32))) {
        DEBUG(4, "NDArray data callback.");
        getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
        if (arrayCallbacks) {
            /* Must release the lock here, or we can get into a deadlock, because we can
            * block on the plugin lock, and the plugin can be calling us */
            unlock();
            doCallbacksGenericPointer(pImage, NDArrayData, index);
            lock();
        }
    } else {
        DEBUG(4, "Labview bug -- Received data will be null.");
        DEBUG(4, "Don't push it to callbacks, just save generic image info to pArrays");
    }

    // Most recent good image buffer was saved so it can be used in the readADImage function, now release it.
    if (this->pArrays[index]) this->pArrays[index]->release();
    this->pArrays[index] = pImage;

    // Update any changed parameters.
    callParamCallbacks();

    delete[] imageBuffer;

    // Sanity check that the image substraction process was correct
    if ((last_scan_) && (t_Image == t_ImageBuff)){
        if (debug_level >= 4) {
            NDArrayInfo_t arrayInfo;

            this->pArrays[index]->getInfo(&arrayInfo);
            DEBUG(4, "Old image buffer data:");
            DEBUG(4, "\tlength=" << arrayInfo.nElements << ", nbytes=" << arrayInfo.totalBytes << ", size=" << arrayInfo.xSize << "x" << arrayInfo.ySize);

            this->pArrays[2]->getInfo(&arrayInfo);
            DEBUG(4, "New Image32Main data:");
            DEBUG(4, "\tlength=" << arrayInfo.nElements << ", nbytes=" << arrayInfo.totalBytes << ", size=" << arrayInfo.xSize << "x" << arrayInfo.ySize);
        }
    }

    return status;
}


asynStatus ADMBAnalyser::liveDataCallback(char *pDataIn, int width, int height, int index=1)
{
    DEBUG(3, "ADMBAnalyser::liveDataCallback(char*, int, int, int) has been called.");

    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 2;
    size_t dims[ndims]; //dimentions width, height, depth etc
    int arrayCallbacks;
    int imageCounter = 0;
    int dataSize = sizeof(epicsInt32);
    epicsTimeStamp timeStamp;

    this->lock();

    dims[0] = width;
    dims[1] = height;

    // Get the current time
    epicsTimeGetCurrent(&timeStamp);

    // Allocate a new image buffer
    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*dataSize, NULL);

    //Flip image
    char *imageBuffer = new char[width*height*dataSize];
    for (int i = 0; i < height; i++) {
        std::copy ( &pDataIn[i*width*dataSize], &pDataIn[((i+1)*width-1)*dataSize], &imageBuffer[((width*height)-(width*(i+1)))*dataSize] );
    }

    // Update the NDArray data and attributes.
    memcpy(pImage->pData, imageBuffer, dims[0]*dims[1]*dataSize);
    pImage->dataType = NDInt32;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->dims[1].size = dims[1];
    pImage->dims[1].offset = 0;
    pImage->dims[1].binning = 1;
    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);
    // pImage->uniqueId = imageCounter;  // will need to pass imageCounter into this method, or just do getIntegerParam here (don't increment in this method)
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    // Get any attributes that have been defined for this driver
    this->getAttributes(pImage->pAttributeList); // read from an XML file

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        DEBUG(4, "NDArray live data callback.");
        // Must release the lock to prevent a potential deadlock.
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, index);
        lock();
    }

    /* We save the most recent good image buffer so it can be used in the
     * readADImage function.  Now release it. */
    if (this->pArrays[index]) this->pArrays[index]->release();
    this->pArrays[index] = pImage;

    // Update any changed parameters.
    callParamCallbacks();

    delete[] imageBuffer;
    this->unlock();

    return status;
}


asynStatus ADMBAnalyser::getImageSize()
/**
 * Update the Json generator and areaDetector parameters with the current image size values.
 * Image sizes cannot be modified in EPICS; values must be changed through Labview A1Soft.
 */
{
    DEBUG(3, "ADMBAnalyser::getImageSize() has been called.");
    DEBUG(1, "Updating image dimensions...");

    int xStart = getEAParam("startX")->getIntValue();
    int xEnd   = getEAParam("endX")->getIntValue();
    int yStart = getEAParam("startY")->getIntValue();
    int yEnd   = getEAParam("endY")->getIntValue();
    int xBin   = getEAParam("softBinX")->getIntValue(); 
    int yBin   = getEAParam("softBinY")->getIntValue(); 
    int xWidth = xEnd - xStart + 1;
    int yWidth = yEnd - yStart + 1;

    if (xBin == 0) { xBin = 1; }
    if (yBin == 0) { yBin = 1; }
    jg->ADParamSet.ADMinX = xStart;
    jg->ADParamSet.ADMinY = yStart;
    jg->ADParamSet.ADSizeX = xWidth;
    jg->ADParamSet.ADSizeY = yWidth;
    jg->ADParamSet.ADBinX = xBin;
    jg->ADParamSet.ADBinY = yBin;
    // Sensor size is the maximum sensor size, ignore the minimum limits
    int xMax = getEAParam("endX")->getIntMax();
    jg->ADParamSet.ADMaxSizeX = (xMax == 0) ? getEAParam("endX")->getIntValue() : xMax;
    int yMax = getEAParam("endY")->getIntMax();
    jg->ADParamSet.ADMaxSizeY = (yMax == 0) ? getEAParam("endY")->getIntValue() : yMax;
    jg->ADParamSet.NDArraySizeX = xWidth;// / xBin;
    jg->ADParamSet.NDArraySizeY = yWidth;// / yBin;

    setIntegerParam(ADMinX, jg->ADParamSet.ADMinX);
    setIntegerParam(ADMinY, jg->ADParamSet.ADMinY);
    setIntegerParam(ADBinX, jg->ADParamSet.ADBinX);
    setIntegerParam(ADBinY, jg->ADParamSet.ADBinY);
    setIntegerParam(ADSizeX, jg->ADParamSet.ADSizeX);
    setIntegerParam(ADSizeY, jg->ADParamSet.ADSizeY);
    setIntegerParam(ADMaxSizeX, jg->ADParamSet.ADMaxSizeX);
    setIntegerParam(ADMaxSizeY, jg->ADParamSet.ADMaxSizeY);
    setIntegerParam(NDArraySizeX, jg->ADParamSet.NDArraySizeX);
    setIntegerParam(NDArraySizeY, jg->ADParamSet.NDArraySizeY);
    setIntegerParam(NDArraySize , jg->ADParamSet.ADMaxSizeX * jg->ADParamSet.ADMaxSizeY * sizeof(epicsInt32));
    callParamCallbacks();

    int mx, my;
    getIntegerParam(ADMaxSizeX, &mx);
    getIntegerParam(ADMaxSizeY, &my);

    DEBUG(4, "Read startX: " << xStart);
    DEBUG(4, "Read endX: " << xEnd);
    DEBUG(4, "Read startY: " << yStart);
    DEBUG(4, "Read endY: " << xEnd);
    DEBUG(4, "Read softBinX: " << xBin);
    DEBUG(4, "Read softBinY: " << yBin);
    DEBUG(4, "Read xWidth: " << xWidth);
    DEBUG(4, "Read yWidth: " << yWidth);
    DEBUG(4, "Read maxX: " << mx);
    DEBUG(4, "Read maxY: " << my);

    return asynSuccess;
}


asynStatus ADMBAnalyser::specCallback(EASpectrum spec)
{
    DEBUG(3, "ADMBAnalyser::specCallback(EASpectrum) has been called.");
    DEBUG(1, "Spectrum callback...");

    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 1;
    size_t dims[ndims]; //dimentions width, height, depth etc
    int arrayCallbacks;
    int imageCounter;
    epicsTimeStamp timeStamp;
    
    // Get the current time
    epicsTimeGetCurrent(&timeStamp);
    getIntegerParam(NDArrayCounter, &imageCounter);

    const std::vector<double> spectrum_array = spec.spectrum_array;
    dims[0] = spectrum_array.size();

    // Allocate a new image buffer and update NDArray data
    pImage = this->pNDArrayPool->alloc(ndims, dims, NDFloat64, dims[0]*sizeof(epicsFloat64), NULL);
    memcpy(pImage->pData, &(*spectrum_array.begin()), dims[0]*sizeof(epicsFloat64));
    pImage->dataType = NDFloat64;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    // Get any attributes that have been defined for this driver
    this->getAttributes(pImage->pAttributeList); // read from an XML file

    // Select the NDArray associated with the type of spectrum.
    int i = 1;
    if (spec.type == EDC) { i = 1; }
    else if (spec.type == Y_DISTRIBUTION) { i = 2; }

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        // Must release the lock to prevent a potential deadlock.
        DEBUG(4, "NDArray spectrum data callback.");
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, i);
        lock();
    }

    // Most recent good image buffer was saved so it can be used in the readADImage function, now release it.
    if (this->pArrays[i]) this->pArrays[i]->release();
    this->pArrays[i] = pImage;

    // Update any changed parameters.
    callParamCallbacks();

    return status;
}


asynStatus ADMBAnalyser::hardcodeDefaults()
{
    DEBUG(3, "ADMBAnalyser::hardcodeDefaults() has been called.");

    int status = asynSuccess;
    std::vector<EAVariable*> v;
    char cmd[EA_MAX_STRING];

    int dither_steps = 18;
    float centre_KE = 200.0;

    //  Set the number of dither steps (mode must be set to dither first).
    DEBUG(0, "Setting default number of dither steps to " << dither_steps);
    setEAParam(AcqMode, "Dither");
    v.clear();
    v.push_back(getEAParam(AcqMode));
    std::string jsonOutDM(jg->put(v));
    sprintf(cmd, jsonOutDM.c_str() );

    setEAParam(DithSteps, dither_steps);
    v.clear();
    v.push_back(getEAParam(DithSteps));
    std::string jsonOutDS(jg->put(v));
    sprintf(cmd, jsonOutDS.c_str() );
    status |= asynWriteRead(cmd, EA_MAX_STRING);

    setEAParam(AcqMode, "Fixed");
    v.clear();
    v.push_back(getEAParam(AcqMode));
    std::string jsonOutFM(jg->put(v));
    sprintf(cmd, jsonOutFM.c_str() );

    // Set the centre kinetic energy.
    DEBUG(0, "Setting default centre kinetic energy to " << centre_KE);
    setEAParam(CentreKE, centre_KE);
    v.clear();
    v.push_back(getEAParam(CentreKE));
    std::string jsonOutKE(jg->put(v));
    sprintf(cmd, jsonOutKE.c_str() );
    status |= asynWriteRead(cmd, EA_MAX_STRING);

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::makeConnection()
{
    DEBUG(3, "ADMBAnalyser::makeConnection() has been called.");

    int status = asynSuccess;

    // Establish connection to the different asyn ports.
    status = connect();
    status |= connectData();
    status |= connectLiveData();

    if (status == asynSuccess) {

        if (firstConnect_){
            // Create a Json configuration which will regroup the current analysr parameters.
            jg = new JsonGenerator();
            jg->UpdateADParamSet();
            DEBUG(0, "New Json generator instance created.");

            // Abort any potential running acquisition.
            status |= stopAcquisition();
            status |= detectorOff();

            // Hardcode a few analyser default values.
            status |= hardcodeDefaults();

            firstConnect_ = false;
        }

        if (!ADMBAnalyserParamsInstantiated_){
            DEBUG(0, "First connection to analyser, initialising parameters...");

            if (!getAll()) {
                DEBUG(0, "Created " << paramMap.size() << " Electron Analyser parameters.");
                printParams();
                status |= getImageSize();
                status |= validateImageSize();
                pushParams();
                ADMBAnalyserParamsInstantiated_ = true;
            } else {
                DEBUG(0, "ERROR: failed to recover EA parameters from Json generator.");
                status |= setIntegerParam(ADStatus, ADStatusError);
                status |= setStringParam(ADStatusMessage, "Failed to get EA parameters");
                status |= setIntegerParam(ADMBAnalyserConnected_, 0);
            }
        } else {
            DEBUG(0, "Reconnection to analyser, parameters already instantiated.");
            status |= setIntegerParam(ADStatus, ADStatusIdle);
            status |= setStringParam(ADStatusMessage, "Analyser connected, parameters instantiated");
        }

    } else {
        DEBUG(0, "Connection to analyser failed.");
        setIntegerParam(ADStatus, ADStatusError);
        setStringParam(ADStatusMessage, "Failed to reconnect to LabVIEW");
        status = asynError;
    }

    callParamCallbacks();
    
    return (asynStatus)status;
}


asynStatus ADMBAnalyser::connect()
{
    DEBUG(3, "ADMBAnalyser::connect() has been called.");

    int status = 0;

    // Connect our Asyn user to the low level port that is a parameter to this constructor
    status = asynPortConnect(driverPort_, 0, &portUser_, "\r\n", "\r\n");

    // Force reconnection to the control channel to ensure the LabVIEW application
    // hasn't closed the connection due to inactivity
    asynUser *tmp;
    status = pasynCommonSyncIO->connect(driverPort_, 0, &tmp, NULL);
    pasynManager->waitConnect(tmp, 0.5);
    pasynManager->waitConnect(portUser_, 0.5);
    tmp->timeout = 0.5;
    portUser_->timeout = 0.5;
    status |= pasynCommonSyncIO->disconnectDevice(tmp);
    status |= pasynCommonSyncIO->connectDevice(tmp);
    // Must wait for a short while here, otherwise the LabVIEW application doesn't see the first message.
    sleep(1);

    if (status != asynSuccess){
        DEBUG(0, "Connection Failure when attempting to connect to port " << driverPort_);
        status |= setIntegerParam(ADMBAnalyserConnected_, 0);
    } else {
        DEBUG(0, "Connection Success, using port " << driverPort_);
        status |= setIntegerParam(ADMBAnalyserConnected_, 1);
    }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::connectData()
{
    DEBUG(3, "ADMBAnalyser::connectData() has been called.");

    int status = asynSuccess;
    status = pasynOctetSyncIO->connect(driverDataPort_, 0, &portDataUser_, NULL);

    if (!firstConnect_) {
        pasynCommonSyncIO->disconnectDevice(portDataUser_);
        pasynCommonSyncIO->connectDevice(portDataUser_);
    }
    if (status != asynSuccess) {
        DEBUG(0, "Data Connection Failure when attempting to connect to port " << driverDataPort_);
        status |= setIntegerParam(ADMBAnalyserDataConnected_, 0);
    } else {
        DEBUG(0, "Data Connection Success, using port " << driverDataPort_);
        status |= setIntegerParam(ADMBAnalyserDataConnected_, 1);
    }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::connectLiveData()
{
    DEBUG(3, "ADMBAnalyser::connectLiveData() has been called.");

    epicsMutexMustLock(liveMutex_);
    int status = asynSuccess;
    status = pasynOctetSyncIO->connect(driverLiveDataPort_, 0, &portLiveDataUser_, NULL);

    if (!firstConnect_){
        pasynCommonSyncIO->disconnectDevice(portLiveDataUser_);
        pasynCommonSyncIO->connectDevice(portLiveDataUser_);
    }
    epicsMutexUnlock(liveMutex_);

    if (status != asynSuccess){
        DEBUG(0, "Live Data Connection Failure when attempting to connect to port " << driverLiveDataPort_);
        status |= setIntegerParam(ADMBAnalyserLiveDataConnected_, 0);
    } else {
        DEBUG(0, "Live Data Connection Success, using port " << driverLiveDataPort_);
        status |= setIntegerParam(ADMBAnalyserLiveDataConnected_, 1);
    }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::disconnect()
{
    DEBUG(3, "ADMBAnalyser::disconnect() has been called.");

    int status = 0;
    int connected;
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (connected == 1) {
        // Disconnect our Asyn user from the low level ports.
        if (asynPortDisconnect(portUser_) != asynSuccess) {
            DEBUG(0, "Failed to disconnect to low level asynOctetSyncIO port" << driverPort_);
            status = asynError;
        }
        if (asynPortDisconnect(portDataUser_) != asynSuccess) {
            DEBUG(0, "Failed to disconnect to low level asynOctetSyncIO port" << driverDataPort_);
            status = asynError;
        }
        epicsMutexMustLock(liveMutex_);
        pasynCommonSyncIO->disconnectDevice(portLiveDataUser_);
        if (asynPortDisconnect(portLiveDataUser_) != asynSuccess){
            DEBUG(0, "Failed to disconnect to low level asynOctetSyncIO port" << driverLiveDataPort_);
            status = asynError;
        }
        epicsMutexUnlock(liveMutex_);

        status |= setIntegerParam(ADMBAnalyserConnected_,         0);
        status |= setIntegerParam(ADMBAnalyserDataConnected_,     0);
        status |= setIntegerParam(ADMBAnalyserLiveDataConnected_, 0);
        status |= setIntegerParam(ADStatus, ADStatusError);
        status |= setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
        callParamCallbacks();
    }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::asynPortConnect(const char *port, int addr, asynUser **ppasynUser, const char *inputEos, const char *outputEos)
{
    DEBUG(3, "ADMBAnalyser::asynPortConnect(const char*, int, asynUser**, const char*, const char*) has been called.");

    int status;
    status = pasynOctetSyncIO->connect(port, addr, ppasynUser, NULL);
    if (status) { return asynError; }

    status = pasynOctetSyncIO->setInputEos(*ppasynUser, inputEos, strlen(inputEos));
    status |= pasynOctetSyncIO->setOutputEos(*ppasynUser, outputEos, strlen(outputEos));

    // Record that we are connected
    if (addr == 0) { setIntegerParam(ADMBAnalyserConnected_, 1); }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::asynPortDisconnect(asynUser *pasynUser)
{
    DEBUG(3, "ADMBAnalyser::asynPortDisconnect(asynUser*) has been called.");

    asynStatus status = asynSuccess;

    status = pasynOctetSyncIO->disconnect(pasynUser);
    if (status) {
        DEBUG(1, "Asyn port disconnection failed.");
    }
    // Record that we are not connected
    setIntegerParam(ADMBAnalyserConnected_, 0);

    return status;
}


asynStatus ADMBAnalyser::asynWriteRead(const char *command, int returnBufferSize = EA_MAX_STRING)
{
    DEBUG(3, "ADMBAnalyser::asynWriteRead(const char*, int) has been called.");

    int status = 0;
    int eomReason;
    size_t nwrite = 0;
    size_t nread = 0;
    char sendString[EA_MAX_STRING];
    char replyArray[returnBufferSize];

    // Only proceed if we are connected.
    int connected;
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (connected == 1) {
        DEBUG(5, "AsynWriteRead...");

        pasynOctetSyncIO->flush(portUser_); 

        sprintf(sendString, "%s", command);
        std::string sstr(sendString);
        if (sstr.find(std::string("{\"cmd\":\"GET\"")) != std::string::npos) {
            DEBUG(1, "Message sent to Labview: " << sendString);
        }

        status = pasynOctetSyncIO->writeRead(portUser_ ,
            sendString, strlen(sendString),
            replyArray, returnBufferSize,
            WRITEREAD_TIMEOUT * 16.0,
            &nwrite, &nread, &eomReason );
        replyArray[nread]='\0';

        if (sstr.find(std::string("{\"cmd\":\"GET\"")) != std::string::npos) {
            DEBUG(1, "Response received from Labview: " << replyArray);
        }

        status |= tryWriteReadCommand(*jg, replyArray);
        if (jg->rpnse != OK){
            return asynError;
        }
    }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::tryWriteReadCommand(JsonGenerator &jg, char replyArray[EA_MAX_STRING])
{
    DEBUG(3, "ADMBAnalyser::tryWriteReadCommand(JsonGenerator, char[]) has been called.");

    if (jg.parseResponse(replyArray)) {
        DEBUG(0, "ERROR parsing json");
        return asynError;
    }

    if ((jg.currentReplyIndex() != jg.currentCommandIndex()) && (jg.currentReplyIndex() != 0)) {
        DEBUG(0, "ERROR: Received out of order reply. Sent #" << jg.currentCommandIndex() << ", received #" << jg.currentReplyIndex());
        doJsonCommand(jg);
        return asynError;
    }
    else if (jg.currentReplyIndex() == jg.currentCommandIndex()) {
        DEBUG(4, "Reply index matches current command index: " << jg.currentReplyIndex());
        asynStatus status = doJsonCommand(jg);
        if (!status){
            // Check for error response
            std::string err = jg.get_error_string();
            if (err != ""){
                DEBUG(0, "ERROR: " << jg.get_error_string().c_str());
                setStringParam(ADStatusMessage, jg.get_error_string().c_str());
                setIntegerParam(ADStatus, ADStatusError);
                callParamCallbacks();
                return asynError;
            }
        }
        return status;
    }
    return asynError;
}


asynStatus ADMBAnalyser::doJsonCommand(JsonGenerator &jg)
{
    DEBUG(3, "ADMBAnalyser::doJsonCommand(JsonGenerator) has been called.");

    asynStatus status = asynSuccess;

    if (jg.cmd == SPECTRUM) {
        DEBUG(2, "Importing spectrum...");
        if (jg.spectrum.spectrum_array.size() == 0) {
            DEBUG(2, "Parsed empty array, skipping callback");
        } else {
            status = specCallback(jg.spectrum);
        }      
    }
    else if(jg.cmd == ACTION) {
        switch (jg.act) {
            case START: DEBUG(2, "ACTION: START");break;
            case END: DEBUG(2, "ACTION: END");break;
            case GET_IMG: DEBUG(2, "ACTION: GET_IMG");break;
            case MONITOR_ON: DEBUG(2, "ACTION: MONITOR_ON");break;
            case MONITOR_OFF: DEBUG(2, "ACTION: MONITOR_OFF");break;
            case DETECTOR_OFF: DEBUG(2, "ACTION: DETECTOR_OFF");break;
            default: DEBUG(2, "ACTION: UNKNOWN");break;
        }
    }
    else {
        DEBUG(3, "Received Json Command: " << jg.cmd);
        if (jg.rpnse == OK) {
            DEBUG(2, "Importing " << jg.returnVariables.size() << " variables from json document.");
            status = updateParameters();
        }
    }

    return status;
}


asynStatus ADMBAnalyser::flushData() 
{
    DEBUG(3, "ADMBAnalyser::flushData() has been called.");

    int eomReason;
    size_t nread = 1;
    char replyArray[RETURN_BUFFER_DATA] = {0};

    while (nread != 0){
        pasynOctetSyncIO->read(portDataUser_ ,replyArray, RETURN_BUFFER_DATA, 0, &nread, &eomReason);
        if (nread > 0){
            DEBUG(2, "Data channel flushed " << nread << " bytes");
            epicsThreadSleep(0.01);
        }
    }

    return asynSuccess;
}


asynStatus ADMBAnalyser::flushLiveData() 
{
    DEBUG(3, "ADMBAnalyser::flushLiveData() has been called.");

    int eomReason;
    size_t nread = 1;
    char replyArray[RETURN_BUFFER_DATA] = {0};

    while (nread != 0){
        pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray, RETURN_BUFFER_DATA, 0, &nread, &eomReason);
        if (nread > 0){
            DEBUG(2, "Live image channel flushed " << nread << " bytes");
        }
    }

    return asynSuccess;
}


asynStatus ADMBAnalyser::asynDataStatsWriteRead(int *receivedStatus, int *receivedIndex, int *receivedActScan)
{
  	DEBUG(3, "ADMBAnalyser::asynDataStatsWriteRead(int*, int*, int*) has been called.");

    asynStatus status = asynSuccess;

  	int eomReason;
  	size_t nread = 0;
  	uint32_t header_bytes = 40; // Number of header bytes per image (2025/02/28, added 4bytes for acquisition status flag)
    int repliedIndex = -999;	// to highlight absence of reading or reading error
    int acq_state = 0;
    int active_scan = 0;

  	// Only proceed if we are connected.
    int connected;
  	getIntegerParam(ADMBAnalyserDataConnected_, &connected);
  	if (connected == 1) {
        DEBUG(5, "AsynDataStatsWriteRead...");
        this->unlock();

        double timeout = 0.1;
        char replyArray[RETURN_BUFFER_DATA] = {0};
        status = pasynOctetSyncIO->read(portDataUser_ ,replyArray, header_bytes, timeout, &nread, &eomReason);

        // Read current data acquisition parameters from header.
        if (nread == header_bytes){
            
            int *iptr = (int *)replyArray;
            int header_marker = ntohl(*iptr);
            DEBUG(4, "Marker : " << header_marker);
            
            iptr++;
            repliedIndex = ntohl(*iptr);
            DEBUG(4, "Index : " << repliedIndex);
            
            iptr++;
            acq_state = ntohl(*iptr);
            DEBUG(4, "State : " << acq_state);  // (0=standby, 1=running, 2=moving)

            iptr++;
            active_scan = ntohl(*iptr);
            DEBUG(4, "ActScans : " << active_scan);
        }
        else if (nread > 0){
            DEBUG(0, "Unable to read full image header ("<< header_bytes << " bytes), only read: " << nread << " bytes");
            int acquiring = getIntegerParam(ADAcquire, &acquiring);
            if (!acquiring){
                DEBUG(0, "Acquisition aborted, no data available.");
            }
            status = asynError;
        }
        else {
            DEBUG(0, "Reading not available: 0 bytes returned.");
            status = asynError;
        }

        this->lock();

    } else {
        DEBUG(0, "Not connected to analyser; no frame currently available.");
        status = asynError;
    }

    *receivedIndex = repliedIndex;
    *receivedStatus = acq_state;
    *receivedActScan = active_scan;

    return status;
}


asynStatus ADMBAnalyser::asynDataWriteRead(int requestedIndex, int *receivedIndex)
{
  	DEBUG(3, "ADMBAnalyser::asynDataWriteRead(int, int*) has been called.");

    asynStatus status = asynSuccess;

  	int eomReason;
  	size_t nread = 0;
  	uint32_t header_bytes = 40; // Number of header bytes per image (2025/02/28, added 4bytes for acquisition status flag)
    int repliedIndex = -999;	// to highlight absence of reading or reading error

  	// Only proceed if we are connected.
    int connected;
  	getIntegerParam(ADMBAnalyserDataConnected_, &connected);
  	if (connected == 1){
		this->unlock();

        double timeout = 0.1;
		char replyArray[RETURN_BUFFER_DATA] = {0};
		status = pasynOctetSyncIO->read(portDataUser_ ,replyArray, header_bytes, timeout, &nread, &eomReason);

		if (nread == header_bytes){
			
			int *iptr = (int *)replyArray;
			int header_marker = ntohl(*iptr);
			
			iptr++;
			repliedIndex = ntohl(*iptr);
            DEBUG(4, "Index : " << repliedIndex);
            // DEBUG(5, "Data image index: " << repliedIndex);
			
			iptr++;
			int acq_state = ntohl(*iptr);
			DEBUG(4, "State : " << acq_state);
			// DEBUG(5, "Data acquisition state (0=standby, 1=running, 2=moving): " << acq_state);

			iptr++;
			int completedScans = ntohl(*iptr);
			DEBUG(4, "ActScans : " << completedScans);
			// DEBUG(5, "Data scan (header bytes [8:11]: " << completedScans);
			
			iptr++;
			int img_width = ntohl(*iptr);
			DEBUG(4, "ImageBuff width: " << img_width);
			
			iptr++;
			int img_height = ntohl(*iptr);
			DEBUG(4, "ImageBuff height: " << img_height);
			
			iptr++;
			int data_msg_length = ntohl(*iptr);
			DEBUG(4, "ImageBuff length: " << ntohl(*iptr));

			iptr++;
			int img_width_2 = ntohl(*iptr);
			DEBUG(4, "Image32Main width: " << img_width_2);
			
			iptr++;
			int img_height_2 = ntohl(*iptr);
			DEBUG(4, "Image32Main height: " << img_height_2);
			
			iptr++;
			int data_msg_length_2 = ntohl(*iptr);
			DEBUG(4, "Image32Main length: " << data_msg_length_2);

			// Now read the rest of the message 
			if (header_marker == 0xF0F0){
				pasynOctetSyncIO->read(portDataUser_ ,replyArray, data_msg_length, WRITEREAD_TIMEOUT, &nread, &eomReason);
				DEBUG(4, "Image32Main bytes read (single scan image): " << nread);
                t_Image = t_ImageMain32;

				// We only need to push the frame if it is valid, we do not want to push
				// swept mode frames that are not part of the acquisition (i.e. idx<0)
                // or fixed mode frames which haven't been updated (i.e. same index as previous) 
                if (repliedIndex >= 0) {
                    this->lock();
                    dataCallback(replyArray, img_width, img_height, 2);
                    this->unlock();
                }

				pasynOctetSyncIO->read(portDataUser_ ,replyArray, data_msg_length_2, WRITEREAD_TIMEOUT, &nread, &eomReason);
                DEBUG(4, "ImageBuff/Image32 bytes read (accumulated scans image): " << nread);
                t_Image = t_ImageBuff;
				// We only need to push the frame if it is valid, we do not want to push
				// swept mode frames that are not part of the acquisition (i.e. idx<0)
                // or fixed mode frames which haven't been updated (i.e. same index as previous) 
                if (repliedIndex >= 0) {
        	        this->lock();
                    dataCallback(replyArray, img_width_2, img_height_2, 0);
                    // Record here that we have pushed out a frame
                    int arrayCounter;
                    getIntegerParam(NDArrayCounter, &arrayCounter);
                    arrayCounter++;
                    setIntegerParam(NDArrayCounter, arrayCounter);
                    // Also record the current completed scans value
                    setIntegerParam(ADMBAnalyserCompletedScans_, completedScans);
                    callParamCallbacks();
					this->unlock();
				}

			} else {
				DEBUG(0, "Corruption in data messages, incorrect header marker " << header_marker << " (expected 0xF0F0).");
				this->flushData();
				status = asynError;
			}
		}
		else if (nread > 0){
			DEBUG(0, "Unable to read full image header ("<< header_bytes << " bytes), only read: " << nread << " bytes");
			int acquiring = getIntegerParam(ADAcquire, &acquiring);
			if (!acquiring){
				DEBUG(0, "Acquisition aborted, no data available.");
			}
			status = asynError;
		}
		else {
			DEBUG(0, "Reading not available: 0 bytes returned.");
            status = asynError;
		}

		this->lock();

	} else {
		DEBUG(0, "Not connected to analyser; no frame currently available.");
		status = asynError;
	}

	*receivedIndex = repliedIndex;

	return status;
}


asynStatus ADMBAnalyser::asynLiveDataRead()
{
    DEBUG(3, "ADMBAnalyser::asynLiveDataRead() has been called.");

    asynStatus status = asynSuccess;

    int eomReason;
    size_t nread = 0;
    unsigned int header_bytes = 20;
    char replyArray[RETURN_BUFFER_DATA] = {0};

    epicsTimeStamp ts;
    epicsTimeGetCurrent(&ts);
    double init_ts = (ts.secPastEpoch + ts.nsec / 1e9);
    double delta_ts;

    int repliedIndex = 0;
    int data_msg_length = 0;
    int header_marker = 0;
    int img_width = 0;
    int img_height = 0;

    // Get the connected status
    this->lock();
    int connected;
    getIntegerParam(ADMBAnalyserLiveDataConnected_, &connected);
    this->unlock();

    // Only proceed if we are connected.
    if (connected == 1){

        // Read the first 20 bytes of the message
        epicsMutexMustLock(liveMutex_);
        pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray, header_bytes, WRITEREAD_TIMEOUT, &nread, &eomReason);
        epicsMutexUnlock(liveMutex_);

        delta_ts = (ts.secPastEpoch + ts.nsec / 1e9) - init_ts;
        DEBUG(4, "Live Data message header read completed after " << delta_ts * 1000.0 << " ms");

        if (nread == header_bytes){

            int *iptr = (int *)replyArray;
            header_marker = ntohl(*iptr);
            DEBUG(4, "First 4 bytes : " << header_marker);

            iptr++;
            repliedIndex = ntohl(*iptr);
            DEBUG(4, "Index : " << repliedIndex);

            iptr++;
            img_width = ntohl(*iptr);
            DEBUG(4, "Image width : " << img_width);

            iptr++;
            img_height = ntohl(*iptr);
            DEBUG(4, "Image height : " << img_height);

            iptr++;
            data_msg_length = ntohl(*iptr);
            DEBUG(4, "Length : " << ntohl(*iptr));

            // Now read the rest of the message.
            if (header_marker == 0xF0F0){
                epicsMutexMustLock(liveMutex_);
                pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray, data_msg_length, 5.0*WRITEREAD_TIMEOUT, &nread, &eomReason);
                epicsMutexUnlock(liveMutex_);
            
                epicsTimeGetCurrent(&ts);
                delta_ts = (ts.secPastEpoch + ts.nsec / 1e9) - init_ts;
                DEBUG(4, "Live Data message read completed after " << delta_ts << " seconds");
                DEBUG(4, "Live Data message read " << nread << " bytes");

                liveDataCallback(replyArray, img_width, img_height);
            } else {
                DEBUG(0, "Corruption in live data messages, incorrect header marker " << header_marker << "(expected 0xF0F0).");
                this->lock();
                getIntegerParam(ADMBAnalyserLiveDataConnected_, &connected);
                this->unlock();
                if (connected) {
                    DEBUG(4, "Flushing live image.");
                    this->flushLiveData();
                }
                status = asynError;
            }
        } else {
            DEBUG(0, "Unable to read full image header ("<< header_bytes << " bytes), only read: " << nread << " bytes");
            status = asynError;
        }
    } else {
        DEBUG(0, "Not connected to analyser; no frame currently available.");
        status = asynError;
    }

    return status;
}


asynStatus ADMBAnalyser::getAll()
{
    DEBUG(5, "ADMBAnalyser::getAll() has been called.");

    asynStatus status = asynSuccess;
    std::vector<std::string> allStr;
    allStr.push_back("*");
    std::string jsonOut(jg->get(allStr));
    char cmd[EA_MAX_STRING];
    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);
    // jg->printJson();
    
    return status;
}


asynStatus ADMBAnalyser::updateParameters()
{
    DEBUG(5, "ADMBAnalyser::updateParameters() has been called.");

    asynStatus status = asynSuccess;
    bool updateImageSize = false;
    DEBUG(2, "Updating " << jg->returnVariables.size() << " parameter map variables with their latest values");

    for (std::vector<EAVariable*>::iterator varIt=jg->returnVariables.begin(); varIt<jg->returnVariables.end(); varIt++) {  
        EAVariable *newParam = *varIt;
        int varIndex = getParamIndex(newParam->name);

        if (varIndex != -1) {
            paramMap.at(varIndex) = newParam;
            switch(newParam->getType()) {
                case EAVariable::EATypeDouble :
                    setDoubleParam(varIndex, newParam->getDoubleValue());
                    DEBUG(4, "Double Parameter '" << newParam->name << "' has been updated to value " << newParam->getDoubleValue())
                    break;
                case EAVariable::EATypeInteger :
                    setIntegerParam(varIndex, newParam->getIntValue());
                    DEBUG(4, "Int Parameter '" << newParam->name << "' has been updated to value " << newParam->getIntValue())
                    if (newParam->name == "frames") {
                        double exp_time = ((double)newParam->getIntValue())/1000.0;
                        setDoubleParam(ADAcquireTime, exp_time);
                        callParamCallbacks();
                    } else if (newParam->name == "softBinX" ) {
                        setIntegerParam(ADBinX, newParam->getIntValue());
                        updateImageSize = true;
                    }
                    else if (newParam->name == "softBinY") {
                        setIntegerParam(ADBinY, newParam->getIntValue());
                        updateImageSize = true;
                    }
                    else if ((newParam->name == "startX") || (newParam->name == "startY") 
                            || (newParam->name == "endX") || (newParam->name == "endY")) {
                        updateImageSize = true;
                    }
                    break;
                case EAVariable::EATypeString :
                    setStringParam(varIndex, newParam->getStringValue());
                    DEBUG(4, "String Parameter '" << newParam->name << "' has been updated to value " << newParam->getStringValue())
                    break;
                case EAVariable::EATypeEnum :      
                    setIntegerParam(varIndex, newParam->getIntValue());
                    DEBUG(4, "Enum Parameter '" << newParam->name << "' has been updated to value " << newParam->getIntValue())
                    break;
                default:
                    DEBUG(0, "WARNING: param type not recognised (" << newParam->name << ")");
            }
        }
        else {
            DEBUG(0, "WARNING: param "<<newParam->name<<" not found, cannot import");
        }
    }

    if (updateImageSize) { getImageSize(); }
    callParamCallbacks();

    return status;
}


int ADMBAnalyser::getParamIndex(std::string paramName)
{
    DEBUG(5, "ADMBAnalyser::getParamIndex(std::string) has been called.");

    DEBUG(4, "Getting index associated with parameter '" << paramName << "'");
    std::map<int, EAVariable*>::iterator it = paramMap.begin();
    while (it != paramMap.end()){
        if(it->second->name == paramName) {
            return it->first;
        }
        it++;
    }
    DEBUG(0, "ERROR: Param '"<<paramName<<"' not found");
    return -1;
}


void ADMBAnalyser::createEAParams()
{
    DEBUG(5, "ADMBAnalyser::createEAParams() has been called.");

    DEBUG(0, "Creating MBS EA parameters...");

    std::vector<std::string> vec_AcqMode;
    EAVariable *v_AcqMode = new EAEnum("acqMode", 0, vec_AcqMode);
    createEAParam(AcqMode, *v_AcqMode);
    EAVariable *v_CenterKE = new EADouble("centreKe", 0.0,  -10000.0, 10000.0);
    createEAParam(CentreKE, *v_CenterKE);
    EAVariable *v_DithSteps = new EAInt("dithSteps", 1);
    createEAParam(DithSteps, *v_DithSteps);
    std::vector<std::string> vec_Fitting;
    vec_Fitting.push_back("NONE");
    vec_Fitting.push_back("GAUSSIAN");
    vec_Fitting.push_back("FERMI");
    EAVariable *v_Fitting = new EAEnum("fitting", 0, vec_Fitting);
    createEAParam(Fitting, *v_Fitting);
    EAVariable *v_Frames = new EAInt("frames", 0, 0, 120);
    createEAParam(Frames, *v_Frames);
    EAVariable *v_NoSteps = new EAInt("numSteps", 0, 0, 500);
    createEAParam(NumSteps, *v_NoSteps);
    std::vector<std::string> vec_LensMode;
    EAVariable *v_LensMode = new EAEnum("lensMode", 0, vec_LensMode);
    createEAParam(LensMode, *v_LensMode);
    EAVariable *v_NameString = new EAString("nameString", "");
    createEAParam(NameString, *v_NameString);
    std::vector<std::string> vec_PassEnergy;
    EAVariable *v_PassEnergy = new EAEnum("passEnergy", 0, vec_PassEnergy);
    createEAParam(PassEnergy, *v_PassEnergy);
    std::vector<std::string> vec_Presentation;
    vec_Presentation.push_back("EDC");
    vec_Presentation.push_back("IMAGE");
    vec_Presentation.push_back("Y Distribution");
    EAVariable *v_Presentation = new EAEnum("presentation", 0, vec_Presentation);
    createEAParam(Presentation, *v_Presentation);
    EAVariable *v_RegName = new EAString("regName", "");
    createEAParam(RegName, *v_RegName);
    EAVariable *v_RegNum = new EAInt("regNum", 0, 0, 10000);
    createEAParam(RegNum, *v_RegNum);
    EAVariable *v_RelativePath = new EAString("relativePath", "");
    createEAParam(RelativePath, *v_RelativePath);
    EAVariable *v_StepSize = new EADouble("stepSize", 0.0,  0.0, 10000.0);
    createEAParam(StepSize, *v_StepSize);    

    EAVariable *v_ActScans = new EAInt("actScans", 0, 0, 10000);
    createEAParam(ActScans, *v_ActScans);
    EAVariable *v_AddFms = new EAInt("addFms", 0, 0, 10000);
    createEAParam(AddFms, *v_AddFms);
    EAVariable *v_DateNum = new EAInt("dateNumber", 0, 0, 1);
    createEAParam(DateNumber, *v_DateNum);
    EAVariable *v_Dbl10 = new EADouble("dbl10", 0.0, 0.0, 10000.0);
    createEAParam(Dbl10, *v_Dbl10);
    EAVariable *v_Comment1 = new EAString("comment1", "<Comment1>");
    createEAParam(Comment1, *v_Comment1);
    EAVariable *v_DeflX = new EADouble("deflX", 0.0, 0.0, 10000.0);
    createEAParam(DeflX, *v_DeflX);
    EAVariable *v_DeflY = new EADouble("deflY", 0.0, 0.0, 10000.0);
    createEAParam(DeflY, *v_DeflY);
    EAVariable *v_EndKE = new EADouble("endKe", 2.0, -10000.0, 10000.0);
    createEAParam(EndKE, *v_EndKE);
    EAVariable *v_FirstEnergy = new EADouble("firstEnergy", 0.0, 0.0, 10000.0);
    createEAParam(FirstEnergy, *v_FirstEnergy);
    EAVariable *v_GeneratedName = new EAString("generatedName", "<GeneratedName>");
    createEAParam(GeneratedName, *v_GeneratedName);
    EAVariable *v_LocDet = new EAInt("locDet", 0, 0, 1);
    createEAParam(LocDet, *v_LocDet);
    EAVariable *v_NumScans = new EAInt("numScans", 0, 0, 10000);
    createEAParam(NumScans, *v_NumScans);
    EAVariable *v_Spin = new EAInt("spin", 0, 0, 1);
    createEAParam(Spin, *v_Spin);
    EAVariable *v_SpinOffset = new EADouble("spinOffs", 0.0, 0.0, 10000.0);
    createEAParam(SpinOffs, *v_SpinOffset);
    EAVariable *v_StartKE = new EADouble("startKe", 0.0, -10000.0, 10000.0);
    createEAParam(StartKE, *v_StartKE);
    EAVariable *v_StartTime = new EAString("startTime", "<StartTime>");
    createEAParam(StartTime, *v_StartTime);
    EAVariable *v_TotSteps = new EAInt("totSteps", 0, 0, 100000);
    createEAParam(TotSteps, *v_TotSteps);
    EAVariable *v_Width = new EADouble("width", 0.0, 0.0, 10000.0);
    createEAParam(Width, *v_Width);

    EAVariable *v_StartX = new EAInt("startX", 0, 0, 5000);
    createEAParam(StartX, *v_StartX);
    EAVariable *v_EndX = new EAInt("endX", 512, 0, 5000);
    createEAParam(EndX, *v_EndX);
    EAVariable *v_StartY = new EAInt("startY", 0, 0, 5000);
    createEAParam(StartY, *v_StartY);
    EAVariable *v_EndY = new EAInt("endY", 512, 0, 5000);
    createEAParam(EndY, *v_EndY);
    EAVariable *v_NumSlices = new EAInt("numSlice", 0, 0, 1000);
    createEAParam(NumSlice, *v_NumSlices);
    EAVariable *v_Discr = new EAInt("discr", 0, 0, 1000);
    createEAParam(Discr, *v_Discr);
    EAVariable *v_AdcMask = new EAInt("adcMask", 0, 0, 1000);
    createEAParam(AdcMask, *v_AdcMask);
    EAVariable *v_AdcOffset = new EAInt("adcOffset", 0, 0, 1000);
    createEAParam(AdcOffset, *v_AdcOffset);
    EAVariable *v_PCntType = new EAInt("pCntType", 0, 0, 1000);
    createEAParam(PCntType, *v_PCntType);
    EAVariable *v_PcMask = new EAInt("pcMask", 0, 0, 1000);
    createEAParam(PcMask, *v_PcMask);
    EAVariable *v_SoftBinX = new EAInt("softBinX", 0, 0, 1000);
    createEAParam(SoftBinX, *v_SoftBinX);
    EAVariable *v_SoftBinY = new EAInt("softBinY", 0, 0, 1000);
    createEAParam(SoftBinY, *v_SoftBinY);

    EAVariable *v_EscaleMult = new EADouble("EScaleMult", 0.0, -10000.0, 10000.0);
    createEAParam(EscaleMult, *v_EscaleMult);
    EAVariable *v_EscaleMax = new EADouble("EScaleMax", 0.0, -10000.0, 10000.0);
    createEAParam(EscaleMax, *v_EscaleMax);
    EAVariable *v_EscaleMin = new EADouble("EScaleMin", 0.0, -10000.0, 10000.0);
    createEAParam(EscaleMin, *v_EscaleMin);
    EAVariable *v_YScaleMult = new EADouble("YScaleMult", 0.0, -10000.0, 10000.0);
    createEAParam(YScaleMult, *v_YScaleMult);
    EAVariable *v_YScaleMax = new EADouble("YScaleMax", 0.0, -10000.0, 10000.0);
    createEAParam(YScaleMax, *v_YScaleMax);
    EAVariable *v_YScaleMin = new EADouble("YScaleMin", 0.0, -10000.0, 10000.0);
    createEAParam(YScaleMin, *v_YScaleMin);
    EAVariable *v_YScaleName = new EAString("YScaleName", "");
    createEAParam(YScaleName, *v_YScaleName);
    EAVariable *v_XScaleMult = new EADouble("XScaleMult", 0.0, -10000.0, 10000.0);
    createEAParam(XScaleMult, *v_XScaleMult);
    EAVariable *v_XScaleMax = new EADouble("XScaleMax", 0.0, -10000.0, 10000.0);
    createEAParam(XScaleMax, *v_XScaleMax);
    EAVariable *v_XScaleMin = new EADouble("XScaleMin", 0.0, -10000.0, 10000.0);
    createEAParam(XScaleMin, *v_XScaleMin);
    EAVariable *v_XScaleName = new EAString("XScaleName", "");
    createEAParam(XScaleName, *v_XScaleName);

    EAVariable *v_OverRange = new EAInt("OverRange", 0, 0, 1);
    createEAParam(OverRange, *v_OverRange);
    EAVariable *v_OverRArr = new EAString("OverRArr", "");
    createEAParam(OverRArr, *v_OverRArr);
    EAVariable *v_PsuMode = new EAString("PsuMode", "");
    createEAParam(PsuMode, *v_PsuMode);

    EAVariable *v_Xtab = new EAInt("xtab", 0, 0, 1);
    createEAParam(Xtab, *v_Xtab);

    EAVariable *v_Progress = new EAInt("Progress", 0, 0, 100);
    createEAParam(Progress, *v_Progress);
}


void ADMBAnalyser::createEAParam(int &index, EAVariable &v)
{
    DEBUG(5, "ADMBAnalyser::createEAParam(int, EAVariable) has been called.");

    DEBUG(1, "Create EAParam: " << v.name << ", EAValuetype=" << v.getType());
    std::string name = v.name;
    std::transform(name.begin(), name.end(),name.begin(), ::toupper);
    switch(v.getType()) {
        case EAVariable::EATypeDouble :
            createParam(name.c_str(), asynParamFloat64, &index);
            break;
        case EAVariable::EATypeInteger :
            createParam(name.c_str(), asynParamInt32, &index);
            break;
        case EAVariable::EATypeString :
            createParam(name.c_str(), asynParamOctet, &index);
            break;
        case EAVariable::EATypeEnum :
            createParam(name.c_str(), asynParamInt32, &index);
            break;
        default:
            DEBUG(0, "ERROR: param type not recognised.");
    }
    paramMap.insert( std::make_pair<int, EAVariable*> (index, &v));
    callParamCallbacks();
}


EAVariable* ADMBAnalyser::getEAParam(std::string name) {
    return paramMap[getParamIndex(name)];
}


EAVariable* ADMBAnalyser::getEAParam(int index) {
    return paramMap[index];
}


template <class T1>
int ADMBAnalyser::setEAParam(int index, T1 v)
{
    int rv = 1;
    
    std::map<int,EAVariable*>::iterator it = paramMap.find(index);
    if(it != paramMap.end()) {
        std::string name = (*paramMap[index]).name;
        DEBUG(1, "Setting EA Param, name = " << name << ", index = "<< index <<", value = "<< v);
        rv = paramMap[index]->setValue(v);
    }
    else { DEBUG(1, "Param, index " << index << " not in parameter map."); }
    return rv;
}


template <class T1>
int ADMBAnalyser::setEAParam(std::string index, T1 v)
{
    int rv = 0;
    int idx = getParamIndex(index);
    std::map<int,EAVariable*>::iterator it = paramMap.find(idx);
    if( (it != paramMap.end()) && (idx != -1) ) {
        std::string name = (*paramMap[idx]).name;
        DEBUG(1, "Setting EAParam " << index << ", name = " << name << ", index = "<< idx <<", value = "<< v);
        rv = paramMap[idx]->setValue(v);
    }
    else { DEBUG(1, "Param '" << index << "' not in parameter map."); }
    return rv;
}


asynStatus ADMBAnalyser::writeInt32(asynUser *pasynUser, epicsInt32 value)
{
    DEBUG(5, "ADMBAnalyser::writeInt32(asynUser, epicsInt32) has been called.");

    int varIndex = pasynUser->reason;

    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Int32 parameter named: " << reasonName);

    asynStatus status = asynSuccess;
    int oldValue;
    char cmd[EA_MAX_STRING];
    int adstatus;
    int isAquiring;
    int connected;
    std::string mode;

    if (!ADMBAnalyserParamsInstantiated_) {
        if (varIndex == ADMBAnalyserConnect_) {
            DEBUG(0, "Attempting a reconnection...");
            status = makeConnection();
            return status;
        } else {
            return asynSuccess;
        }
    }
    getIntegerParam(ADAcquire, &isAquiring);

    if ((isAquiring) && (varIndex != ADAcquire) && (varIndex != ADReadStatus) && (varIndex != ADMBAnalyserAbortAfterScan_)) {
        setStringParam(ADStatusMessage, "ERROR: Parameters are read-only during acquisition");
        return asynError;
    }

    // Perform checks on the mode to see if the parameter is allowed to be changed
    mode = getEAParam("acqMode")->getStringValue();
    if (mode == "Fixed"){
        if (varIndex == NumSteps){
            setStringParam(ADStatusMessage, "ERROR: Cannot set NumSteps in fixed mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
        else if (varIndex == DithSteps){
            setStringParam(ADStatusMessage, "ERROR: Cannot set dither steps in fixed mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }
    if (mode == "Dither"){
        if (varIndex == NumSteps){
            setStringParam(ADStatusMessage, "ERROR: Cannot set NumSteps in dither mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }
    if (mode == "Swept"){
        if (varIndex == DithSteps){
            setStringParam(ADStatusMessage, "ERROR: Cannot set dither steps in swept mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }

    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (!connected){
        if (varIndex != ADMBAnalyserConnect_){
            setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        } else {
            DEBUG(0, "ADMBAnalyserConnect: " << value);
        }
    }

    // Keep a record of the current parameter value in case write command fails.
    getIntegerParam(ADStatus, &adstatus);
    getIntegerParam(varIndex, &oldValue);

    bool mappedToAlternateVariable = false;
    int alternateVariableID;
    int alternateVariableValue;

    if (varIndex == NumSteps){
        // This variable results in changes to start and end KE
        // which does not seem very intuitive, so record the values
        // of start and end and reapply them after setting this
        double start_ke = 0.0;
        double step_size = 0.0;
        getDoubleParam(StartKE, &start_ke);
        getDoubleParam(StepSize, &step_size);

        // We need to set the end KE to result in the correct
        // number of steps
        double end_ke = start_ke + (step_size * (double)value);

        std::vector<EAVariable*> v;
        setEAParam(EndKE, end_ke);
        v.clear();
        v.push_back(getEAParam(EndKE));
        std::string jsonOut3(jg->put(v));

        sprintf(cmd, jsonOut3.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

    } else if (varIndex == AcqMode){
        std::vector<EAVariable*> v;

        setEAParam(varIndex, value);
        v.push_back(getEAParam(varIndex));
        std::string jsonOut2(jg->put(v));
        sprintf(cmd, jsonOut2.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

        if (mode != "Swept" && getEAParam("acqMode")->getStringValue() == "Swept"){
            epicsThreadSleep(0.1);

            DEBUG(0, "Mode has been changed to swept mode, setting step size to 0.01");
            // In swept mode set the default step size to 0.01
            setEAParam(StepSize, 0.01);
            v.clear();
            v.push_back(getEAParam(StepSize));
            std::string jsonOut(jg->put(v));
            sprintf(cmd, jsonOut.c_str() );
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }

    } else if (!setEAParam(varIndex, value)) {
        setIntegerParam(varIndex, value);
        if (ADMBAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));

            sprintf(cmd, jsonOut.c_str() );
            status = asynWriteRead(cmd, EA_MAX_STRING);

            if (!status){
                DEBUG(1, "Updating status due to integer type parameter change");
                status = readStatus();
            }
        }
        if (status) {
            setEAParam(varIndex, oldValue);
            setIntegerParam(varIndex, oldValue);
        }
    }
    else if (varIndex == ADReadStatus) {
        DEBUG(4, "Querying ADReadStatus...");
        status = readStatus();
    }
    else if (varIndex == ADMBAnalyserPauseAcq_) {
        setIntegerParam(varIndex, value);
    }
    else if (varIndex == ADMBAnalyserAbortAfterScan_) {
        setIntegerParam(varIndex, value);
    }
    else if (varIndex == ADMBAnalyserConnect_) {
        DEBUG(0, "Attempting a reconnection to the LabVIEW application...");
        status = makeConnection();
    }
    else if (varIndex == ADMBAnalyserDetectorOff_) {
        status = detectorOff();
    }
    else if (varIndex == ADAcquire) {
        if (value && (adstatus == ADStatusIdle || adstatus == ADStatusError || adstatus == ADStatusAborted)){
            DEBUG(0, "Start acquisition has been initiated");

            // Check for mode = Auto and only then turn on the detector automatically
            int detOffOverride = 0;
            getIntegerParam(ADMBAnalyserDetOffOverride_, &detOffOverride);

            if (detOffOverride == 0){
                // First send out an energy parameter that will reapply the voltages
                mode = getEAParam("acqMode")->getStringValue();
                if (mode == "Fixed" || mode == "Dither"){
                    double centre_ke = 0.0;
                    getDoubleParam(CentreKE, &centre_ke);
                    double delta = centre_ke * 0.0001;
                    setEAParam(CentreKE, centre_ke+delta);
                    std::vector<EAVariable*> v;
                    v.push_back(getEAParam(CentreKE));
                    std::string jsonOut(jg->put(v));
                    sprintf(cmd, jsonOut.c_str() );
                    DEBUG(0, "Sending CentreKE + delta prior to starting to re-apply voltages: " << cmd);
                    status = asynWriteRead(cmd, EA_MAX_STRING);

                    v.clear();
                    setEAParam(CentreKE, centre_ke);
                    v.push_back(getEAParam(CentreKE));
                    std::string jsonOut2(jg->put(v));
                    sprintf(cmd, jsonOut2.c_str() );
                    DEBUG(0, "Sending CentreKE prior to starting to re-apply voltages: " << cmd);
                    status = asynWriteRead(cmd, EA_MAX_STRING);
                }
                if (mode == "Swept"){
                    double start_ke = 0.0;
                    getDoubleParam(StartKE, &start_ke);
                    double delta = start_ke * 0.0001;
                    setEAParam(StartKE, start_ke+delta);
                    std::vector<EAVariable*> v;
                    v.push_back(getEAParam(StartKE));
                    std::string jsonOut(jg->put(v));
                    sprintf(cmd, jsonOut.c_str() );
                    DEBUG(0, "Sending StartKE + delta prior to starting to re-apply voltages: " << cmd);
                    status = asynWriteRead(cmd, EA_MAX_STRING);

                    v.clear();
                    setEAParam(StartKE, start_ke);
                    v.push_back(getEAParam(StartKE));
                    std::string jsonOut2(jg->put(v));
                    sprintf(cmd, jsonOut2.c_str() );
                    DEBUG(0, "Sending StartKE prior to starting to re-apply voltages: " << cmd);
                    status = asynWriteRead(cmd, EA_MAX_STRING);
                }
            }

            // Now send an event to wake up the electronAnalyser task.
            DEBUG(0, "Energy set, signalling acquisition loop");
            epicsEventSignal(this->startEventId_);

        }
    

        if (!value && (adstatus != ADStatusIdle)){
            epicsEventTryWait(stopEventId_);
            DEBUG(0, "Abort has been initiated");
            // Send an immediate detector off
            DEBUG(0, "Aborting - detectorOff called");
            status = detectorOff();
            // Reset the paused state
            setIntegerParam(ADMBAnalyserPauseAcq_, 0);
            // This is an abort so turn on the automatic safety
            DEBUG(0, "Aborting - turn on override and set acquire off");
            setIntegerParam(ADMBAnalyserDetOffOverride_, 0);
            setIntegerParam(ADAcquire, 0);
            setIntegerParam(ADStatus, ADStatusAborted);
            callParamCallbacks();
            // We need to wait here to ensure any acquisition loop has been aborted
            // and the stop has been sent to the LabVIEW application.  This abort
            // can take some time so pause for that duration before returning from
            // this method and calling back into the EPICS records.
            this->unlock();
            epicsEventWaitWithTimeout(stopEventId_, 5);
            this->lock();
            DEBUG(0, "Abort has completed");
        }

    }
    else if (varIndex == ADBinX) {
        mappedToAlternateVariable = true;
        alternateVariableID = getParamIndex("softBinX");
        alternateVariableValue = value;
    }
    else if (varIndex == ADBinY) {
        mappedToAlternateVariable = true;
        alternateVariableID = getParamIndex("softBinY");
        alternateVariableValue = value;
    }
    else if (varIndex == ADMinX) {
        int size = 0;
        getIntegerParam(ADSizeX, &size);

        alternateVariableID = getParamIndex("startX");
        alternateVariableValue = value;
        setIntegerParam(varIndex, value);
        setIntegerParam(alternateVariableID, alternateVariableValue);
        setEAParam(alternateVariableID, alternateVariableValue);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(alternateVariableID));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

        alternateVariableID = getParamIndex("endX");
        alternateVariableValue = getEAParam("startX")->getIntValue() + size - 1;
        setIntegerParam(alternateVariableID, alternateVariableValue);
        setEAParam(alternateVariableID, alternateVariableValue);
        std::vector<EAVariable*> ve;
        ve.push_back(getEAParam(alternateVariableID));
        std::string jsonOut2(jg->put(ve));
        sprintf(cmd, jsonOut2.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);
    }
    else if (varIndex == ADMinY) {
        mappedToAlternateVariable = true;
        alternateVariableID = getParamIndex("startY");
        alternateVariableValue = value;
    }
    else if (varIndex == ADSizeX) {
        mappedToAlternateVariable = true;
        alternateVariableID = getParamIndex("endX");
        alternateVariableValue = getEAParam("startX")->getIntValue() + value - 1;
    }
    else if (varIndex == ADSizeY) {
        mappedToAlternateVariable = true;
        alternateVariableID = getParamIndex("endY");
        alternateVariableValue = getEAParam("startY")->getIntValue() + value - 1;
    }
    else if (varIndex == ADMBAnalyserDetOffOverride_) {
        setIntegerParam(varIndex, value);
        if (value == 1){
            // First send out an energy parameter that will reapply the voltages
            mode = getEAParam("acqMode")->getStringValue();
            if (mode == "Fixed" || mode == "Dither"){
                double centre_ke = 0.0;
                getDoubleParam(CentreKE, &centre_ke);
                double delta = centre_ke * 0.0001;
                setEAParam(CentreKE, centre_ke+delta);
                std::vector<EAVariable*> v;
                v.push_back(getEAParam(CentreKE));
                std::string jsonOut(jg->put(v));
                sprintf(cmd, jsonOut.c_str() );
                DEBUG(0, "Sending CentreKE + delta as mode set to override: " << cmd);
                status = asynWriteRead(cmd, EA_MAX_STRING);

                v.clear();
                setEAParam(CentreKE, centre_ke);
                v.push_back(getEAParam(CentreKE));
                std::string jsonOut2(jg->put(v));
                sprintf(cmd, jsonOut2.c_str() );
                DEBUG(0, "Sending CentreKE prior as mode set to override: " << cmd);
                status = asynWriteRead(cmd, EA_MAX_STRING);
            }
            if (mode == "Swept"){
                double start_ke = 0.0;
                getDoubleParam(StartKE, &start_ke);
                double delta = start_ke * 0.0001;
                setEAParam(StartKE, start_ke+delta);
                std::vector<EAVariable*> v;
                v.push_back(getEAParam(StartKE));
                std::string jsonOut(jg->put(v));
                sprintf(cmd, jsonOut.c_str() );
                DEBUG(0, "Sending StartKE + delta as mode set to override: " << cmd);
                status = asynWriteRead(cmd, EA_MAX_STRING);

                v.clear();
                setEAParam(StartKE, start_ke);
                v.push_back(getEAParam(StartKE));
                std::string jsonOut2(jg->put(v));
                sprintf(cmd, jsonOut2.c_str() );
                DEBUG(0, "Sending StartKE prior as mode set to override: " << cmd);
                status = asynWriteRead(cmd, EA_MAX_STRING);
            }
        }
    }
    if (mappedToAlternateVariable) {
        setIntegerParam(varIndex, value);
        setIntegerParam(alternateVariableID, alternateVariableValue);
        setEAParam(alternateVariableID, alternateVariableValue);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(alternateVariableID));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

        if (status) {
            setEAParam(alternateVariableID, oldValue);
            setIntegerParam(alternateVariableID, oldValue);
            setIntegerParam(varIndex, oldValue);
        }
    }
    else {
        if (varIndex < FIRST_SIM_DETECTOR_PARAM) {
            DEBUG(4, "Writing ADDriver Int32 variable.")
            status = ADDriver::writeInt32(pasynUser, value);
        }
    }

    if ((varIndex != ADAcquire) && (varIndex != ADReadStatus) && (varIndex != ADMBAnalyserDetectorOff_)) {
        detectorAutoOff();
    }

    callParamCallbacks();
    DEBUG(3, "WriteInt32 completed for parameter " << reasonName);

    return status;
}


asynStatus ADMBAnalyser::writeFloat64(asynUser *pasynUser, epicsFloat64 value)
{
    DEBUG(5, "ADMBAnalyser::writeFloat64(asynUser, epicsFloat64) has been called.");

    if (!ADMBAnalyserParamsInstantiated_) {return asynSuccess;}

    int varIndex = pasynUser->reason;

    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Float64 parameter named: " << reasonName);

    asynStatus status = asynSuccess;
    double oldValue;
    char cmd[EA_MAX_STRING];
    std::string mode;

    setStringParam(ADStatusMessage, "");
    setIntegerParam(ADStatus, ADStatusIdle);
    getDoubleParam(varIndex, &oldValue);

    DEBUG(1, "writeFloat64 called for parameter: " << varIndex << " value: " << value);
    // Perform checks on the mode to see if the parameter is allowed to be changed
    mode = getEAParam("acqMode")->getStringValue();
    if (mode == "Fixed"){
        if (varIndex == StepSize){
            setStringParam(ADStatusMessage, "ERROR: Cannot set step size in fixed mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
        else if (varIndex == StartKE){
            setStringParam(ADStatusMessage, "ERROR: Cannot set start KE in fixed mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
        else if (varIndex == EndKE){
            setStringParam(ADStatusMessage, "ERROR: Cannot set end KE in fixed mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }
    if (mode == "Dither"){
        if (varIndex == StepSize){
            setStringParam(ADStatusMessage, "ERROR: Cannot set step size in dither mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
        else if (varIndex == StartKE){
            setStringParam(ADStatusMessage, "ERROR: Cannot set start KE in dither mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
        else if (varIndex == EndKE){
            setStringParam(ADStatusMessage, "ERROR: Cannot set end KE in dither mode");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }
    //  if (mode == "Swept"){
    //    if (varIndex == CentreKE){
    //      setStringParam(ADStatusMessage, "ERROR: Cannot set centre KE in swept mode");
    //      setIntegerParam(ADStatus, ADStatusError);
    //      return asynError;
    //    }
    //  }

    if (varIndex == ADAcquireTime){
        // Calculate ms exposure time in milliseconds.
        int msexp = (int)(value * 1000.0);
        setEAParam("frames", msexp);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam("frames"));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);     
    }

    if (varIndex == CentreKE && mode == "Swept"){
        // This variable results in changes to start and end KE
        // which does not seem very intuitive, so record the values
        // of start and end and reapply them instead of sending CentreKE
        double start_ke = 0.0;
        double end_ke = 0.0;
        double centre_ke = 0.0;
        getDoubleParam(StartKE, &start_ke);
        getDoubleParam(EndKE, &end_ke);
        getDoubleParam(CentreKE, &centre_ke);

        DEBUG(0, "Setting CentreKE to: "<<value);
        DEBUG(0, "StartKE: "<<start_ke);
        DEBUG(0, "EndKE: "<<end_ke);
        DEBUG(0, "Original CentreKE: "<<centre_ke);

        // Calculate the delta
        double delta = value - centre_ke;
        DEBUG(0, "Calculated delta: "<<delta);
        // Now apply the delta to start and end
        start_ke += delta;
        end_ke += delta;
        DEBUG(0, "New StartKE: "<<start_ke);
        DEBUG(0, "New EndKE: "<<end_ke);

        std::vector<EAVariable*> v;

        setEAParam(StartKE, start_ke);
        v.clear();
        v.push_back(getEAParam(StartKE));
        std::string jsonOut2(jg->put(v));

        sprintf(cmd, jsonOut2.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);
        epicsThreadSleep(0.1);

        setEAParam(EndKE, end_ke);
        v.clear();
        v.push_back(getEAParam(EndKE));
        std::string jsonOut3(jg->put(v));

        sprintf(cmd, jsonOut3.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

        status = readStatus();

    } else if (varIndex == StartKE){
        double start_ke = value;
        double end_ke = 0.0;
        double step_size = 1.0;
        getDoubleParam(EndKE, &end_ke);
        getDoubleParam(StepSize, &step_size);
        double no_of_steps = (end_ke - start_ke) / step_size;

        if (no_of_steps > MAX_NO_OF_STEPS){
            step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;

            // First adjust the number of steps
            this->setMBSValue(StepSize, step_size);
            epicsThreadSleep(0.1);

            // Next re-apply the end KE
            this->setMBSValue(EndKE, end_ke);
            epicsThreadSleep(0.1);
        }
        // Finally set the start KE
        status = this->setMBSValue(StartKE, start_ke);

    } else if (varIndex == EndKE){
        double start_ke = 0.0;
        double end_ke = value;
        double step_size = 1.0;
        getDoubleParam(StartKE, &start_ke);
        getDoubleParam(StepSize, &step_size);
        double no_of_steps = (end_ke - start_ke) / step_size;
        if (no_of_steps > MAX_NO_OF_STEPS){
            step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;

            // First adjust the number of steps
            this->setMBSValue(StepSize, step_size);
            epicsThreadSleep(0.1);

            // Next re-apply the start KE
            this->setMBSValue(StartKE, start_ke);
            epicsThreadSleep(0.1);
        }
        // Finally set the start KE
        status = this->setMBSValue(EndKE, end_ke);

    } else if (varIndex == StepSize){
        // This variable results in changes to start and end KE
        // which does not seem very intuitive, so record the values
        // of start and end and reapply them after setting this
        double start_ke = 0.0;
        double end_ke = 0.0;
        getDoubleParam(StartKE, &start_ke);
        getDoubleParam(EndKE, &end_ke);

        double step_size = value;
        // We need to ensure there will be no more than 2000 steps
        // Check if we need to alter the requested step size
        double no_of_steps = (end_ke - start_ke) / step_size;
        if (no_of_steps > MAX_NO_OF_STEPS){
            step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;
        }

        setEAParam(varIndex, step_size);

        std::vector<EAVariable*> v;
        v.push_back(getEAParam(varIndex));
        std::string jsonOut(jg->put(v));

        sprintf(cmd, jsonOut.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);
        epicsThreadSleep(0.1);

        setEAParam(StartKE, start_ke);
        v.clear();
        v.push_back(getEAParam(StartKE));
        std::string jsonOut2(jg->put(v));

        sprintf(cmd, jsonOut2.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);
        epicsThreadSleep(0.1);

        setEAParam(EndKE, end_ke);
        v.clear();
        v.push_back(getEAParam(EndKE));
        std::string jsonOut3(jg->put(v));

        sprintf(cmd, jsonOut3.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

    } else if (!setEAParam(varIndex, value)) {
        setDoubleParam(varIndex, value);

        if (ADMBAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));

            sprintf(cmd, jsonOut.c_str() );
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }
        if (!status){
            DEBUG(1, "Updating status due to double type parameter change");
            status = readStatus();
        }
        if (status) {
            setEAParam(varIndex, oldValue);
            setDoubleParam(varIndex, oldValue);
            status=asynSuccess;
        }
    }
    else {
        if (varIndex < FIRST_SIM_DETECTOR_PARAM) {
            DEBUG(4, "Writing ADDriver Float64 variable.")
            status = ADDriver::writeFloat64(pasynUser, value);
        }
    }

    if (varIndex == CentreKE){
        // Update the axes scales
        getAll();
        setEnergyScales();
    }

    detectorAutoOff();

    callParamCallbacks();

    return status;
}


asynStatus ADMBAnalyser::writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual)
{
    DEBUG(5, "ADMBAnalyser::writeOctet(asynUser, const char*, size_t, size_t) has been called.");

    if (!ADMBAnalyserParamsInstantiated_) { return asynSuccess; }
    
    int varIndex = pasynUser->reason;

    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Octet parameter named: " << reasonName);

    asynStatus status = asynSuccess;
    char cmd[EA_MAX_STRING];

    std::string newValue(value);
    std::string oldValue;
    getStringParam(varIndex, oldValue);

    if (!setEAParam(varIndex, newValue)) {
        status = (asynStatus)setStringParam(varIndex, (char *)value);
        if (ADMBAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));
            sprintf(cmd, jsonOut.c_str() );
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }
        if (status) {
            setEAParam(varIndex, oldValue);
            setStringParam(varIndex, oldValue);
            status = asynSuccess;
        }
    }
    else {
        if (varIndex < FIRST_SIM_DETECTOR_PARAM) {
            status = ADDriver::writeOctet(pasynUser, value, nChars, nActual);
        }
    }

    callParamCallbacks();

    return status;
}


asynStatus writeEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements)
{
    asynStatus status = asynSuccess;
    return status;
}


asynStatus ADMBAnalyser::readEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements, size_t *nIn)
{
    DEBUG(5, "ADMBAnalyser::readEnum(asynUser, char[], int[], int[], size_t, size_t*) has been called.");

    asynStatus status = asynSuccess;

    int varIndex = pasynUser->reason;

    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Enum parameter named: " << reasonName);

    if (paramMap.count(varIndex) > 0) {
        size_t count = 0;
        EAVariable *v_enum = getEAParam(varIndex);
        std::vector<std::string> allowed_values = v_enum->getAllowedValues();
        for (unsigned index = 0; index < allowed_values.size(); index++){
            if (strings[index]){
                free(strings[index]);
            }
            strings[index] = epicsStrDup(allowed_values[index].c_str());
            values[index] = index;
            severities[index] = 0;
            count = index+1;
        }
        *nIn = count;
    } else {
        *nIn = 0;
        status = asynError;
    }

    return status;
}


/** Configuration command, called directly or from iocsh */
extern "C" int ADMBAnalyserConfig(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort, 
                                 int maxBuffers, int maxMemory, int priority, int stackSize, int debugLevel)
{
    new ADMBAnalyser(portName, driverPort, driverDataPort, driverLiveDataPort,
                    (maxBuffers < 0) ? 0 : maxBuffers,
                    (maxMemory < 0) ? 0 : maxMemory,
                    priority, stackSize,
					debugLevel);
    return(asynSuccess);
}

/** Code for iocsh registration */
static const iocshArg ADMBAnalyserConfigArg0 = {"Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg1 = {"Driver Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg2 = {"Driver Data Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg3 = {"Driver Live Data Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg4 = {"maxBuffers", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg5 = {"maxMemory", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg6 = {"priority", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg7 = {"stackSize", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg8 = {"debug", iocshArgInt};
static const iocshArg * const ADMBAnalyserConfigArgs[] =  {&ADMBAnalyserConfigArg0,
                                                          &ADMBAnalyserConfigArg1,
                                                          &ADMBAnalyserConfigArg2,
                                                          &ADMBAnalyserConfigArg3,
                                                          &ADMBAnalyserConfigArg4,
                                                          &ADMBAnalyserConfigArg5,
                                                          &ADMBAnalyserConfigArg6,
                                                          &ADMBAnalyserConfigArg7,
                                                          &ADMBAnalyserConfigArg8,
														  };

static const iocshFuncDef configADMBAnalyser = {"ADMBAnalyserConfig", 9, ADMBAnalyserConfigArgs};

static void configADMBAnalyserCallFunc(const iocshArgBuf *args)
{
	ADMBAnalyserConfig(args[0].sval, args[1].sval, args[2].sval, args[3].sval,
					args[4].ival, args[5].ival, args[6].ival, args[7].ival, args[8].ival);
}

static void ADMBAnalyserRegister(void)
{
    iocshRegister(&configADMBAnalyser, configADMBAnalyserCallFunc);
}

extern "C" {
    epicsExportRegistrar(ADMBAnalyserRegister);
}


void ADMBAnalyser::pushParams()
/**
 * Send the EA parameters list to the json generator
 * (map including parameter name and indicating if string/number).
 */
{
    DEBUG(5, "ADMBAnalyser::pushParams() has been called.");

    jg->flushStringList();
    for (std::map<int, EAVariable*>::iterator it = paramMap.begin(); it != paramMap.end(); ++it)  {
        bool isString = false;
        EAVariable::EAValueType_t t = it->second->getType();
        if ((t == EAVariable::EATypeString) || (t == EAVariable::EATypeEnum)) {isString = true;}
        jg->addToStringList(it->second->name, isString);
    }
    DEBUG(1, "Pushed parameters to json generator");
}


std::string ADMBAnalyser::makePutRandoms()
/**
 * Set a new value to four random EA parameters.
 */
{
    DEBUG(5, "ADMBAnalyser::makePutRandoms() has been called.");

    int indices[8] = { 0,1,2,3,4,5,6,7 };
    std::random_shuffle(indices, indices + 8);
    std::map<int, EAVariable*>::iterator item = paramMap.begin();
    std::vector<EAVariable*> v;
    for (int i = 0; i < 4; i++){
        std::advance( item, indices[i] );
        item->second->setRandomValue();
        v.push_back(item->second);
        item = paramMap.begin();
    }
    std::string jsonOut(jg->put(v));
    return jsonOut;
}


std::string ADMBAnalyser::makeGetRandoms()
/**
 * Get a list of four random EA parameters.
 */
{
    DEBUG(5, "ADMBAnalyser::makeGetRandoms() has been called.");

    int indices[8] = { 0,1,2,3,4,5,6,7 };
    std::random_shuffle(indices, indices + 8);
    std::map<int, EAVariable*>::iterator item = paramMap.begin();
    std::vector<EAVariable*> v;
    for (int i = 0; i < 4; i++) {
        std::advance( item, indices[i] );
        v.push_back(item->second);
        item = paramMap.begin();
    }
    return jg->get(v);
}


void ADMBAnalyser::printParams()
/**
 * Print a list of all MBS-specific parameters and their current values.
*/
{
    DEBUG(5, "ADMBAnalyser::printParams() has been called.");

    DEBUG(0, "Current EA Parameters:");
    DEBUG(0, "Qty: " << paramMap.size());
    DEBUG(0, "Parameters:");
    for (std::map<int, EAVariable*>::iterator it = paramMap.begin(); it != paramMap.end(); it++)  {
        DEBUG(0, (*it).first << ") " << it->second->name << ", " << it->second->getStringValue());
    }
}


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
    setEAParam("actScans", numScans );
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


asynStatus ADMBAnalyser::pushParam(EAVariable *ea)
{
    DEBUG(5, "ADMBAnalyser::pushParam() has been called.");

    DEBUG(0, "Pushing EA Parameter...");

    asynStatus status = asynSuccess;

    char cmd[EA_MAX_STRING];
    std::vector<EAVariable*> v;
    v.push_back(ea);
    std::string jsonOut(jg->put(v));
    sprintf(cmd, jsonOut.c_str() );
    DEBUG(3, "Pushing EA Parameter command: " << cmd);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::setMBSValue(int param, double value)
{
    DEBUG(5, "ADMBAnalyser::setMBSValue() has been called.");

    asynStatus status = asynSuccess;

    // First set the MBS Parameter value
    setEAParam(param, value);

    // Setup the JSON message and send it
    char cmd[EA_MAX_STRING];
    std::vector<EAVariable*> v;
    v.push_back(getEAParam(param));
    std::string jsonOut(jg->put(v));    
    sprintf(cmd, jsonOut.c_str() );

    DEBUG(3, "Setting MBS parameter " << param << " to value " << value);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


asynStatus ADMBAnalyser::validateImageSize()
{
    DEBUG(5, "ADMBAnalyser::validateImageSize() has been called.");

    int startX = getEAParam("startX")->getIntValue();
    int startY = getEAParam("startY")->getIntValue();
    int endX = getEAParam("endX")->getIntValue();
    int endY = getEAParam("endY")->getIntValue();

    if (startX >= endX) {
        DEBUG(0, "WARNING: startX >= endX - setting to min, max values");

        int minX = getEAParam("startX")->getIntMin();
        if (!pushParam( getEAParam("startX") ) ) {
            setEAParam("startX", minX);
            setIntegerParam(StartX, minX);
        }
        else {
            DEBUG(0, "WARNING: could not set startX to safe value");
        }

        int maxX = getEAParam("startX")->getIntMax();
        if (!pushParam( getEAParam("endX") ) ) {
            setEAParam("endX", maxX);
            setIntegerParam(EndX, maxX);
        }
        else {
            DEBUG(0, "WARNING: could not set endX to safe value");
        }
    }

    if (startY >= endY) {
        DEBUG(0, "WARNING: startY >= endY - setting to min, max values");

        int minY = getEAParam("startY")->getIntMin();
        if (!pushParam( getEAParam("startY") ) ) {
            setEAParam("startY", minY);
            setIntegerParam(StartY, minY);
        }
        else {
            DEBUG(0, "WARNING: could not set startY to safe value");
        }

        int maxY = getEAParam("startY")->getIntMax();
        if (!pushParam( getEAParam("endY") ) ) {
            setEAParam("endY", maxY);
            setIntegerParam(EndY, maxY);
        }
        else {
            DEBUG(0, "WARNING: could not set endY to safe value");
        }
    }

    getImageSize();
    callParamCallbacks();

    return asynSuccess;
}
