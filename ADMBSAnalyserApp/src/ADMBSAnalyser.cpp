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
#include <epicsExit.h>
#include <cantProceed.h>
#include <iocsh.h>

#include "ADDriver.h"
#include <epicsExport.h>
// Flat includes (not "rapidjson/..."), matching JsonGenerator.cpp's convention and resolved
// via the EPICS-installed headers in the top-level include/ (populated from JsonGenerator's
// build, which DIRS orders before src/ in ADMBSAnalyserApp/Makefile) -- not the vendored
// rapidjson/ subdirectory this file used to reach via a since-removed local duplicate.
#include "rapidjson.h"
#include "document.h"

#include "ADMBSAnalyser.h"
#include "ModeRestriction.h"
#include "EAVariable.h"
#include "FrameProtocol.h"

int debug_level;

static const char *driverName = "ADMBSAnalyser";

// Routes EAVariable::declareError() through the driver's timestamped DEBUG log
// instead of raw std::cout; registered once below since set_debug_level() runs once per ctor.
static void eaVariableErrorLog(const std::string &msg) {
    DEBUG(0, "EAVariable: " << msg);
}

void set_debug_level(unsigned int level) {
    debug_level = level;
    setFrameProtocolDebugLevel(level);
    EAVariable::setErrorLogCallback(eaVariableErrorLog);
}

bool structured_logging_enabled = false;

void set_structured_logging(bool enabled) {
    structured_logging_enabled = enabled;
}

// WRITEREAD_TIMEOUT, MAX_ENERGY_SCALE, MAX_LENS_SCALE, MAX_NO_OF_STEPS, THREAD_STACK_SIZE
// -> defined in ADMBSAnalyser.h


static void ADMBSAnalyserTaskC(void *drvPvt)
{
    ADMBSAnalyser *pPvt = (ADMBSAnalyser *)drvPvt;
    pPvt->ADMBSAnalyserTask();
}

static void ADMBSAnalyserLiveDataTaskC(void *drvPvt)
{
    ADMBSAnalyser *pPvt = (ADMBSAnalyser *)drvPvt;
    pPvt->ADMBSAnalyserLiveDataTask();
}

// epicsAtExit callback (registered in the constructor, below) so ADMBSAnalyserTask()/
// ADMBSAnalyserLiveDataTask() get a chance to exit their loops and sockets get closed
// deterministically on IOC shutdown, instead of only ever being torn down by process exit.
static void ADMBSAnalyserShutdownC(void *drvPvt)
{
    ADMBSAnalyser *pPvt = (ADMBSAnalyser *)drvPvt;
    pPvt->shutdown();
}

/** Constructor for ADMBSAnalyser
 * This function initializes the driver, creates the necessary parameters, and establishes the initial connection to the analyser.
 * It also creates the threads for handling acquisition and live data updates.
 */
