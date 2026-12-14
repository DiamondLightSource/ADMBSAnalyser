// ADMBSProtocolHandler.cpp
//
// Protocol and communication member functions of ADMBSAnalyser, grouped in a
// separate translation unit for readability. The class declaration remains in
// ADMBSAnalyser.h; no new class is introduced here.
//
// Methods contained:
//   asynPortConnect()        - connect to an asyn port
//   asynPortDisconnect()     - disconnect from an asyn port
//   asynWriteRead()          - JSON command write/read on the control channel
//   tryWriteReadCommand()    - parse and dispatch a JSON reply
//   doJsonCommand()          - execute the decoded JSON command
//   flushData()              - drain the data channel
//   flushLiveData()          - drain the live-data channel
//   asynDataStatsWriteRead() - read acquisition status header from data port
//   asynDataWriteRead()      - read a full image frame from the data port
//   asynLiveDataRead()       - read a live-preview frame from the live port

#include <iostream>
#include <vector>
#include <string>
#include <arpa/inet.h>
#include <epicsThread.h>
#include <epicsTime.h>
#include "ADMBSAnalyser.h"
#include "FrameProtocol.h"


asynStatus ADMBSAnalyser::asynPortConnect(const char *port, int addr, asynUser **ppasynUser, const char *inputEos, const char *outputEos)
/**
 * Low-level asyn port connect helper shared by connect()/connectData()/connectLiveData():
 * opens the port and sets its input/output end-of-string terminators.
 */
{
    DEBUG(5, "ADMBSAnalyser::asynPortConnect(const char*, int, asynUser**, const char*, const char*) has been called.");

    int status;
    status = pasynOctetSyncIO->connect(port, addr, ppasynUser, NULL);
    if (status) { return asynError; }

    status = pasynOctetSyncIO->setInputEos(*ppasynUser, inputEos, strlen(inputEos));
    status |= pasynOctetSyncIO->setOutputEos(*ppasynUser, outputEos, strlen(outputEos));

    // Record that we are connected
    if (addr == 0) { setIntegerParam(ADMBSAnalyserConnected_, 1); }

    return (asynStatus)status;
}


asynStatus ADMBSAnalyser::asynPortDisconnect(asynUser *pasynUser)
/**
 * Low-level asyn port disconnect helper; counterpart to asynPortConnect().
 */
{
    DEBUG(5, "ADMBSAnalyser::asynPortDisconnect(asynUser*) has been called.");

    asynStatus status = asynSuccess;

    status = pasynOctetSyncIO->disconnect(pasynUser);
    if (status) {
        DEBUG(0, "Asyn port disconnection failed.");
    }
    // Record that we are not connected
    setIntegerParam(ADMBSAnalyserConnected_, 0);

    return status;
}


asynStatus ADMBSAnalyser::asynWriteRead(const char *command, int returnBufferSize)
{
    DEBUG(5, "ADMBSAnalyser::asynWriteRead(const char*, int) has been called.");

    // Only proceed if we are connected and the transport is available.
    int connected;
    getIntegerParam(ADMBSAnalyserConnected_, &connected);
    if (connected != 1) {
        return asynSuccess;
    }

    EpicsMutexGuard guard(controlMutex_);
    if (controlTransport_ == nullptr) {
        return asynSuccess;
    }
    DEBUG(5, "AsynWriteRead...");

    controlTransport_->flush();

    if (jg->cmd == GET) {
        DEBUG(3, "Message sent to Labview: " << command);
    }

    std::vector<char> replyArray(returnBufferSize, 0);
    size_t nwrite = 0, nread = 0;
    double controlTimeout = WRITEREAD_TIMEOUT * 16.0;
    getDoubleParam(ADMBSAnalyserControlTimeout_, &controlTimeout);
    TransportStatus ts = controlTransport_->writeRead(
        command, strlen(command),
        replyArray.data(), returnBufferSize,
        controlTimeout,
        &nwrite, &nread);
    // nread == returnBufferSize means the reply filled the buffer exactly; guard against
    // writing the null terminator one byte past the end of replyArray in that case.
    if (nread < replyArray.size()) {
        replyArray[nread] = '\0';
    } else {
        replyArray.back() = '\0';
    }

    if (jg->cmd == GET) {
        DEBUG(3, "Response received from Labview: " << replyArray.data());
    }

    int status = (int)ts;  // TransportSuccess == asynSuccess == 0
    status |= tryWriteReadCommand(*jg, replyArray.data());
    if (jg->rpnse != OK) {
        return asynError;
    }
    return (asynStatus)status;
}


