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
#include <memory>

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

void set_debug_level(unsigned int level) {
    debug_level = level;
}

// WRITEREAD_TIMEOUT, MAX_ENERGY_SCALE, MAX_LENS_SCALE, MAX_NO_OF_STEPS, THREAD_STACK_SIZE
// -> defined in ADMBAnalyser.h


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

/** Constructor for ADMBAnalyser
 * This function initializes the driver, creates the necessary parameters, and establishes the initial connection to the analyser.
 * It also creates the threads for handling acquisition and live data updates.
 */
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
    detectorIsOn_ = true;  // conservative: assume on until we know otherwise

    portUser_  = NULL;
    portDataUser_ = NULL;
    controlTransport_  = nullptr;
    dataTransport_     = nullptr;
    liveDataTransport_ = nullptr;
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

    // Create the parameters for the connection status and acquisition progress
    createParam(ADMBAnalyserConnectString,           asynParamInt32,         &ADMBAnalyserConnect_);
    createParam(ADMBAnalyserConnectedString,         asynParamInt32,         &ADMBAnalyserConnected_);
    createParam(ADMBAnalyserDataConnectedString,     asynParamInt32,         &ADMBAnalyserDataConnected_);
    createParam(ADMBAnalyserLiveDataConnectedString, asynParamInt32,         &ADMBAnalyserLiveDataConnected_);
    createParam(ADMBAnalyserLiveDataEnabledString,   asynParamInt32,         &ADMBAnalyserLiveDataEnabled_);
    createParam(ADMBAnalyserPauseAcqString,          asynParamInt32,         &ADMBAnalyserPauseAcq_);
    createParam(ADMBAnalyserTotalProgressString,     asynParamInt32,         &ADMBAnalyserTotalProgress_);
    createParam(ADMBAnalyserPreProgressString,       asynParamInt32,         &ADMBAnalyserPreProgress_);
    createParam(ADMBAnalyserProgressCounterString,   asynParamInt32,         &ADMBAnalyserProgressCounter_);
    createParam(ADMBAnalyserProgressPctString,       asynParamInt32,         &ADMBAnalyserProgressPct_);
    createParam(ADMBAnalyserDetectorOffString,       asynParamInt32,         &ADMBAnalyserDetectorOff_);
    createParam(ADMBAnalyserDetOffOverrideString,    asynParamInt32,         &ADMBAnalyserDetOffOverride_);
    createParam(ADMBAnalyserEnergyScaleString,       asynParamFloat64Array,  &ADMBAnalyserEScale_);
    createParam(ADMBAnalyserLensScaleString,         asynParamFloat64Array,  &ADMBAnalyserLScale_);
    createParam(ADMBAnalyserStepNumberString,        asynParamInt32,         &ADMBAnalyserStepNumber_);
    createParam(ADMBAnalyserScanNumberString,        asynParamInt32,         &ADMBAnalyserScanNumber_);
    createParam(ADMBAnalyserScanTimeString,          asynParamFloat64,       &ADMBAnalyserScanTime_);
    createParam(ADMBAnalyserLastScanTimeString,      asynParamFloat64,       &ADMBAnalyserLastScanTime_);
    createParam(ADMBAnalyserAcquireTimeString,       asynParamFloat64,       &ADMBAnalyserAcquireTime_);
    createParam(ADMBAnalyserCompletedScansString,    asynParamInt32,         &ADMBAnalyserCompletedScans_);
    createParam(ADMBAnalyserAbortAfterScanString,    asynParamInt32,         &ADMBAnalyserAbortAfterScan_);
    createParam(ADMBAnalyserAcqStartDelayString,     asynParamFloat64,       &ADMBAnalyserAcqStartDelay_);

    // Set some default values specific to the MBS parameters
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

    // Set default values for the connection status and acquisition progress parameters
    status |= setIntegerParam(ADMBAnalyserConnected_,          0);
    status |= setIntegerParam(ADMBAnalyserDataConnected_,      0);
    status |= setIntegerParam(ADMBAnalyserLiveDataConnected_,  0);
    status |= setIntegerParam(ADMBAnalyserLiveDataEnabled_,    0);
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
    status |= setDoubleParam(ADMBAnalyserScanTime_,            0.0);
    status |= setDoubleParam(ADMBAnalyserLastScanTime_,        0.0);
    status |= setDoubleParam(ADMBAnalyserAcquireTime_,         0.0);
    status |= setIntegerParam(ADMBAnalyserCompletedScans_,     0);
    status |= setIntegerParam(ADMBAnalyserAbortAfterScan_,     0);
    status |= setDoubleParam(ADMBAnalyserAcqStartDelay_,       0.0);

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

    /* Setup flag to state this is our first connection, then attempt to establish TCP connections to the analyser
    and create the threads for acquisition and live data handling.
    If connection fails, the driver will keep trying to reconnect every time the user tries to write to a parameter. */
    firstConnect_ = true;
    this->liveMutex_ = epicsMutexCreate();
    status = makeConnection();
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " connection to MBS electron analyser failure\n");
        return;
    }

    /* Create the background thread that updates the acquisition images */
    status = (epicsThreadCreate("ADMBAnalyserTask",
                                epicsThreadPriorityMedium,
                                THREAD_STACK_SIZE,
                                (EPICSTHREADFUNC)ADMBAnalyserTaskC,
                                this) == NULL);
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " epicsThreadCreate failure for ADMBAnalyser task\n");
        return;
    }

    /* Create the background thread that updates the live preview images */
    status = (epicsThreadCreate("ADMBAnalyserLiveDataTask",
                                epicsThreadPriorityMedium,
                                THREAD_STACK_SIZE,
                                (EPICSTHREADFUNC)ADMBAnalyserLiveDataTaskC,
                                this) == NULL);
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " epicsThreadCreate failure for ADMBAnalyser Live Data task\n");
        return;
    }
}