ADMBSAnalyser::ADMBSAnalyser(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort,
                         int maxBuffers, size_t maxMemory, int priority, int stackSize, int debugLevel)
            : ADDriver(portName, 4, 100, maxBuffers, maxMemory,
                asynEnumMask | asynFloat64ArrayMask, /* Interfaces that we implement */
                asynEnumMask | asynFloat64ArrayMask, /* Interfaces that do callbacks; No interfaces beyond those set in ADDriver.cpp */
                0, 1, /* ASYN_CANBLOCK=0, ASYN_MULTIDEVICE=0, autoConnect=1 */
                priority, stackSize)
{
    set_debug_level(debugLevel);
    
    const char *functionName = "ADMBSAnalyser";

    srand(time(NULL));
    int status = asynSuccess;
    ADMBSAnalyserParamsInstantiated_ = false;
    detectorIsOn_ = true;  // conservative: assume on until we know otherwise
    totStepsSeeded_ = false;
    lastAcqStatsMsgId_ = -1;
    lastImgMsgId_ = -1;
    firstReplySeen_ = false;
    haveLastFrameTimeStamp_ = false;
    haveStartAckTime_ = false;
    reconnectCount_ = 0;
    stuckSentinelTriggerCount_ = 0;
    shutdownRequested_ = false;

    portUser_  = NULL;
    portDataUser_ = NULL;
    controlTransport_  = nullptr;
    dataTransport_     = nullptr;
    liveDataTransport_ = nullptr;
    DEBUG(2, "portName="<<portName);
    DEBUG(2, "DriverPort="<<driverPort);
    DEBUG(2, "DriverDataPort="<<driverDataPort);
    strcpy(driverPort_, driverPort);
    strcpy(driverDataPort_, driverDataPort);
    strcpy(driverLiveDataPort_, driverLiveDataPort);
    
    this->energy_scale.assign(MAX_ENERGY_SCALE, 0.0);
    this->lens_scale.assign(MAX_LENS_SCALE, 0.0);

    // Create the parameters specific to the MBS electron analyser
    createEAParams();

    // Create the parameters for the connection status and acquisition progress
    createParam(ADMBSAnalyserConnectString,           asynParamInt32,         &ADMBSAnalyserConnect_);
    createParam(ADMBSAnalyserConnectedString,         asynParamInt32,         &ADMBSAnalyserConnected_);
    createParam(ADMBSAnalyserDataConnectedString,     asynParamInt32,         &ADMBSAnalyserDataConnected_);
    createParam(ADMBSAnalyserLiveDataConnectedString, asynParamInt32,         &ADMBSAnalyserLiveDataConnected_);
    createParam(ADMBSAnalyserLiveDataEnabledString,   asynParamInt32,         &ADMBSAnalyserLiveDataEnabled_);
    createParam(ADMBSAnalyserTotalProgressString,     asynParamInt32,         &ADMBSAnalyserTotalProgress_);
    createParam(ADMBSAnalyserPreProgressString,       asynParamInt32,         &ADMBSAnalyserPreProgress_);
    createParam(ADMBSAnalyserProgressCounterString,   asynParamInt32,         &ADMBSAnalyserProgressCounter_);
    createParam(ADMBSAnalyserProgressPctString,       asynParamInt32,         &ADMBSAnalyserProgressPct_);
    createParam(ADMBSAnalyserImageIndexString,        asynParamInt32,         &ADMBSAnalyserImageIndex_);
    createParam(ADMBSAnalyserDetectorOffString,       asynParamInt32,         &ADMBSAnalyserDetectorOff_);
    createParam(ADMBSAnalyserStateString,             asynParamInt32,         &ADMBSAnalyserState_);
    createParam(ADMBSAnalyserLastBufferString,        asynParamInt32,         &ADMBSAnalyserLastBuffer_);
    createParam(ADMBSAnalyserEnergyScaleString,       asynParamFloat64Array,  &ADMBSAnalyserEScale_);
    createParam(ADMBSAnalyserLensScaleString,         asynParamFloat64Array,  &ADMBSAnalyserLScale_);
    createParam(ADMBSAnalyserStepNumberString,        asynParamInt32,         &ADMBSAnalyserStepNumber_);
    createParam(ADMBSAnalyserScanNumberString,        asynParamInt32,         &ADMBSAnalyserScanNumber_);
    createParam(ADMBSAnalyserScanTimeString,          asynParamFloat64,       &ADMBSAnalyserScanTime_);
    createParam(ADMBSAnalyserLastScanTimeString,      asynParamFloat64,       &ADMBSAnalyserLastScanTime_);
    createParam(ADMBSAnalyserAcquireTimeString,       asynParamFloat64,       &ADMBSAnalyserAcquireTime_);
    createParam(ADMBSAnalyserCompletedScansString,    asynParamInt32,         &ADMBSAnalyserCompletedScans_);
    createParam(ADMBSAnalyserAbortAfterScanString,    asynParamInt32,         &ADMBSAnalyserAbortAfterScan_);
    createParam(ADMBSAnalyserAcqStartDelayString,     asynParamFloat64,       &ADMBSAnalyserAcqStartDelay_);
    createParam(ADMBSAnalyserControlTimeoutString,    asynParamFloat64,       &ADMBSAnalyserControlTimeout_);
    createParam(ADMBSAnalyserStandbyTimeoutMsString,  asynParamInt32,         &ADMBSAnalyserStandbyTimeoutMs_);
    createParam(ADMBSAnalyserLastFrameLatencyMsString, asynParamInt32,        &ADMBSAnalyserLastFrameLatencyMs_);
    createParam(ADMBSAnalyserReconnectCountString,    asynParamInt32,         &ADMBSAnalyserReconnectCount_);
    createParam(ADMBSAnalyserStuckCountString,        asynParamInt32,         &ADMBSAnalyserStuckCount_);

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

    // Set default values for the connection status and acquisition progress parameters.
    // All of these default to 0 (int) / 0.0 (double), so initialise them from a table
    // instead of one repeated setXxxParam(..., 0) line per parameter.
    static const int zeroIntParams[] = {
        ADMBSAnalyserConnected_,         ADMBSAnalyserDataConnected_,
        ADMBSAnalyserLiveDataConnected_, ADMBSAnalyserLiveDataEnabled_,
        ADMBSAnalyserTotalProgress_,
        ADMBSAnalyserPreProgress_,       ADMBSAnalyserProgressCounter_,
        ADMBSAnalyserProgressPct_,       ADMBSAnalyserImageIndex_,
        ADMBSAnalyserDetectorOff_,       ADMBSAnalyserState_,
        ADMBSAnalyserLastBuffer_,        ADMBSAnalyserStepNumber_,
        ADMBSAnalyserScanNumber_,        ADMBSAnalyserCompletedScans_,
        ADMBSAnalyserAbortAfterScan_,
        ADMBSAnalyserLastFrameLatencyMs_, ADMBSAnalyserReconnectCount_, ADMBSAnalyserStuckCount_,
    };
    for (int param : zeroIntParams) {
        status |= setIntegerParam(param, 0);
    }
    status |= setIntegerParam(NDArrayCallbacks, 1);

    static const int zeroDoubleParams[] = {
        ADMBSAnalyserScanTime_, ADMBSAnalyserLastScanTime_,
        ADMBSAnalyserAcquireTime_, ADMBSAnalyserAcqStartDelay_,
    };
    for (int param : zeroDoubleParams) {
        status |= setDoubleParam(param, 0.0);
    }

    // Seeded from the compile-time constants they replace at their call sites; a client can
    // still override them at runtime via these two PVs.
    status |= setDoubleParam(ADMBSAnalyserControlTimeout_, WRITEREAD_TIMEOUT * 16.0);
    status |= setIntegerParam(ADMBSAnalyserStandbyTimeoutMs_, LABVIEW_STANDBY_TIMEOUT_MS);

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

    /* Establish the initial connection before creating the acquisition and live threads. */
    firstConnect_ = true;
    this->controlMutex_ = epicsMutexCreate();
    this->dataMutex_ = epicsMutexCreate();
    this->liveMutex_ = epicsMutexCreate();
    status = makeConnection();
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " connection to MBS electron analyser failure\n");
        return;
    }

    /* Create the background thread that updates the acquisition images */
    status = (epicsThreadCreate("ADMBSAnalyserTask",
                                epicsThreadPriorityMedium,
                                THREAD_STACK_SIZE,
                                (EPICSTHREADFUNC)ADMBSAnalyserTaskC,
                                this) == NULL);
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " epicsThreadCreate failure for ADMBSAnalyser task\n");
        return;
    }

    /* Create the background thread that updates the live preview images */
    status = (epicsThreadCreate("ADMBSAnalyserLiveDataTask",
                                epicsThreadPriorityMedium,
                                THREAD_STACK_SIZE,
                                (EPICSTHREADFUNC)ADMBSAnalyserLiveDataTaskC,
                                this) == NULL);
    if (status) {
        DEBUG(0, "" << driverName << ":" << functionName << " epicsThreadCreate failure for ADMBSAnalyser Live Data task\n");
        return;
    }

    epicsAtExit(ADMBSAnalyserShutdownC, this);
}


