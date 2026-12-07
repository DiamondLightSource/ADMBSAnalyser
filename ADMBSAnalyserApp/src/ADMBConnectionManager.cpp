// ADMBConnectionManager.cpp
//
// Connection management member functions of ADMBAnalyser, grouped in a
// separate translation unit for readability. The class declaration remains in
// ADMBAnalyser.h; no new class is introduced here.
//
// Methods contained:
//   makeConnection()    - establish control, data and live-data channel connections
//   connect()           - connect the control (JSON command) asyn port
//   connectData()       - connect the image data asyn port
//   connectLiveData()   - connect the live-preview data asyn port
//   disconnect()        - close all three asyn port connections
//   getAll()            - request all EA parameters via JSON ("*" GET)
//   readStatus()        - heartbeat: poll parameters and disconnect on failure

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>
#include <unistd.h>
#include <epicsMutex.h>
#include "asynCommonSyncIO.h"
#include "AsynTransport.h"
#include "ADMBAnalyser.h"



asynStatus ADMBAnalyser::makeConnection()
/**
 * Establish connection to the analyser. This includes connecting to the control,
 * data, and live-data channels. If this is the first connection, it also pulls 
 * all EA parameters from LabVIEW via JSON, initializes parameters and sets default values.
 */
{
    DEBUG(5, "ADMBAnalyser::makeConnection() has been called.");

    int status = asynSuccess;

    // Establish connection to the different asyn ports.
    status = connect();
    status |= connectData();
    status |= connectLiveData();

    if (status == asynSuccess) {

        if (firstConnect_){
            // Create a Json configuration which will regroup the current analyser parameters.
            jg.reset(new JsonGenerator());
            jg->UpdateADParamSet();
            DEBUG(2, "New Json generator instance created.");

            // Do NOT stop/detectorOff here: LabVIEW may have continued a genuine
            // acquisition unattended across an IOC crash/restart (see getLastBuffer()),
            // and forcing STOP/DET_OFF on every reconnect would destroy it. LabVIEW's
            // real state is instead reflected via getAll() below (State -> AnalyserState_RBV);
            // stopping/turning off the detector is now only triggered by an explicit user
            // action (Acquire abort, DetectorOff record, or a critical parameter write).

            firstConnect_ = false;
        }

        if (!ADMBAnalyserParamsInstantiated_){
            DEBUG(2, "First connection to analyser, initialising parameters...");

            if (!getAll()) {
                DEBUG(2, "Created " << paramMap.size() << " Electron Analyser parameters.");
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
            reconnectCount_++;
            setIntegerParam(ADMBAnalyserReconnectCount_, reconnectCount_);
            DEBUG_KV(2, "evt=reconnect count=" << reconnectCount_, "Reconnection to analyser, parameters already instantiated.");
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
    DEBUG(5, "ADMBAnalyser::connect() has been called.");

    epicsTime t0 = epicsTime::getCurrent();
    int status = 0;

    // Characterised, not fixed: neither this call nor pasynCommonSyncIO->connect() below
    // bounds the time the initial TCP connect() can take. Confirmed by reading asyn's
    // drvAsynIPPort.c: the socket connect() syscall is made directly, with no select()/poll()
    // wrapper and no non-blocking-with-timeout handling -- pasynUser->timeout (and the
    // waitConnect(0.5) calls below) only bound *subsequent* reads/writes, not this initial
    // connect. If the LabVIEW host is routable but unresponsive (as opposed to actively
    // refusing the connection), this call can block the calling thread for the OS's default
    // TCP connect timeout (commonly tens of seconds to a few minutes on Linux), not 0.5s.
    // A real fix would require either patching the vendored asyn module (out of scope for
    // this driver) or a bounded-connect wrapper (e.g. a watchdog thread) -- not attempted
    // speculatively here.
    // Connect our Asyn user to the low level port that is a parameter to this constructor
    status = asynPortConnect(driverPort_, 0, &portUser_, "\r\n", "\r\n");

    // Force reconnection to the control channel to ensure the LabVIEW application
    // hasn't closed the connection due to inactivity. Skipped on the very first
    // connect (mirrors connectData()/connectLiveData()) so an IOC restart doesn't
    // force a fresh TCP session that could make LabVIEW abort a still-running
    // acquisition it kept going while the IOC was down.
    asynUser *tmp;
    status = pasynCommonSyncIO->connect(driverPort_, 0, &tmp, NULL);
    pasynManager->waitConnect(tmp, 0.5);
    pasynManager->waitConnect(portUser_, 0.5);
    tmp->timeout = 0.5;
    portUser_->timeout = 0.5;
    if (!firstConnect_) {
        status |= pasynCommonSyncIO->disconnectDevice(tmp);
        status |= pasynCommonSyncIO->connectDevice(tmp);
    }
    // tmp was only needed to force the reconnect above; release it now rather than leaking
    // the asynUser pasynCommonSyncIO->connect() allocated for it.
    pasynCommonSyncIO->disconnect(tmp);
    // Must wait for a short while here, otherwise the LabVIEW application doesn't see the first message.
    sleep(1);

    if (status != asynSuccess){
        DEBUG_KV(0, "evt=connect port=control status=error", "Connection Failure when attempting to connect to port " << driverPort_);
        status |= setIntegerParam(ADMBAnalyserConnected_, 0);
    } else {
        int latencyMs = (int)((epicsTime::getCurrent() - t0) * 1000.0);
        DEBUG_KV(2, "evt=connect port=control status=ok latency_ms=" << latencyMs, "Connection Success, using port " << driverPort_);
        status |= setIntegerParam(ADMBAnalyserConnected_, 1);
        ITransport *newTransport = new AsynTransport(portUser_);
        {
            EpicsMutexGuard guard(controlMutex_);
            delete controlTransport_;
            controlTransport_ = newTransport;
        }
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
    DEBUG(5, "ADMBAnalyser::connectData() has been called.");

    epicsTime t0 = epicsTime::getCurrent();
    int status = asynSuccess;
    status = pasynOctetSyncIO->connect(driverDataPort_, 0, &portDataUser_, NULL);

    // Skipped on the very first connect (see the rationale in connect(), above) so an IOC
    // restart doesn't force a fresh TCP session that could make LabVIEW abort a still-running
    // acquisition. firstConnect_ is already false on every other call to this function --
    // including the reconnect startAcquisition() does just before every START -- so the
    // disconnect/reconnect dance below does run then.
    if (!firstConnect_) {
        pasynCommonSyncIO->disconnectDevice(portDataUser_);
        pasynCommonSyncIO->connectDevice(portDataUser_);
    }
    if (status != asynSuccess) {
        DEBUG_KV(0, "evt=connect port=data status=error", "Data Connection Failure when attempting to connect to port " << driverDataPort_);
        status |= setIntegerParam(ADMBAnalyserDataConnected_, 0);
    } else {
        int latencyMs = (int)((epicsTime::getCurrent() - t0) * 1000.0);
        DEBUG_KV(2, "evt=connect port=data status=ok latency_ms=" << latencyMs, "Data Connection Success, using port " << driverDataPort_);
        status |= setIntegerParam(ADMBAnalyserDataConnected_, 1);
        ITransport *newTransport = new AsynTransport(portDataUser_);
        {
            EpicsMutexGuard guard(dataMutex_);
            delete dataTransport_;
            dataTransport_ = newTransport;
        }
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
    DEBUG(5, "ADMBAnalyser::connectLiveData() has been called.");

    epicsTime t0 = epicsTime::getCurrent();
    int status = asynSuccess;
    {
        EpicsMutexGuard guard(liveMutex_);
        status = pasynOctetSyncIO->connect(driverLiveDataPort_, 0, &portLiveDataUser_, NULL);

        // Skipped on the very first connect, same rationale as connect()/connectData() above;
        // runs on every subsequent reconnect (this function is only ever called from
        // makeConnection(), unlike connectData()'s extra call from startAcquisition()).
        if (!firstConnect_){
            pasynCommonSyncIO->disconnectDevice(portLiveDataUser_);
            pasynCommonSyncIO->connectDevice(portLiveDataUser_);
        }
        if (status == asynSuccess) {
            // Swap the transport pointer while still holding liveMutex_ so a concurrent
            // asynLiveDataRead() never sees a deleted or half-updated pointer.
            ITransport *newTransport = new AsynTransport(portLiveDataUser_);
            delete liveDataTransport_;
            liveDataTransport_ = newTransport;
        }
    }

    if (status != asynSuccess){
        DEBUG_KV(0, "evt=connect port=livedata status=error", "Live Data Connection Failure when attempting to connect to port " << driverLiveDataPort_);
        status |= setIntegerParam(ADMBAnalyserLiveDataConnected_, 0);
        if (this->pArrays[1]) { this->pArrays[1]->release(); this->pArrays[1] = nullptr; }
    } else {
        int latencyMs = (int)((epicsTime::getCurrent() - t0) * 1000.0);
        DEBUG_KV(2, "evt=connect port=livedata status=ok latency_ms=" << latencyMs, "Live Data Connection Success, using port " << driverLiveDataPort_);
        status |= setIntegerParam(ADMBAnalyserLiveDataConnected_, 1);
        // Drain any frames buffered on the fresh socket and clear the stale NDArray.
        // flushLiveData() acquires liveMutex_ itself, so it must be called unlocked here.
        flushLiveData();
        if (this->pArrays[1]) { this->pArrays[1]->release(); this->pArrays[1] = nullptr; }
        DEBUG(2, "Flushed live-data socket and stale NDArray on reconnect.");
    }

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::disconnect()
/**
 * Disconnect from the analyser. This includes disconnecting from the control,
 * data, and live-data channels. It also updates the connection status parameters.
 */
{
    DEBUG(5, "ADMBAnalyser::disconnect() has been called.");

    int status = 0;
    int connected;
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (connected == 1) {
        // Delete transport objects before disconnecting their underlying ports; each
        // delete+null is guarded by its channel's mutex so a concurrent reader can never
        // dereference a deleted pointer.
        { EpicsMutexGuard guard(controlMutex_); delete controlTransport_;  controlTransport_  = nullptr; }
        { EpicsMutexGuard guard(dataMutex_);    delete dataTransport_;     dataTransport_     = nullptr; }
        { EpicsMutexGuard guard(liveMutex_);    delete liveDataTransport_; liveDataTransport_ = nullptr; }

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

        if (this->pArrays[1]) { this->pArrays[1]->release(); this->pArrays[1] = nullptr; }
        status |= setIntegerParam(ADMBAnalyserConnected_,         0);
        status |= setIntegerParam(ADMBAnalyserDataConnected_,     0);
        status |= setIntegerParam(ADMBAnalyserLiveDataConnected_, 0);
        status |= setIntegerParam(ADStatus, ADStatusError);
        status |= setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
        DEBUG_KV(1, "evt=disconnect status=" << (status == asynSuccess ? "ok" : "error"), "Disconnected from LabVIEW.");
        callParamCallbacks();
    }

    return (asynStatus)status;
}


void ADMBAnalyser::shutdown()
/**
 * epicsAtExit hook (registered in the constructor): requests that
 * ADMBAnalyserTask()/ADMBAnalyserLiveDataTask() exit their polling loops, then closes all
 * three channels so sockets are not left to be torn down by process termination alone.
 *
 * Best-effort, not a guarantee: epicsAtExit hooks run just before the process actually
 * exits, so there is no portable way from here to block until either background thread has
 * actually observed shutdownRequested_ and returned (this driver does not track joinable
 * epicsThreadIds). The short sleep below gives them a real chance to do so on a normal
 * shutdown; signalling startEventId_ unblocks ADMBAnalyserTask() immediately if it was
 * idle-waiting for an acquisition to start, rather than leaving it blocked until the
 * process is killed regardless.
 */
{
    DEBUG(2, "ADMBAnalyser::shutdown() has been called.");
    shutdownRequested_ = true;
    epicsEventSignal(startEventId_);
    epicsThreadSleep(0.2);
    disconnect();
}



asynStatus ADMBAnalyser::getAll()
/**
 * Request all EA parameters via JSON ('*' GET).
 */
{
    DEBUG(5, "ADMBAnalyser::getAll() has been called.");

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
    DEBUG(5, "ADMBAnalyser::readStatus() has been called.");

    int acquire;
    int connected;
    getIntegerParam(ADAcquire, &acquire);
    if (!acquire) {
        getIntegerParam(ADMBAnalyserConnected_, &connected);
        if (connected == 1) {
            DriverUnlockGuard unlockForIO(this);
            DEBUG(3, "Calling getAll from readStatus");
            if (!getAll()) {
                DEBUG(4, "Read status is OK");
            } else {
                DEBUG(0, "Heartbeat failed, closing connection");
                this->disconnect();
            }
        }
    }
    return asynSuccess;
}


asynStatus ADMBAnalyser::waitForLabViewStandby(int timeoutMs)
/**
 * Poll LabVIEW's 'state' parameter at 100 ms intervals until it reports
 * "STANDBY" (case-insensitive) or the timeout expires.
 *
 * Must be called WITHOUT the asynPortDriver lock held. The caller is
 * responsible for unlock() before and lock() after, matching the pattern
 * used by readStatus().
 *
 * Returns asynSuccess when STANDBY is confirmed, asynError on timeout or
 * communication failure.
 */
{
    if (timeoutMs < 0) {
        getIntegerParam(ADMBAnalyserStandbyTimeoutMs_, &timeoutMs);
    }
    DEBUG(5, "ADMBAnalyser::waitForLabViewStandby() called, timeout=" << timeoutMs << "ms");

    const double pollInterval = 0.1;  // seconds between polls
    double elapsed = 0.0;

    std::vector<std::string> stateV;
    stateV.push_back("state");

    while (elapsed * 1000.0 < timeoutMs) {
        std::string jsonGet(jg->get(stateV));
        asynStatus st = asynWriteRead(jsonGet.c_str(), EA_MAX_STRING);
        if (st != asynSuccess) {
            DEBUG(1, "waitForLabViewStandby: GET state failed");
            return st;
        }

        std::string stateVal;
        if (paramMap.count(State)) {
            stateVal = paramMap.at(State)->getStringValue();
        }

        std::string stateUpper = stateVal;
        std::transform(stateUpper.begin(), stateUpper.end(), stateUpper.begin(), ::toupper);

        if (stateUpper == "STANDBY") {
            DEBUG(2, "waitForLabViewStandby: STANDBY reached after " << (elapsed * 1000.0) << " ms");
            return asynSuccess;
        }

        DEBUG(3, "waitForLabViewStandby: state='" << stateVal << "', elapsed=" << (elapsed * 1000.0) << " ms");
        epicsThreadSleep(pollInterval);
        elapsed += pollInterval;
    }

    std::string lastState = paramMap.count(State) ? paramMap.at(State)->getStringValue() : "unknown";
    DEBUG(0, "waitForLabViewStandby: timed out after " << timeoutMs << " ms, last state='" << lastState << "'");
    return asynError;
}