ADMBAnalyser::~ADMBAnalyser()
{
    delete controlTransport_;
    delete dataTransport_;
    delete liveDataTransport_;
    delete jg;
}


// readStatus() -> moved to ADMBConnectionManager.cpp

// handleAcquisitionWaitingState(), processReceivedImageIndex(), readAndProcessImage(),
// updateAcquisitionProgressCounters(), handleMultiImageSequence(),
// handleAcquisitionStatsError(), readAcquisitionStats(), handleAbortAfterScan(),
// handleImageDataReading(), handleAcquisitionEndSequence()
// ADMBAnalyserTask(), ADMBAnalyserLiveDataTask()
// -> moved to ADMBAcquisitionController.cpp

// setEnergyScales(), getSpectra(), substract_images(), reapplyVoltages(),
// dataCallback(), liveDataCallback(), getImageSize(), specCallback(), validateImageSize()
// -> moved to ADMBDataProcessor.cpp



// makeConnection() -> moved to ADMBConnectionManager.cpp


// connect() -> moved to ADMBConnectionManager.cpp


// connectData() -> moved to ADMBConnectionManager.cpp


// connectLiveData() -> moved to ADMBConnectionManager.cpp


// disconnect() -> moved to ADMBConnectionManager.cpp


// getAll() -> moved to ADMBConnectionManager.cpp


// updateParameters(), getParamIndex(), createEAParams(), createEAParam(),
// getEAParam() (both overloads)
// -> moved to ADMBParameterManager.cpp