ADMBSAnalyser::~ADMBSAnalyser()
{
    // Follow the same locking rule as every other deleter of these pointers (see
    // ADMBSAnalyser.h), even though in practice the acquisition/live-data threads
    // outlive this destructor for the lifetime of a running IOC.
    { EpicsMutexGuard guard(controlMutex_); delete controlTransport_; }
    { EpicsMutexGuard guard(dataMutex_);    delete dataTransport_; }
    { EpicsMutexGuard guard(liveMutex_);    delete liveDataTransport_; }
}


// This file's original content was split out into:
//   ADMBSAcquisitionController.cpp  - acquisition state machine and command methods
//   ADMBSDataProcessor.cpp          - energy/lens scales, image callbacks, image arithmetic
//   ADMBSConnectionManager.cpp      - connect/disconnect/getAll/readStatus
//   ADMBSParameterManager.cpp       - EA parameter creation, sync, and lookup
// See each file's own header comment for its exact method list.


// setEAParam template definitions are in ADMBSAnalyser.h (inline member templates)


// Maps a string-backed enum parameter's varIndex to its corresponding comma-separated
// list parameter's index. Returns -1 if varIndex is not one of these enum parameters.
int ADMBSAnalyser::enumListParamIndex(int varIndex)
{
    if (varIndex == AcqMode)    return AcqModeList;
    if (varIndex == LensMode)   return LMList;
    if (varIndex == PassEnergy) return PEList;
    if (varIndex == SlitNo)     return SlitNoList;
    return -1;
}

// Splits a comma-separated string into its (non-empty) items.
std::vector<std::string> ADMBSAnalyser::splitCommaList(const std::string &str)
{
    std::vector<std::string> items;
    std::stringstream ss(str);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) items.push_back(item);
    }
    return items;
}


// The pure lookup (table scan + message formatting) lives in ModeRestriction.h so
// it can be unit-tested (etc/tests/test_ModeRestriction.cpp) without an EPICS runtime; only
// the table itself needs building here, since NumSteps/DithSteps/StepSize/StartKE/EndKE are
// asyn parameter indices assigned at runtime (createParam()), not compile-time constants.
bool ADMBSAnalyser::paramRestrictedInMode(int varIndex, const std::string &mode, std::string &errorMessage)
{
    const ModeRestriction restrictions[] = {
        { NumSteps,  "NumSteps",     "Fixed"  },
        { DithSteps, "dither steps", "Fixed"  },
        { NumSteps,  "NumSteps",     "Dither" },
        { DithSteps, "dither steps", "Swept"  },
        { StepSize,  "step size",    "Fixed"  },
        { StartKE,   "start KE",     "Fixed"  },
        { EndKE,     "end KE",       "Fixed"  },
        { StepSize,  "step size",    "Dither" },
        { StartKE,   "start KE",     "Dither" },
        { EndKE,     "end KE",       "Dither" },
    };
    return checkModeRestriction(varIndex, mode, restrictions,
                                 sizeof(restrictions) / sizeof(restrictions[0]), errorMessage);
}


// Rejects a write whose value falls outside the stored EAInt bounds for varIndex. Only
// called for StartX/EndX/StartY/EndY/NumSteps/DithSteps - the parameters with a
// LabVIEW-confirmed bound (see ADMBSParameterManager.cpp::createEAParams()); CentreKE/
// StartKE/EndKE have no known safe bound and are deliberately never passed here.
bool ADMBSAnalyser::checkIntRange(int varIndex, int value, std::string &errorMessage)
{
    EAVariable *p = getEAParam(varIndex);
    int lo = p->getIntMin();
    int hi = p->getIntMax();
    // A degenerate range means LabVIEW supplied no limits for this parameter; use the
    // driver-side bounds instead of rejecting every value.
    if (hi <= lo) {
        auto it = defaultIntLimits_.find(varIndex);
        if (it != defaultIntLimits_.end()) {
            lo = it->second.first;
            hi = it->second.second;
        }
    }
    if (value < lo || value > hi) {
        std::ostringstream oss;
        oss << "ERROR: " << p->name << " value " << value << " is outside the valid range ["
            << lo << ", " << hi << "]";
        errorMessage = oss.str();
        return false;
    }
    return true;
}