asynStatus ADMBSAnalyser::tryWriteReadCommand(JsonGenerator &jg, char replyArray[EA_MAX_STRING])
/**
 * Parse a raw JSON reply and dispatch it via doJsonCommand(), rejecting replies whose index
 * doesn't match the command just sent (stale/out-of-order reply protection).
 */
{
    DEBUG(5, "ADMBSAnalyser::tryWriteReadCommand(JsonGenerator, char[]) has been called.");

    if (jg.parseResponse(replyArray)) {
        DEBUG(0, "ERROR parsing json");
        return asynError;
    }

    // A reply id of 0 is a legitimate value, not just the "no reply yet" default, so
    // it must not be exempted from the out-of-order check on every single reply --
    // only on the very first one, before any sequence has been established.
    bool firstReply = !firstReplySeen_;
    firstReplySeen_ = true;

    if ((jg.currentReplyIndex() != jg.currentCommandIndex()) && !firstReply) {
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


asynStatus ADMBSAnalyser::doJsonCommand(JsonGenerator &jg)
/**
 * Act on a successfully-parsed JSON reply: log ACTION replies, or import GET/SET replies'
 * returned variables into EPICS parameters via updateParameters().
 */
{
    DEBUG(5, "ADMBSAnalyser::doJsonCommand(JsonGenerator) has been called.");

    asynStatus status = asynSuccess;

    if(jg.cmd == ACTION) {
        switch (jg.act) {
            case START: DEBUG(2, "ACTION: START");break;
            case END: DEBUG(2, "ACTION: END");break;
            case GET_IMG: DEBUG(2, "ACTION: GET_IMG");break;
            case DETECTOR_OFF: DEBUG(2, "ACTION: DETECTOR_OFF");break;
            case LIVE_DATA: DEBUG(2, "ACTION: LIVE_DATA");break;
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


asynStatus ADMBSAnalyser::flushData()
/**
 * Drain and discard any bytes currently buffered on the data channel, used to resync after
 * a corrupt/unexpected frame header or before a fresh acquisition's first poll.
 */
{
    DEBUG(5, "ADMBSAnalyser::flushData() has been called.");

    EpicsMutexGuard guard(dataMutex_);
    if (!dataTransport_) return asynSuccess;

    size_t nread = 1;
    std::vector<char> buf(RETURN_BUFFER_DATA, 0);
    while (nread != 0) {
        dataTransport_->read(buf.data(), RETURN_BUFFER_DATA, 0, &nread);
        if (nread > 0) {
            DEBUG(2, "Data channel flushed " << nread << " bytes");
            epicsThreadSleep(0.01);
        }
    }

    return asynSuccess;
}


asynStatus ADMBSAnalyser::flushLiveData()
/**
 * Drain and discard any bytes currently buffered on the live-preview channel; see flushData()
 * for the data-channel equivalent and the reasons a resync is needed.
 */
{
    DEBUG(5, "ADMBSAnalyser::flushLiveData() has been called.");

    EpicsMutexGuard guard(liveMutex_);
    if (!liveDataTransport_) return asynSuccess;

    size_t nread = 1;
    std::vector<char> buf(RETURN_BUFFER_DATA, 0);
    while (nread != 0) {
        liveDataTransport_->read(buf.data(), RETURN_BUFFER_DATA, 0, &nread);
        if (nread > 0) {
            DEBUG(2, "Live image channel flushed " << nread << " bytes");
            epicsThreadSleep(0.01);
        }
    }

    return asynSuccess;
}


asynStatus ADMBSAnalyser::asynDataStatsWriteRead(int *receivedStatus, int *receivedIndex, int *receivedActScan)
{
    DEBUG(5, "ADMBSAnalyser::asynDataStatsWriteRead(int*, int*, int*) has been called.");

    *receivedIndex  = -999;
    *receivedStatus = 0;
    *receivedActScan = 0;

    int connected;
    getIntegerParam(ADMBSAnalyserDataConnected_, &connected);
    if (connected != 1) {
        DEBUG(1, "Not connected to analyser; no frame currently available.");
        return asynError;
    }

    // Release the EPICS port lock before taking dataMutex_: connect()/connectData()/
    // disconnect() may be entered with the port lock already held (e.g. a CONNECT
    // parameter write) and then acquire dataMutex_ themselves, so this thread must never
    // hold both locks at once -- doing so here (port lock, then dataMutex_, then
    // re-acquiring the port lock while still holding dataMutex_) would be the reverse
    // order and can deadlock against that path. All blocking I/O happens here, outside
    // the EPICS lock.
    StatsFrame frame;
    {
        DriverUnlockGuard unlockForIO(this);
        EpicsMutexGuard guard(dataMutex_);
        if (dataTransport_ == nullptr) {
            DEBUG(1, "Not connected to analyser; no frame currently available.");
            return asynError;
        }
        frame = readStatsFrame(*dataTransport_, 0.1, lastAcqStatsMsgId_);
    }

    switch (frame.status) {
        case StatsFrame::OK:
            DEBUG(4, "Stats frame: index=" << frame.index
                     << " state=" << frame.acqState
                     << " activeScan=" << frame.activeScan);
            *receivedIndex  = frame.index;
            *receivedStatus = frame.acqState;
            *receivedActScan = frame.activeScan;
            setIntegerParam(ADMBSAnalyserState_, frame.acqState);
            callParamCallbacks();
            return asynSuccess;
        case StatsFrame::Timeout:
            DEBUG(4, "Data port read timed out (no frame header available yet).");
            return asynTimeout;
        case StatsFrame::InvalidMarker:
            // Unlike asynDataWriteRead()'s/asynLiveDataRead()'s InvalidMarker handling, this does
            // not call flushData() to resync the socket. This stats header is re-requested every
            // poll (ACQ_STATS_POLL_INTERVAL), so treating one bad marker as "not ready yet" rather
            // than draining the channel is deliberate-looking, but unconfirmed: if the data port
            // is genuinely desynchronised at the byte level, every subsequent poll would also see
            // a garbled marker here with no recovery path. Flagged, not changed.
            DEBUG(0, "Invalid header marker in stats frame (expected 0xF0F0), treating as not ready.");
            return asynTimeout;
        default:
            DEBUG(0, "Partial read on data port stats frame.");
            return asynError;
    }
}


asynStatus ADMBSAnalyser::asynDataWriteRead(int /*requestedIndex*/, int *receivedIndex)
{
    DEBUG(5, "ADMBSAnalyser::asynDataWriteRead(int, int*) has been called.");

    *receivedIndex = -999;

    int connected;
    getIntegerParam(ADMBSAnalyserDataConnected_, &connected);
    if (connected != 1) {
        DEBUG(1, "Not connected to analyser; no frame currently available.");
        return asynError;
    }

    // Release the EPICS port lock before taking dataMutex_ -- see the matching comment
    // in asynDataStatsWriteRead() for why this thread must never hold both locks at
    // once. All blocking I/O happens inside readDataFrame, outside the EPICS lock.
    DataFrame frame;
    {
        DriverUnlockGuard unlockForIO(this);
        EpicsMutexGuard guard(dataMutex_);
        if (dataTransport_ == nullptr) {
            DEBUG(1, "Not connected to analyser; no frame currently available.");
            return asynError;
        }
        frame = readDataFrame(*dataTransport_, 0.1, 1.5, 0.15, 20, lastImgMsgId_);
    }

    if (frame.status == DataFrame::Timeout) {
        DEBUG(4, "Data port read timed out (no frame available yet).");
        return asynTimeout;
    }
    if (frame.status == DataFrame::InvalidMarker) {
        DEBUG(0, "Corruption in data messages: incorrect header marker (expected 0xF0F0).");
        this->flushData();
        return asynError;
    }
    if (frame.status == DataFrame::InvalidBodyLength) {
        // The length field itself is corrupt/untrustworthy, so there is no way to know
        // how many bytes to drain to resynchronise -- same recovery as InvalidMarker.
        DEBUG(0, "Corruption in data messages: invalid body length in frame header.");
        this->flushData();
        return asynError;
    }
    if (frame.status != DataFrame::OK) {
        int acquiring = 0;
        getIntegerParam(ADAcquire, &acquiring);
        if (!acquiring) { DEBUG(1, "Acquisition aborted, no data available."); }
        DEBUG(0, "Data frame read failed (status=" << (int)frame.status << ").");
        return asynError;
    }

    *receivedIndex = frame.index;

    DEBUG(4, "Frame: index=" << frame.index
             << " state=" << frame.acqState
             << " w1=" << frame.width1 << " h1=" << frame.height1
             << " w2=" << frame.width2 << " h2=" << frame.height2
             << " completedScans=" << frame.completedScans);

    // CompletedScans_RBV is not taken from this image header's scan field. Image frames are
    // only read for some of the indices LabVIEW reports, whereas the GET_ACQ_STATS header
    // carries the same field on every poll, so the PV is driven from the stats path instead
    // (see processNewIndex() and handleUnchangedIndexConditions()). The value is logged above
    // at level 4 for comparison.

    // Push Image32Main (single-scan image) if valid.
    t_Image = t_ImageMain32;
    if (frame.index >= 0 && frame.width1 > 0 && frame.height1 > 0 && frame.acqState != 2) {
        dataCallback(frame.pixels1.data(), frame.width1, frame.height1, 2);
    } else if (frame.index >= 0 && (frame.width1 <= 0 || frame.height1 <= 0 || frame.acqState == 2)) {
        DEBUG(2, "Skipping Image32Main: index=" << frame.index
                 << " w=" << frame.width1 << " h=" << frame.height1
                 << " state=" << frame.acqState);
    }

    // Push ImageBuff (accumulated image) if valid.
    t_Image = t_ImageBuff;
    if (frame.index >= 0 && frame.width2 > 0 && frame.height2 > 0 && frame.acqState != 2) {
        dataCallback(frame.pixels2.data(), frame.width2, frame.height2, 0);
        int arrayCounter;
        getIntegerParam(NDArrayCounter, &arrayCounter);
        setIntegerParam(NDArrayCounter, arrayCounter + 1);
        callParamCallbacks();
    } else if (frame.index >= 0 && (frame.width2 <= 0 || frame.height2 <= 0 || frame.acqState == 2)) {
        DEBUG(2, "Skipping ImageBuff: index=" << frame.index
                 << " w=" << frame.width2 << " h=" << frame.height2
                 << " state=" << frame.acqState);
    }

    return asynSuccess;
}


asynStatus ADMBSAnalyser::asynLiveDataRead()
{
    DEBUG(5, "ADMBSAnalyser::asynLiveDataRead() has been called.");

    int connected;
    {
        DriverLockGuard driverLock(this);
        getIntegerParam(ADMBSAnalyserLiveDataConnected_, &connected);
    }

    if (connected != 1) {
        DEBUG(1, "Not connected to live-data port; no frame currently available.");
        return asynError;
    }

    // Hold the live-data mutex across the null-check and the entire frame read
    // (header + body) so a concurrent reconnect can never swap/delete the transport
    // between the check and its use.
    LiveFrame frame;
    {
        EpicsMutexGuard guard(liveMutex_);
        if (liveDataTransport_ == nullptr) {
            DEBUG(1, "Not connected to live-data port; no frame currently available.");
            return asynError;
        }
        frame = readLiveFrame(*liveDataTransport_);
    }

    switch (frame.status) {
        case LiveFrame::OK:
            DEBUG(4, "Live frame: index=" << frame.index
                     << " w=" << frame.width << " h=" << frame.height
                     << " pixels=" << frame.pixels.size());
            liveDataCallback(frame.pixels.data(), frame.width, frame.height);
            return asynSuccess;
        case LiveFrame::Timeout:
            return asynTimeout;
        case LiveFrame::InvalidMarker:
            DEBUG(0, "Corruption in live data messages: incorrect header marker (expected 0xF0F0).");
            {
                DriverLockGuard driverLock(this);
                getIntegerParam(ADMBSAnalyserLiveDataConnected_, &connected);
            }
            if (connected) { this->flushLiveData(); }
            return asynError;
        case LiveFrame::InvalidBodyLength:
            // Length field itself is corrupt/untrustworthy -- same recovery as InvalidMarker.
            DEBUG(0, "Corruption in live data messages: invalid body length in frame header.");
            {
                DriverLockGuard driverLock(this);
                getIntegerParam(ADMBSAnalyserLiveDataConnected_, &connected);
            }
            if (connected) { this->flushLiveData(); }
            return asynError;
        default:
            DEBUG(0, "Unable to read live data frame.");
            return asynError;
    }
}
