// ADMBConnectionManager.cpp
//
// Connection management member functions of ADMBAnalyser, grouped in a
// separate translation unit for readability. The class declaration remains in
// ADMBAnalyser.h; no new class is introduced here.
//
// Methods contained:
//   hardcodeDefaults()  - send hardcoded initial parameter values to LabVIEW
//   makeConnection()    - establish control, data and live-data channel connections
//   connect()           - connect the control (JSON command) asyn port
//   connectData()       - connect the image data asyn port
//   connectLiveData()   - connect the live-preview data asyn port
//   disconnect()        - close all three asyn port connections
//   getAll()            - request all EA parameters via JSON ("*" GET)
//   readStatus()        - heartbeat: poll parameters and disconnect on failure

#include <iostream>
#include <string>
#include <vector>
#include <unistd.h>
#include <epicsMutex.h>
#include "asynCommonSyncIO.h"
#include "ADMBAnalyser.h"


asynStatus ADMBAnalyser::hardcodeDefaults()
/**
 * Send hardcoded initial parameter values to LabVIEW. Called on the first
 * connection to ensure the Analyser is in a known state.
*/
{
    DEBUG(3, "ADMBAnalyser::hardcodeDefaults() has been called.");

    int status = asynSuccess;
    std::vector<EAVariable*> v;

    int dither_steps = 18;
    float centre_KE = 200.0;

    //  Set the number of dither steps (mode must be set to dither first).
    DEBUG(0, "Setting default number of dither steps to " << dither_steps);
    setEAParam(AcqMode, "Dither");
    v.clear();
    v.push_back(getEAParam(AcqMode));
    std::string jsonOutDM(jg->put(v));
    status |= asynWriteRead(jsonOutDM.c_str(), EA_MAX_STRING);

    setEAParam(DithSteps, dither_steps);
    v.clear();
    v.push_back(getEAParam(DithSteps));
    std::string jsonOutDS(jg->put(v));
    status |= asynWriteRead(jsonOutDS.c_str(), EA_MAX_STRING);

    setEAParam(AcqMode, "Fixed");
    v.clear();
    v.push_back(getEAParam(AcqMode));
    std::string jsonOutFM(jg->put(v));
    status |= asynWriteRead(jsonOutFM.c_str(), EA_MAX_STRING);

    // Verify that LabVIEW accepted the mode change back to Fixed.
    // LabVIEW sometimes silently rejects this SET (returning "Dither" in its
    // response), which causes updateParameters() to overwrite the local param
    // back to Dither.  Retry up to 3 times with a short delay.
    for (int retry = 0; retry < 3; ++retry) {
        std::string currentMode = getEAParam(AcqMode)->getStringValue();
        if (currentMode == "Fixed") {
            break;
        }
        DEBUG(0, "acqMode is '" << currentMode << "' after SET Fixed (retry " << (retry + 1) << "/3), resending...");
        setEAParam(AcqMode, "Fixed");
        v.clear();
        v.push_back(getEAParam(AcqMode));
        std::string jsonOutFMRetry(jg->put(v));
        status |= asynWriteRead(jsonOutFMRetry.c_str(), EA_MAX_STRING);
    }
    if (getEAParam(AcqMode)->getStringValue() != "Fixed") {
        DEBUG(0, "WARNING: failed to restore acqMode to Fixed after hardcodeDefaults()");
        status |= asynError;
    }

    // Set the centre kinetic energy.
    DEBUG(0, "Setting default centre kinetic energy to " << centre_KE);
    setEAParam(CentreKE, centre_KE);
    v.clear();
    v.push_back(getEAParam(CentreKE));
    std::string jsonOutKE(jg->put(v));
    status |= asynWriteRead(jsonOutKE.c_str(), EA_MAX_STRING);

    // Re-sync all LabVIEW-derived parameters (totSteps, firstEnergy, etc.)
    // that are recalculated by LabVIEW when acqMode or centreKe change.
    // Without this, stale values persist until the next heartbeat getAll().
    status |= getAll();

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::makeConnection()
/**
 * Establish connection to the analyser. This includes connecting to the control,
 * data, and live-data channels. If this is the first connection, it also
 * initializes parameters and sets default values.
 */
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

                // Hardcode a few analyser default values, now that the parameter
                // lists (AcqModeList, LMList, PEList) have been populated from LabVIEW.
                status |= hardcodeDefaults();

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
/**
 * Establish connection to the control channel of the analyser.
 * This includes connecting to the low-level port and ensuring the
 * LabVIEW application hasn't closed the connection due to inactivity.
 */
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
/**
 * Establish connection to the data channel of the analyser.
 * This includes connecting to the low-level port and ensuring the
 * LabVIEW application hasn't closed the connection due to inactivity.
 */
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
/**
 * Establish connection to the live-data channel of the analyser.
 * This includes connecting to the low-level port and ensuring the
 * LabVIEW application hasn't closed the connection due to inactivity.
 */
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
/**
 * Disconnect from the analyser. This includes disconnecting from the control,
 * data, and live-data channels. It also updates the connection status parameters.
 */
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


asynStatus ADMBAnalyser::getAll()
/**
 * Request all EA parameters via JSON ('*' GET).
 */
{
    DEBUG(6, "ADMBAnalyser::getAll() has been called.");

    asynStatus status = asynSuccess;
    std::vector<std::string> allStr;
    allStr.push_back("*");
    std::string jsonOut(jg->get(allStr));
    status = asynWriteRead(jsonOut.c_str(), EA_MAX_STRING);
    // jg->printJson();

    return status;
}


asynStatus ADMBAnalyser::readStatus()
/**
 * Heartbeat: poll parameters and disconnect on failure.
 */
{
    DEBUG(6, "ADMBAnalyser::readStatus() has been called.");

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