asynStatus ADMBSAnalyser::writeInt32(asynUser *pasynUser, epicsInt32 value)
{
    DEBUG(5, "ADMBSAnalyser::writeInt32(asynUser, epicsInt32) has been called.");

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

    // Driver-side setting (not a LabVIEW parameter): store it directly, at any time -- see the
    // matching block at the top of writeFloat64() for why it must be handled here.
    if (varIndex == ADMBSAnalyserStandbyTimeoutMs_) {
        if (value < 0) {
            setStringParam(ADStatusMessage, "ERROR: value must not be negative");
            callParamCallbacks();
            return asynError;
        }
        setIntegerParam(varIndex, value);
        callParamCallbacks();
        return asynSuccess;
    }

    // Guard against attempts to write to parameters before the first successful connection and parameter initialization.
    if (!ADMBSAnalyserParamsInstantiated_) {
        DEBUG(1, "Parameters not yet instantiated, only allowing writes to the connect parameter to enable reconnection.");
        if (varIndex == ADMBSAnalyserConnect_) {
            DEBUG(1, "Attempting a reconnection...");
            status = makeConnection();
            return status;
        } else {
            return asynSuccess;
        }
    }

    // If the connection to LabVIEW has been lost, only allow writes to the connect parameter to enable reconnection.
    // This is to avoid attempts to write to other parameters which would fail and cause errors in the absence of a connection.
    getIntegerParam(ADMBSAnalyserConnected_, &connected);
    if (!connected){
        DEBUG(1, "Not connected to LabVIEW, only allowing writes to the connect parameter to enable reconnection.");
        if (varIndex != ADMBSAnalyserConnect_){
            setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        } else {
            DEBUG(1, "ADMBSAnalyserConnect: " << value);
        }
    }

    // Block or allow MBS parameters during acquisition according to mode-dependent rules.
    // ADDriver base-class params (index < FIRST_MBS_DETECTOR_PARAM) are always allowed
    // through so they can be handled by ADDriver::writeInt32 without triggering
    // a spurious "read-only" error (e.g. POOL_POLL_STATS, NDArrayCallbacks).
    // Control params (ADAcquire, ADReadStatus, AbortAfterScan, DetectorOff,
    // LiveDataEnabled) are always writable regardless of acquisition state.
    getIntegerParam(ADAcquire, &isAquiring);
    if (isAquiring
        && (varIndex != ADAcquire)
        && (varIndex != ADReadStatus)
        && (varIndex != ADMBSAnalyserAbortAfterScan_)
        && (varIndex != ADMBSAnalyserDetectorOff_)
        && (varIndex != ADMBSAnalyserLiveDataEnabled_)
        && (varIndex >= FIRST_MBS_DETECTOR_PARAM)) {

        mode = getEAParam("acqMode")->getStringValue();

        // These parameters will cause LabVIEW to abort the acquisition if changed.
        if (varIndex == LensMode || varIndex == PassEnergy || varIndex == AcqMode || varIndex == DithSteps) {
            setStringParam(ADStatusMessage, "ERROR: Parameter cannot be changed during acquisition");
            DEBUG(1, "Parameter " << reasonName << " cannot be changed during acquisition (would abort LabVIEW).");
            return asynError;
        }

        // NumScans (and ADNumExposures which maps to it) can be updated in all modes, but
        // only if the new value exceeds currentScan + 1.  Requiring at least two scans of
        // headroom avoids a race where LabVIEW finishes the current scan (and stops) before
        // the driver has processed the updated NumScans value, leaving the driver stuck acquiring.
        if (varIndex == NumScans || varIndex == ADNumExposures) {
            int currentScan = 0;
            getIntegerParam(ADMBSAnalyserScanNumber_, &currentScan);
            if (value <= currentScan + 1) {
                setStringParam(ADStatusMessage, "ERROR: NumScans must be at least 2 greater than current scan number during acquisition");
                DEBUG(1, "NumScans value " << value << " must be > currentScan+1 (" << (currentScan + 1) << ") to avoid a race condition.");
                return asynError;
            }
            // Value is acceptable; allow the write to proceed.
        }
        else {
            // No other integer parameters may be changed during acquisition in any mode.
            setStringParam(ADStatusMessage, "ERROR: Parameters are read-only during acquisition");
            DEBUG(1, "Parameter " << reasonName << " is read-only during acquisition, write attempt ignored.");
            return asynError;
        }
    }

    // Perform checks on the mode to see if the parameter is allowed to be changed
    mode = getEAParam("acqMode")->getStringValue();
    {
        std::string modeErrMsg;
        if (paramRestrictedInMode(varIndex, mode, modeErrMsg)) {
            setStringParam(ADStatusMessage, modeErrMsg.c_str());
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }

    // Keep a record of the current parameter value in case write command fails.
    getIntegerParam(ADStatus, &adstatus);
    getIntegerParam(varIndex, &oldValue);

    // Before sending a SET to LabVIEW, wait for it to reach STANDBY so that the
    // previous parameter write has been fully applied.  Only poll EA/MBS params
    // (varIndex >= FIRST_MBS_DETECTOR_PARAM) when not acquiring and connected.
    // ADMBSAnalyserLastBuffer_ is excluded: it's not a SET to LabVIEW, and it must stay
    // callable while LabVIEW is genuinely still acquiring after an IOC restart (only
    // this driver's own ADAcquire, checked inside getLastBuffer() itself, should gate it).
    if (!isAquiring && connected && (varIndex == ADAcquire ||
        (varIndex >= FIRST_MBS_DETECTOR_PARAM && varIndex != ADMBSAnalyserLastBuffer_))) {
        asynStatus waitSt;
        {
            DriverUnlockGuard unlockForWait(this);
            waitSt = waitForLabViewStandby();
        }
        if (waitSt != asynSuccess) {
            DEBUG(0, "Timed out waiting for LabVIEW STANDBY before writing " << reasonName);
            setStringParam(ADStatusMessage, "Timed out waiting for LabVIEW STANDBY");
            setIntegerParam(ADStatus, ADStatusError);
            callParamCallbacks();
            return asynError;
        }
    }

    // Handle writes to specific parameters which require special processing beyond just
    // setting the corresponding EAVariable and sending the new value to LabVIEW.
    DEBUG(3, "writeInt32 called for parameter: " << varIndex << " value: " << value);
    
    if (varIndex == AcqMode || varIndex == LensMode || varIndex == PassEnergy || varIndex == SlitNo) {
        // Convert integer index from mbbo to the corresponding string value using the list param,
        // then store the string in the EAVariable and send it to LabVIEW.
        std::string listStr;
        getStringParam(enumListParamIndex(varIndex), listStr);
        std::vector<std::string> listItems = splitCommaList(listStr);
        if (value >= 0 && value < (int)listItems.size()) {
            std::string selectedStr = listItems[value];
            setEAParam(varIndex, selectedStr);
            setIntegerParam(varIndex, value);
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut2(jg->put(v));
            snprintf(cmd, sizeof(cmd), "%s", jsonOut2.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);

            if (varIndex == AcqMode) {
                // Changing the acquisition mode to 'Swept' requires changing the step size to ensure compatibility with the new mode.
                if (mode != "Swept" && getEAParam("acqMode")->getStringValue() == "Swept") {
                    epicsThreadSleep(0.1);
                    DEBUG(1, "Mode has been changed to swept mode, setting step size to 0.01");
                    setEAParam(StepSize, 0.01);
                    v.clear();
                    v.push_back(getEAParam(StepSize));
                    std::string jsonOut(jg->put(v));
                    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
                    status = asynWriteRead(cmd, EA_MAX_STRING);
                }
            }
        }

    }

    else if (varIndex == ADAcquire) {
        if (value && (adstatus == ADStatusIdle || adstatus == ADStatusError || adstatus == ADStatusAborted)){
            // Now send an event to wake up the electronAnalyser task.
            DEBUG(2, "Start acquisition has been initiated; signalling acquisition loop.");
            epicsEventSignal(this->startEventId_);
        }

        if (!value && (adstatus != ADStatusIdle)){
            epicsEventTryWait(stopEventId_);
            DEBUG(1, "Abort has been initiated");
            // Send an immediate detector off
            DEBUG(1, "Aborting - detectorOff called");
            status = detectorOff();
            DEBUG(1, "Aborting - set acquire off");
            setIntegerParam(ADAcquire, 0);
            setIntegerParam(ADStatus, ADStatusAborted);
            callParamCallbacks();
            // We need to wait here to ensure any acquisition loop has been aborted
            // and the stop has been sent to the LabVIEW application.  This abort
            // can take some time so pause for that duration before returning from
            // this method and calling back into the EPICS records.
            {
                DriverUnlockGuard unlockForWait(this);
                epicsEventWaitWithTimeout(stopEventId_, 5);
            }
            DEBUG(1, "Abort has completed");
        }
    }

    else if (varIndex == NumSteps){
        std::string rangeErrMsg;
        if (!checkIntRange(NumSteps, value, rangeErrMsg)) {
            setStringParam(ADStatusMessage, rangeErrMsg.c_str());
            setIntegerParam(ADStatus, ADStatusError);
            callParamCallbacks();
            return asynError;
        }
        // numSteps is a settable parameter in LabVIEW; send it directly and let
        // LabVIEW recompute the interdependent swept parameters (startKe, endKe).
        setEAParam(NumSteps, value);
        setIntegerParam(NumSteps, value);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(NumSteps));
        std::string jsonOut(jg->put(v));
        snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
        status = asynWriteRead(cmd, EA_MAX_STRING);
        if (!status) {
            getAll();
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

        std::string rangeErrMsg;
        if (!checkIntRange(StartX, value, rangeErrMsg) ||
            !checkIntRange(EndX, value + size - 1, rangeErrMsg)) {
            setStringParam(ADStatusMessage, rangeErrMsg.c_str());
            setIntegerParam(ADStatus, ADStatusError);
            callParamCallbacks();
            return asynError;
        }

        alternateVariableID = getParamIndex("startX");
        alternateVariableValue = value;
        setIntegerParam(varIndex, value);
        setIntegerParam(alternateVariableID, alternateVariableValue);
        // Skip the SET if LabVIEW already holds this value (e.g. autosave restoring the
        // same ROI on IOC boot) - a redundant push can make LabVIEW abort a still-running
        // acquisition even though nothing actually changed.
        if (getEAParam("startX")->getIntValue() != alternateVariableValue) {
            setEAParam(alternateVariableID, alternateVariableValue);
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(alternateVariableID));
            std::string jsonOut(jg->put(v));
            snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }

        alternateVariableID = getParamIndex("endX");
        alternateVariableValue = getEAParam("startX")->getIntValue() + size - 1;
        setIntegerParam(alternateVariableID, alternateVariableValue);
        if (getEAParam("endX")->getIntValue() != alternateVariableValue) {
            setEAParam(alternateVariableID, alternateVariableValue);
            std::vector<EAVariable*> ve;
            ve.push_back(getEAParam(alternateVariableID));
            std::string jsonOut2(jg->put(ve));
            snprintf(cmd, sizeof(cmd), "%s", jsonOut2.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }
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

    else if (varIndex == ADReadStatus) {
        // ADReadStatus (param ~94, "READ_STATUS") is written with value=1 by a
        // periodic 1-second EPICS scan record to trigger the heartbeat getAll()
        // poll.  The resulting "writeInt32 called for parameter: 94 value: 1" and
        // "Calling getAll from readStatus" debug messages are therefore normal and
        // expected — they do not indicate an error.
        DEBUG(4, "Querying ADReadStatus...");
        status = readStatus();
    }

    else if (varIndex == ADMBSAnalyserAbortAfterScan_) {
        setIntegerParam(varIndex, value);
    }

    else if (varIndex == ADMBSAnalyserLiveDataEnabled_) {
        if (value) {
            status = startLiveData();   // sends STARTLD to LabVIEW and sets the flag
            if (status) {
                // Command failed — force the parameter back to 0 so the RBV shows Disabled
                setIntegerParam(varIndex, 0);
                callParamCallbacks();
            }
        } else {
            DEBUG(2, "Live data disabled.");
            setIntegerParam(varIndex, 0);
            callParamCallbacks();
        }
    }

    else if (varIndex == ADMBSAnalyserConnect_) {
        DEBUG(1, "Attempting a reconnection to the LabVIEW application...");
        status = makeConnection();
    }

    else if (varIndex == ADMBSAnalyserDetectorOff_) {
        status = detectorOff();
    }

    else if (varIndex == ADMBSAnalyserLastBuffer_) {
        status = getLastBuffer();
    }
    
    // For parameters which are mapped to EAVariables but don't require any special handling,
    // set the new value in the EAVariable and send it to LabVIEW.
    else if (varIndex == DithSteps && value < 0) {
        // Negative step counts are unambiguously invalid; the upper end of LabVIEW's real
        // behaviour is too fuzzy to safely hard-reject here - see createEAParams().
        setStringParam(ADStatusMessage, "ERROR: dithSteps value must not be negative");
        setIntegerParam(ADStatus, ADStatusError);
        callParamCallbacks();
        return asynError;
    }
    else if (varIndex == StartX || varIndex == EndX || varIndex == StartY || varIndex == EndY) {
        // Direct writes to these EAVariables (as opposed to the usual ADMinX/ADMinY/
        // ADSizeX/ADSizeY aliases, already validated above) are not currently exposed by
        // any db record, but are validated here too for defence in depth.
        std::string rangeErrMsg;
        if (!checkIntRange(varIndex, value, rangeErrMsg)) {
            setStringParam(ADStatusMessage, rangeErrMsg.c_str());
            setIntegerParam(ADStatus, ADStatusError);
            callParamCallbacks();
            return asynError;
        }
        if (!setEAParam(varIndex, value)) {
            setIntegerParam(varIndex, value);
            if (ADMBSAnalyserParamsInstantiated_) {
                std::vector<EAVariable*> v;
                v.push_back(getEAParam(varIndex));
                std::string jsonOut(jg->put(v));

                snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
                status = asynWriteRead(cmd, EA_MAX_STRING);

                if (!status){
                    DEBUG(3, "Updating status due to integer type parameter change");
                    status = readStatus();
                }
            }
            if (status) {
                setEAParam(varIndex, oldValue);
                setIntegerParam(varIndex, oldValue);
            }
        }
    }
    else if (!setEAParam(varIndex, value)) {
        setIntegerParam(varIndex, value);
        if (ADMBSAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));

            snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);

            if (!status){
                DEBUG(3, "Updating status due to integer type parameter change");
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
        // Only startY/endX/endY route through here with a LabVIEW-confirmed bound to
        // check (startX is validated directly in the ADMinX branch above); softBinX/
        // softBinY/numScans are not range-checked - see createEAParams().
        if (alternateVariableID == StartY || alternateVariableID == EndX || alternateVariableID == EndY) {
            std::string rangeErrMsg;
            if (!checkIntRange(alternateVariableID, alternateVariableValue, rangeErrMsg)) {
                setStringParam(ADStatusMessage, rangeErrMsg.c_str());
                setIntegerParam(ADStatus, ADStatusError);
                callParamCallbacks();
                return asynError;
            }
        }
        setIntegerParam(varIndex, value);
        setIntegerParam(alternateVariableID, alternateVariableValue);
        // Skip the SET if LabVIEW already holds this value (e.g. autosave restoring the
        // same ROI/bin on IOC boot) - a redundant push can make LabVIEW abort a
        // still-running acquisition even though nothing actually changed.
        if (getEAParam(alternateVariableID)->getIntValue() != alternateVariableValue) {
            setEAParam(alternateVariableID, alternateVariableValue);
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(alternateVariableID));
            std::string jsonOut(jg->put(v));
            snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);

            // If the write failed, revert both the ADDriver parameter and the alternate variable to their old values
            if (status) {
                setEAParam(alternateVariableID, oldValue);
                setIntegerParam(alternateVariableID, oldValue);
                setIntegerParam(varIndex, oldValue);
            }
        }
    }

    // For parameters which are not mapped to EAVariables and don't require any special handling,
    // just set the new value in the driver.
    // Note: ADBase / asynNDArrayDriver params below FIRST_MBS_DETECTOR_PARAM that have no
    // special handler (e.g. NDPoolPollStats, param ~62, "POOL_POLL_STATS") land here.
    // NDPoolPollStats is written with value=0 by a periodic 1-second EPICS scan record that
    // polls NDArray pool statistics; it produces "writeInt32 called for parameter: 62 value: 0"
    // and "Param, index 62 not in parameter map." debug messages.  Both are benign.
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

    callParamCallbacks();
    DEBUG(3, "writeInt32 completed for parameter " << reasonName);

    return status;
}