// setEAParam template definitions are in ADMBAnalyser.h (inline member templates)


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
    bool mappedToAlternateVariable = false;
    int alternateVariableID;
    int alternateVariableValue;

    // Guard against attempts to write to parameters before the first successful connection and parameter initialization.
    if (!ADMBAnalyserParamsInstantiated_) {
        DEBUG(0, "Parameters not yet instantiated, only allowing writes to the connect parameter to enable reconnection.");
        if (varIndex == ADMBAnalyserConnect_) {
            DEBUG(0, "Attempting a reconnection...");
            status = makeConnection();
            return status;
        } else {
            return asynSuccess;
        }
    }

    // If the connection to LabVIEW has been lost, only allow writes to the connect parameter to enable reconnection.
    // This is to avoid attempts to write to other parameters which would fail and cause errors in the absence of a connection.
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (!connected){
        DEBUG(0, "Not connected to LabVIEW, only allowing writes to the connect parameter to enable reconnection.");
        if (varIndex != ADMBAnalyserConnect_){
            setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        } else {
            DEBUG(0, "ADMBAnalyserConnect: " << value);
        }
    }

    // Block EA / driver parameters from being written while acquiring.
    // ADDriver base-class params (index < FIRST_MBS_DETECTOR_PARAM) are allowed
    // through so they can be handled by ADDriver::writeInt32 without triggering
    // a spurious "read-only" error (e.g. POOL_POLL_STATS, NDArrayCallbacks).
    // AbortAfterScan, PauseAcqand LiveDataEnabled must also be writable mid-acquisition.
    getIntegerParam(ADAcquire, &isAquiring);
    if ((isAquiring)
        && (varIndex != ADAcquire)
        && (varIndex != ADReadStatus)
        && (varIndex != ADMBAnalyserAbortAfterScan_)
        && (varIndex != ADMBAnalyserPauseAcq_)
        && (varIndex != ADMBAnalyserLiveDataEnabled_)
        && (varIndex >= FIRST_MBS_DETECTOR_PARAM)) {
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

    // Keep a record of the current parameter value in case write command fails.
    getIntegerParam(ADStatus, &adstatus);
    getIntegerParam(varIndex, &oldValue);

    // Handle writes to specific parameters which require special processing beyond just
    // setting the corresponding EAVariable and sending the new value to LabVIEW.
    DEBUG(1, "writeInt32 called for parameter: " << varIndex << " value: " << value);
    
    if (varIndex == AcqMode || varIndex == LensMode || varIndex == PassEnergy) {
        // Convert integer index from mbbo to the corresponding string value using the list param,
        // then store the string in the EAVariable and send it to LabVIEW.
        int listParamIdx = (varIndex == AcqMode) ? AcqModeList :
                           (varIndex == LensMode) ? LMList : PEList;
        std::string listStr;
        getStringParam(listParamIdx, listStr);
        std::vector<std::string> listItems;
        std::stringstream ssList(listStr);
        std::string listItem;
        while (std::getline(ssList, listItem, ',')) {
            if (!listItem.empty()) listItems.push_back(listItem);
        }
        if (value >= 0 && value < (int)listItems.size()) {
            std::string selectedStr = listItems[value];
            setEAParam(varIndex, selectedStr);
            setIntegerParam(varIndex, value);
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut2(jg->put(v));
            sprintf(cmd, jsonOut2.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);

            if (varIndex == AcqMode) {
                // Changing the acquisition mode to 'Swept' requires changing the step size to ensure compatibility with the new mode.
                if (mode != "Swept" && getEAParam("acqMode")->getStringValue() == "Swept") {
                    epicsThreadSleep(0.1);
                    DEBUG(0, "Mode has been changed to swept mode, setting step size to 0.01");
                    setEAParam(StepSize, 0.01);
                    v.clear();
                    v.push_back(getEAParam(StepSize));
                    std::string jsonOut(jg->put(v));
                    sprintf(cmd, jsonOut.c_str());
                    status = asynWriteRead(cmd, EA_MAX_STRING);
                }
            }
        }

    }

    else if (varIndex == ADAcquire) {
        if (value && (adstatus == ADStatusIdle || adstatus == ADStatusError || adstatus == ADStatusAborted)){
            DEBUG(0, "Start acquisition has been initiated");

            // Check for mode = Auto and only then turn on the detector automatically
            int detOffOverride = 0;
            getIntegerParam(ADMBAnalyserDetOffOverride_, &detOffOverride);

            if (detOffOverride == 0){
                // reapplyVoltages() sends two SET commands (energy nudge + restore)
                // to LabVIEW immediately before signalling the acquisition loop.
                // In most modes this leaves LabVIEW in a transient MOVING state
                // (re-applying lens voltages) when the STATE_MACHINE loop sends
                // START moments later; LabVIEW's swept acquisition cannot accept
                // START while MOVING and silently aborts.  Skip it for Swept mode
                // — the voltages are already set correctly from the user's parameter
                // writes.  Somehow, fixed mode appears unaffected.
                std::string currentMode = getEAParam("acqMode")->getStringValue();
                // if (currentMode != "Swept") {
                if (currentMode == "Fixed") {
                    status = reapplyVoltages("prior to starting to re-apply voltages");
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

    else if (varIndex == NumSteps){
        // Requires recalculating the end KE based on the current start KE and step size
        double start_ke = 0.0;
        double step_size = 0.0;
        getDoubleParam(StartKE, &start_ke);
        getDoubleParam(StepSize, &step_size);

        // We need to set the end KE to result in the correct number of steps
        double end_ke = start_ke + (step_size * (double)value);
        setEAParam(EndKE, end_ke);
        std::vector<EAVariable*> v;
        v.clear();
        v.push_back(getEAParam(EndKE));
        std::string jsonOut3(jg->put(v));

        sprintf(cmd, jsonOut3.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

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

    else if (varIndex == ADNumExposures) {
        // ADNumExposures (from ADBase) has the same meaning as NumScans in this driver.
        // Route writes through NumScans so LabVIEW receives the new value.
        mappedToAlternateVariable = true;
        alternateVariableID = NumScans;
        alternateVariableValue = value;
    }

    else if (varIndex == ADMBAnalyserDetOffOverride_) {
        setIntegerParam(varIndex, value);
        if (value == 1){
            // First send out an energy parameter that will reapply the voltages
            status = reapplyVoltages("as mode set to override");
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

    else if (varIndex == ADMBAnalyserLiveDataEnabled_) {
        setIntegerParam(varIndex, value);
    }

    else if (varIndex == ADMBAnalyserConnect_) {
        DEBUG(0, "Attempting a reconnection to the LabVIEW application...");
        status = makeConnection();
    }

    else if (varIndex == ADMBAnalyserDetectorOff_) {
        status = detectorOff();
    }
    
    // For parameters which are mapped to EAVariables but don't require any special handling,
    // set the new value in the EAVariable and send it to LabVIEW.
    else if (!setEAParam(varIndex, value)) {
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
        // If the write failed, revert the ADDriver parameter to its old value
        // and revert the EAVariable to its old value to keep them in sync.
        if (status) {
            setEAParam(varIndex, oldValue);
            setIntegerParam(varIndex, oldValue);
        }
    }
    
    /* Handle writes to the equivalent EA variables from the ADDriver parameters.
       This ensures that when a user writes to an ADDriver parameter, the corresponding
       EAVariable is updated and the new value is sent to LabVIEW via JSON. */
    if (mappedToAlternateVariable) {
        setIntegerParam(varIndex, value);
        setIntegerParam(alternateVariableID, alternateVariableValue);
        setEAParam(alternateVariableID, alternateVariableValue);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(alternateVariableID));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str() );
        status = asynWriteRead(cmd, EA_MAX_STRING);

        // If the write failed, revert both the ADDriver parameter and the alternate variable to their old values
        if (status) {
            setEAParam(alternateVariableID, oldValue);
            setIntegerParam(alternateVariableID, oldValue);
            setIntegerParam(varIndex, oldValue);
        }
    }

    // For parameters which are not mapped to EAVariables and don't require any special handling,
    // just set the new value in the driver.
    else {
        if (varIndex < FIRST_MBS_DETECTOR_PARAM) {
            DEBUG(4, "Writing ADDriver Int32 variable.")
            status = ADDriver::writeInt32(pasynUser, value);
        }
    }

    // Keep NumScans and the equivalent ADBase NumExposures PV in sync.
    if (varIndex == NumScans && !status) {
        setIntegerParam(ADNumExposures, value);
    }

    if ((varIndex != ADAcquire) && (varIndex != ADReadStatus) && (varIndex != ADMBAnalyserDetectorOff_)) {
        detectorAutoOff();
    }

    callParamCallbacks();
    DEBUG(3, "writeInt32 completed for parameter " << reasonName);

    return status;
}


asynStatus ADMBAnalyser::writeFloat64(asynUser *pasynUser, epicsFloat64 value)
{
    DEBUG(5, "ADMBAnalyser::writeFloat64(asynUser, epicsFloat64) has been called.");

    if (!ADMBAnalyserParamsInstantiated_) {
        DEBUG(0, "Parameters not yet instantiated, only allowing writes to the connect parameter to enable reconnection.");
        return asynSuccess;
    }

    int varIndex = pasynUser->reason;
    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Float64 parameter named: " << reasonName);

    asynStatus status = asynSuccess;
    int adstatus;
    double oldValue;
    char cmd[EA_MAX_STRING];
    std::string mode;

    // Keep a record of the current parameter value in case write command fails.
    getIntegerParam(ADStatus, &adstatus);
    getDoubleParam(varIndex, &oldValue);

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

    // Handle writes to specific parameters which require special processing beyond just
    // setting the corresponding EAVariable and sending the new value to LabVIEW.
    DEBUG(1, "writeFloat64 called for parameter: " << varIndex << " value: " << value);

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

    if (varIndex == CentreKE){

        std::vector<EAVariable*> v;

        if (mode == "Swept"){
            // This variable results in changes to start KE and end KE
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
        }

        // Update CentreKE itself and send to hardware
        setEAParam(CentreKE, value);
        setDoubleParam(CentreKE, value);
        v.clear();
        v.push_back(getEAParam(CentreKE));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str());
        status = asynWriteRead(cmd, EA_MAX_STRING);

        // Read all parameters from hardware to verify updated StartKE/EndKE
        getAll();

        // Log the updated values for debugging
        double verified_start_ke = getEAParam(StartKE)->getDoubleValue();
        double verified_end_ke = getEAParam(EndKE)->getDoubleValue();
        double verified_centre_ke = getEAParam(CentreKE)->getDoubleValue();
        DEBUG(0, "CentreKE update verified in '" << mode << "' mode");
        DEBUG(0, "Hardware values: StartKE=" << verified_start_ke
                << ", EndKE=" << verified_end_ke
                << ", CentreKE=" << verified_centre_ke);
        
        // If the mode is not swept, we need to update the start and end KE to match the new centre KE 
        if (mode != "Swept") {
            setDoubleParam(StartKE, verified_start_ke);
            setDoubleParam(EndKE, verified_end_ke);
            DEBUG(0, "StartKE and EndKE updated in '" << mode << "' mode to match new CentreKE value.");
        }

        // Update the axes scales
        setEnergyScales();
    }

    else if (varIndex == StartKE){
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
        // Re-read all parameters to sync linked swept params (endKe, width, centreKe)
        // that LabVIEW may have recomputed after the startKe change.
        getAll();
    }

    else if (varIndex == EndKE){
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
        // Finally set the end KE
        status = this->setMBSValue(EndKE, end_ke);
        // Re-read all parameters to sync linked swept params (startKe, width, centreKe)
        // that LabVIEW may have recomputed after the endKe change.
        getAll();
    }

    else if (varIndex == StepSize){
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

        // Re-read all parameters from LabVIEW to sync StepSize_RBV (and any other
        // interdependent swept params) to the values LabVIEW has after the full sequence.
        // Without this, the subsequent startKe/endKe writes may cause LabVIEW to
        // recompute stepSize = (endKe-startKe)/numSteps using stale numSteps, reverting
        // StepSize_RBV to the old value.
        getAll();
    }

    // For parameters which are mapped to EAVariables but don't require any special handling,
    // set the new value in the EAVariable and send it to LabVIEW.
    else if (!setEAParam(varIndex, value)) {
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

    // For parameters which are not mapped to EAVariables and don't require any special handling,
    // just set the new value in the driver.
    if (varIndex < FIRST_MBS_DETECTOR_PARAM) {
        DEBUG(4, "Writing ADDriver Float64 variable.")
        status = ADDriver::writeFloat64(pasynUser, value);
    }

    detectorAutoOff();

    callParamCallbacks();
    DEBUG(3, "writeFloat64 completed for parameter " << reasonName);

    return status;
}


asynStatus ADMBAnalyser::writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual)
{
    DEBUG(5, "ADMBAnalyser::writeOctet(asynUser, const char*, size_t, size_t) has been called.");

    if (!ADMBAnalyserParamsInstantiated_) {
        DEBUG(0, "Parameters not yet instantiated, only allowing writes to the connect parameter to enable reconnection.");
        return asynSuccess;
    }
    
    int varIndex = pasynUser->reason;
    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Octet parameter named: " << reasonName);

    asynStatus status = asynSuccess;
    char cmd[EA_MAX_STRING];

    // Keep a record of the current parameter value in case write command fails.
    std::string newValue(value);
    std::string oldValue;
    getStringParam(varIndex, oldValue);

    if (!setEAParam(varIndex, newValue)) {
        status = (asynStatus)setStringParam(varIndex, (char *)value);
        
        // For parameters which are mapped to EAVariables but don't require any special handling,
        // set the new value in the EAVariable and send it to LabVIEW.
        if (ADMBAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));
            sprintf(cmd, jsonOut.c_str() );
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }
        
        // If the write failed, revert the EAVariable to its old value to keep it in sync with the ADDriver parameter.
        if (status) {
            setEAParam(varIndex, oldValue);
            setStringParam(varIndex, oldValue);
            status = asynSuccess;
        }
    }
    
    // For parameters which are not mapped to EAVariables and don't require any special handling,
    // just set the new value in the driver.
    else {
        if (varIndex < FIRST_MBS_DETECTOR_PARAM) {
            status = ADDriver::writeOctet(pasynUser, value, nChars, nActual);
        }
    }

    callParamCallbacks();
    DEBUG(3, "writeOctet completed for parameter " << reasonName);

    return status;
}


asynStatus writeEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements)
{
    // This method is required to be implemented by asynEnum interfaces but is not used in this driver.
    // We handle enum parameters as strings with corresponding list parameters for allowed values.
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

    // For string-backed enum parameters, get allowed values from the corresponding list parameter
    int listParamIndex = -1;
    if      (varIndex == AcqMode)    listParamIndex = AcqModeList;
    else if (varIndex == LensMode)   listParamIndex = LMList;
    else if (varIndex == PassEnergy) listParamIndex = PEList;

    std::vector<std::string> allowed_values;
    if (listParamIndex != -1) {
        std::string listStr;
        getStringParam(listParamIndex, listStr);
        std::stringstream ss(listStr);
        std::string item;
        while (std::getline(ss, item, ',')) {
            if (!item.empty()) {
                allowed_values.push_back(item);
            }
        }
    } else if (paramMap.count(varIndex) > 0) {
        EAVariable *v_enum = getEAParam(varIndex);
        allowed_values = v_enum->getAllowedValues();
    } else {
        *nIn = 0;
        return asynError;
    }

    size_t count = 0;
    for (size_t index = 0; index < allowed_values.size() && index < nElements; index++) {
        if (strings[index]) {
            free(strings[index]);
        }
        strings[index] = epicsStrDup(allowed_values[index].c_str());
        values[index] = (int)index;
        severities[index] = 0;
        count = index + 1;
    }
    *nIn = count;

    return status;
}


// pushParams() -> moved to ADMBParameterManager.cpp


/** Set a new value to four random EA parameters. */
std::string ADMBAnalyser::makePutRandoms()
{
    DEBUG(5, "ADMBAnalyser::makePutRandoms() has been called.");

    int indices[8] = { 0,1,2,3,4,5,6,7 };
    std::random_shuffle(indices, indices + 8);
    auto item = paramMap.begin();
    std::vector<EAVariable*> v;
    for (int i = 0; i < 4; i++){
        std::advance( item, indices[i] );
        item->second->setRandomValue();
        v.push_back(item->second.get());
        item = paramMap.begin();
    }
    std::string jsonOut(jg->put(v));
    return jsonOut;
}


/** Get a list of four random EA parameters. */
std::string ADMBAnalyser::makeGetRandoms()
{
    DEBUG(5, "ADMBAnalyser::makeGetRandoms() has been called.");

    int indices[8] = { 0,1,2,3,4,5,6,7 };
    std::random_shuffle(indices, indices + 8);
    auto item = paramMap.begin();
    std::vector<EAVariable*> v;
    for (int i = 0; i < 4; i++) {
        std::advance( item, indices[i] );
        v.push_back(item->second.get());
        item = paramMap.begin();
    }
    return jg->get(v);
}


// printParams() -> moved to ADMBParameterManager.cpp


// startAcquisition(), stopAcquisition(), getAcquisitionStats(), getAcquisitionImage(),
// detectorOff(), detectorAutoOff()
// -> moved to ADMBAcquisitionController.cpp


// pushParam() -> moved to ADMBParameterManager.cpp


/** Set a new value to an MBS parameter. */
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


/*########################################################################################
IOC shell command registration for ADMBAnalyserConfig
ADMBSAnalyserMain.cpp main() → iocsh → ADMBAnalyserConfig() → ADMBAnalyser() constructor
########################################################################################*/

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