asynStatus ADMBSAnalyser::writeFloat64(asynUser *pasynUser, epicsFloat64 value)
{
    DEBUG(5, "ADMBSAnalyser::writeFloat64(asynUser, epicsFloat64) has been called.");

    // Driver-side settings (not LabVIEW parameters): store them directly, at any time. They
    // must be handled before the generic path below, which treats every parameter numbered
    // from FIRST_MBS_DETECTOR_PARAM upwards as a LabVIEW (EA) parameter and silently drops
    // anything not in paramMap.
    if (pasynUser->reason == ADMBSAnalyserAcqStartDelay_ || pasynUser->reason == ADMBSAnalyserControlTimeout_) {
        if (value < 0.0) {
            setStringParam(ADStatusMessage, "ERROR: value must not be negative");
            callParamCallbacks();
            return asynError;
        }
        setDoubleParam(pasynUser->reason, value);
        callParamCallbacks();
        return asynSuccess;
    }

    if (!ADMBSAnalyserParamsInstantiated_) {
        DEBUG(1, "Parameters not yet instantiated, only allowing writes to the connect parameter to enable reconnection.");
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
    {
        std::string modeErrMsg;
        if (paramRestrictedInMode(varIndex, mode, modeErrMsg)) {
            setStringParam(ADStatusMessage, modeErrMsg.c_str());
            setIntegerParam(ADStatus, ADStatusError);
            return asynError;
        }
    }

    // Block or allow float parameters during acquisition according to mode-dependent rules.
    int isAcquiring = 0;
    getIntegerParam(ADAcquire, &isAcquiring);
    if (isAcquiring) {
        if (mode == "Fixed" || mode == "FixedTrigd") {
            // In Fixed/FixedTriggered modes, exposure time, centre kinetic energy, and
            // deflector X/Y may be updated mid-acquisition without interrupting LabVIEW.
            if (varIndex != ADAcquireTime && varIndex != CentreKE && varIndex != DeflX && varIndex != DeflY) {
                setStringParam(ADStatusMessage, "ERROR: Parameter is read-only during acquisition in this mode");
                DEBUG(1, "Parameter " << reasonName << " is read-only during acquisition in " << mode << " mode.");
                return asynError;
            }
        }
        else {
            // In Dither and Swept modes, no float parameters can be changed during acquisition.
            setStringParam(ADStatusMessage, "ERROR: Parameters are read-only during acquisition");
            DEBUG(1, "Parameter " << reasonName << " is read-only during acquisition, write attempt ignored.");
            return asynError;
        }
    }

    // Before sending a SET to LabVIEW, wait for it to reach STANDBY so that the
    // previous parameter write has been fully applied.  Only poll EA/MBS params
    // (varIndex >= FIRST_MBS_DETECTOR_PARAM) when not acquiring and connected.
    if (!isAcquiring && varIndex >= FIRST_MBS_DETECTOR_PARAM) {
        int connected = 0;
        getIntegerParam(ADMBSAnalyserConnected_, &connected);
        if (connected) {
            asynStatus waitSt;
            {
                DriverUnlockGuard unlockForWait(this);
                waitSt = waitForLabViewStandby();
            }
            if (waitSt != asynSuccess) {
                DEBUG(0, "Timed out waiting for LabVIEW STANDBY before writing " << reasonName);
                setStringParam(ADStatusMessage, "Timed out waiting for LabVIEW STANDBY");
                setIntegerParam(ADStatus, ADStatusError);
                callParamCallbacks();
                return asynError;
            }
        }
    }

    // Handle writes to specific parameters which require special processing beyond just
    // setting the corresponding EAVariable and sending the new value to LabVIEW.
    DEBUG(3, "writeFloat64 called for parameter: " << varIndex << " value: " << value);

    if (varIndex == ADAcquireTime){
        // Calculate ms exposure time in milliseconds.
        int msexp = (int)(value * 1000.0);
        // Skip the SET if LabVIEW already holds this value (e.g. autosave restoring the
        // same exposure time on IOC boot) - a redundant push can make LabVIEW abort a
        // still-running acquisition even though nothing actually changed.
        if (getEAParam("frames")->getIntValue() != msexp) {
            setEAParam("frames", msexp);
            std::vector<EAVariable*> v;
            v.push_back(getEAParam("frames"));
            std::string jsonOut(jg->put(v));
            snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }
    }

    if (varIndex == CentreKE){
        // LabVIEW correctly recomputes startKe/endKe when centreKe is set (in swept mode
        // it shifts the window keeping the width constant; in other modes it updates
        // start/end accordingly).  Simply send the new value and let getAll() sync
        // all interdependent swept parameters back from LabVIEW.
        setEAParam(CentreKE, value);
        setDoubleParam(CentreKE, value);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(CentreKE));
        std::string jsonOut(jg->put(v));
        snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
        status = asynWriteRead(cmd, EA_MAX_STRING);
        if (!status) {
            getAll();
            setEnergyScales();
        }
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
            this->setMBSValue(StepSize, step_size);
            epicsThreadSleep(0.1);
        }
        status = this->setMBSValue(StartKE, start_ke);
        // Sync all interdependent swept params from LabVIEW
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
            this->setMBSValue(StepSize, step_size);
            epicsThreadSleep(0.1);
        }
        status = this->setMBSValue(EndKE, end_ke);
        // Sync all interdependent swept params from LabVIEW
        getAll();
    }

    else if (varIndex == StepSize){
        // Confirmed (2026-12-03): LabVIEW coerces any lower value back up to 0.000761 and
        // has no real upper limit, so only the lower bound is enforced here - see
        // createEAParams() for the full rationale.
        if (value < getEAParam(StepSize)->getDoubleMin()) {
            std::ostringstream oss;
            oss << "ERROR: stepSize value " << value << " is below the minimum of "
                << getEAParam(StepSize)->getDoubleMin();
            setStringParam(ADStatusMessage, oss.str().c_str());
            setIntegerParam(ADStatus, ADStatusError);
            callParamCallbacks();
            return asynError;
        }

        double start_ke = 0.0;
        double end_ke = 0.0;
        getDoubleParam(StartKE, &start_ke);
        getDoubleParam(EndKE, &end_ke);

        double step_size = value;
        // Clamp step size to ensure no more than MAX_NO_OF_STEPS steps
        double no_of_steps = (end_ke - start_ke) / step_size;
        if (no_of_steps > MAX_NO_OF_STEPS){
            step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;
        }

        setEAParam(varIndex, step_size);

        std::vector<EAVariable*> v;
        v.push_back(getEAParam(varIndex));
        std::string jsonOut(jg->put(v));
        snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
        status = asynWriteRead(cmd, EA_MAX_STRING);
        if (!status) {
            // Let LabVIEW recompute all interdependent swept params, then sync back
            getAll();
        }
    }

    // For parameters which are mapped to EAVariables but don't require any special handling,
    // set the new value in the EAVariable and send it to LabVIEW.
    else if (!setEAParam(varIndex, value)) {
        setDoubleParam(varIndex, value);

        if (ADMBSAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));

            snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
            status = asynWriteRead(cmd, EA_MAX_STRING);
        }
        if (!status){
            DEBUG(3, "Updating status due to double type parameter change");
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

    callParamCallbacks();
    DEBUG(3, "writeFloat64 completed for parameter " << reasonName);

    return status;
}


asynStatus ADMBSAnalyser::writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual)
{
    DEBUG(5, "ADMBSAnalyser::writeOctet(asynUser, const char*, size_t, size_t) has been called.");

    if (!ADMBSAnalyserParamsInstantiated_) {
        DEBUG(1, "Parameters not yet instantiated, only allowing writes to the connect parameter to enable reconnection.");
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
        if (ADMBSAnalyserParamsInstantiated_) {
            std::vector<EAVariable*> v;
            v.push_back(getEAParam(varIndex));
            std::string jsonOut(jg->put(v));
            snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());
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


asynStatus ADMBSAnalyser::readEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements, size_t *nIn)
{
    DEBUG(5, "ADMBSAnalyser::readEnum(asynUser, char[], int[], int[], size_t, size_t*) has been called.");

    asynStatus status = asynSuccess;

    int varIndex = pasynUser->reason;
    const char  *reasonName = "unknownReason";
    getParamName(0, varIndex, &reasonName);
    DEBUG(3, "Trying to write new value to Enum parameter named: " << reasonName);

    // For string-backed enum parameters, get allowed values from the corresponding list parameter
    int listParamIndex = enumListParamIndex(varIndex);

    std::vector<std::string> allowed_values;
    if (listParamIndex != -1) {
        std::string listStr;
        getStringParam(listParamIndex, listStr);
        allowed_values = splitCommaList(listStr);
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


/** Set a new value to four random EA parameters. */
std::string ADMBSAnalyser::makePutRandoms()
{
    DEBUG(5, "ADMBSAnalyser::makePutRandoms() has been called.");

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
std::string ADMBSAnalyser::makeGetRandoms()
{
    DEBUG(5, "ADMBSAnalyser::makeGetRandoms() has been called.");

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


/** Set a new value to an MBS parameter. */
asynStatus ADMBSAnalyser::setMBSValue(int param, double value)
/**
 * Push a single EA parameter's new value to LabVIEW outside the normal writeFloat64() path
 * (used by StartKE/EndKE's interdependent-recompute handling, which needs to set StepSize
 * from inside another parameter's write handler).
 */
{
    DEBUG(5, "ADMBSAnalyser::setMBSValue() has been called.");

    asynStatus status = asynSuccess;

    // First set the MBS Parameter value
    setEAParam(param, value);

    // Setup the JSON message and send it
    char cmd[EA_MAX_STRING];
    std::vector<EAVariable*> v;
    v.push_back(getEAParam(param));
    std::string jsonOut(jg->put(v));    
    snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str());

    DEBUG(3, "Setting MBS parameter " << param << " to value " << value);
    status = asynWriteRead(cmd, EA_MAX_STRING);

    return status;
}


/*########################################################################################
IOC shell command registration for ADMBSAnalyserConfig
ADMBSAnalyserMain.cpp main() → iocsh → ADMBSAnalyserConfig() → ADMBSAnalyser() constructor
########################################################################################*/

/** Configuration command, called directly or from iocsh */
extern "C" int ADMBSAnalyserConfig(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort, 
                                 int maxBuffers, int maxMemory, int priority, int stackSize, int debugLevel)
{
    new ADMBSAnalyser(portName, driverPort, driverDataPort, driverLiveDataPort,
                    (maxBuffers < 0) ? 0 : maxBuffers,
                    (maxMemory < 0) ? 0 : maxMemory,
                    priority, stackSize,
					debugLevel);
    return(asynSuccess);
}

/** Code for iocsh registration */
static const iocshArg ADMBSAnalyserConfigArg0 = {"Port name", iocshArgString};
static const iocshArg ADMBSAnalyserConfigArg1 = {"Driver Port name", iocshArgString};
static const iocshArg ADMBSAnalyserConfigArg2 = {"Driver Data Port name", iocshArgString};
static const iocshArg ADMBSAnalyserConfigArg3 = {"Driver Live Data Port name", iocshArgString};
static const iocshArg ADMBSAnalyserConfigArg4 = {"maxBuffers", iocshArgInt};
static const iocshArg ADMBSAnalyserConfigArg5 = {"maxMemory", iocshArgInt};
static const iocshArg ADMBSAnalyserConfigArg6 = {"priority", iocshArgInt};
static const iocshArg ADMBSAnalyserConfigArg7 = {"stackSize", iocshArgInt};
static const iocshArg ADMBSAnalyserConfigArg8 = {"debug", iocshArgInt};
static const iocshArg * const ADMBSAnalyserConfigArgs[] =  {&ADMBSAnalyserConfigArg0,
                                                          &ADMBSAnalyserConfigArg1,
                                                          &ADMBSAnalyserConfigArg2,
                                                          &ADMBSAnalyserConfigArg3,
                                                          &ADMBSAnalyserConfigArg4,
                                                          &ADMBSAnalyserConfigArg5,
                                                          &ADMBSAnalyserConfigArg6,
                                                          &ADMBSAnalyserConfigArg7,
                                                          &ADMBSAnalyserConfigArg8,
														  };

static const iocshFuncDef configADMBSAnalyser = {"ADMBSAnalyserConfig", 9, ADMBSAnalyserConfigArgs};

static void configADMBSAnalyserCallFunc(const iocshArgBuf *args)
{
	ADMBSAnalyserConfig(args[0].sval, args[1].sval, args[2].sval, args[3].sval,
					args[4].ival, args[5].ival, args[6].ival, args[7].ival, args[8].ival);
}

/** Toggle structured (key=value) logging at runtime, callable from iocsh: e.g.
 * "ADMBSAnalyserSetStructuredLogging(1)". See the DEBUG_KV() comment in ADMBSAnalyser.h. */
extern "C" int ADMBSAnalyserSetStructuredLogging(int enabled)
{
    set_structured_logging(enabled != 0);
    return asynSuccess;
}

static const iocshArg structuredLoggingArg0 = {"enabled (0 or 1)", iocshArgInt};
static const iocshArg * const structuredLoggingArgs[] = {&structuredLoggingArg0};
static const iocshFuncDef structuredLoggingFuncDef = {"ADMBSAnalyserSetStructuredLogging", 1, structuredLoggingArgs};

static void structuredLoggingCallFunc(const iocshArgBuf *args)
{
    ADMBSAnalyserSetStructuredLogging(args[0].ival);
}

static void ADMBSAnalyserRegister(void)
{
    iocshRegister(&configADMBSAnalyser, configADMBSAnalyserCallFunc);
    iocshRegister(&structuredLoggingFuncDef, structuredLoggingCallFunc);
}

extern "C" {
    epicsExportRegistrar(ADMBSAnalyserRegister);
}