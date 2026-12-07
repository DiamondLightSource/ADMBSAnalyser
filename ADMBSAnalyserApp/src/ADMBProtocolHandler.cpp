// ADMBProtocolHandler.cpp
//
// Protocol and communication member functions of ADMBAnalyser, grouped in a
// separate translation unit for readability. The class declaration remains in
// ADMBAnalyser.h; no new class is introduced here.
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
#include "ADMBAnalyser.h"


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


asynStatus ADMBAnalyser::asynWriteRead(const char *command, int returnBufferSize)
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
        if (jg->cmd == GET) {
            DEBUG(1, "Message sent to Labview: " << sendString);
        }

        status = pasynOctetSyncIO->writeRead(portUser_ ,
            sendString, strlen(sendString),
            replyArray, returnBufferSize,
            WRITEREAD_TIMEOUT * 16.0,
            &nwrite, &nread, &eomReason );
        replyArray[nread]='\0';

        if (jg->cmd == GET) {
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
    std::vector<char> replyArray(RETURN_BUFFER_DATA, 0);

    while (nread != 0){
        pasynOctetSyncIO->read(portDataUser_ ,replyArray.data(), RETURN_BUFFER_DATA, 0, &nread, &eomReason);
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
    std::vector<char> replyArray(RETURN_BUFFER_DATA, 0);

    while (nread != 0){
        pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray.data(), RETURN_BUFFER_DATA, 0, &nread, &eomReason);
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
    int repliedIndex = -999;    // to highlight absence of reading or reading error
    int acq_state = 0;
    int active_scan = 0;
    int acquiring = 0;

    // Only proceed if we are connected.
    int connected;
    getIntegerParam(ADMBAnalyserDataConnected_, &connected);
    if (connected == 1) {
        DEBUG(5, "AsynDataStatsWriteRead...");
        this->unlock();

        double timeout = 0.1;
        std::vector<char> replyArray(RETURN_BUFFER_DATA, 0);
        status = pasynOctetSyncIO->read(portDataUser_, replyArray.data(), header_bytes, timeout, &nread, &eomReason);

        // Read current data acquisition parameters from header.
        if (nread == header_bytes) {
            int *iptr = (int *)replyArray.data();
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
        else if (nread > 0) {
            DEBUG(0, "Unable to read full image header (" << header_bytes << " bytes), only read: " << nread << " bytes");
            getIntegerParam(ADAcquire, &acquiring);
            if (!acquiring) {
                DEBUG(0, "Acquisition aborted, no data available.");
            }
            status = asynError;
        }
        else {
            // status is asynTimeout (normal read timeout: no frame ready yet) or
            // asynError (connection failure). Preserve the distinction so the caller
            // can decide whether to keep polling or abort.
            if (status == asynTimeout) {
                DEBUG(4, "Data port read timed out (no frame header available yet).");
            } else {
                DEBUG(0, "Reading not available: 0 bytes returned.");
            }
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
    int repliedIndex = -999; // to highlight absence of reading or reading error
    int acquiring = 0;

    // Only proceed if we are connected.
    int connected;
    getIntegerParam(ADMBAnalyserDataConnected_, &connected);
    if (connected == 1) {
        this->unlock();

        double timeout = 0.1;
        std::vector<char> replyArray(RETURN_BUFFER_DATA, 0);
        status = pasynOctetSyncIO->read(portDataUser_, replyArray.data(), header_bytes, timeout, &nread, &eomReason);

        if (nread == header_bytes) {

            int *iptr = (int *)replyArray.data();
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
            if (header_marker == 0xF0F0) {
                pasynOctetSyncIO->read(portDataUser_, replyArray.data(), data_msg_length, WRITEREAD_TIMEOUT, &nread, &eomReason);
                DEBUG(4, "Image32Main bytes read (single scan image): " << nread);
                t_Image = t_ImageMain32;

                // We only need to push the frame if it is valid, we do not want to push
                // swept mode frames that are not part of the acquisition (i.e. idx<0)
                // or fixed mode frames which haven't been updated (i.e. same index as previous)
                if (repliedIndex >= 0) {
                    this->lock();
                    dataCallback(replyArray.data(), img_width, img_height, 2);
                    this->unlock();
                }

                pasynOctetSyncIO->read(portDataUser_, replyArray.data(), data_msg_length_2, WRITEREAD_TIMEOUT, &nread, &eomReason);
                DEBUG(4, "ImageBuff/Image32 bytes read (accumulated scans image): " << nread);
                t_Image = t_ImageBuff;
                // We only need to push the frame if it is valid, we do not want to push
                // swept mode frames that are not part of the acquisition (i.e. idx<0)
                // or fixed mode frames which haven't been updated (i.e. same index as previous)
                if (repliedIndex >= 0) {
                    this->lock();
                    dataCallback(replyArray.data(), img_width_2, img_height_2, 0);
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
        else if (nread > 0) {
            DEBUG(0, "Unable to read full image header (" << header_bytes << " bytes), only read: " << nread << " bytes");
            getIntegerParam(ADAcquire, &acquiring);
            if (!acquiring) {
                DEBUG(0, "Acquisition aborted, no data available.");
            }
            status = asynError;
        }
        else {
            // nread == 0: preserve the status returned by the read call so the
            // caller can distinguish a normal timeout (no frame ready yet, keep
            // polling) from a genuine connection error.
            if (status == asynTimeout) {
                DEBUG(4, "Data port read timed out (no frame available yet).");
            } else {
                DEBUG(0, "Reading not available: 0 bytes returned.");
                status = asynError;
            }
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
    std::vector<char> replyArray(RETURN_BUFFER_DATA, 0);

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
        pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray.data(), header_bytes, WRITEREAD_TIMEOUT, &nread, &eomReason);
        epicsMutexUnlock(liveMutex_);

        delta_ts = (ts.secPastEpoch + ts.nsec / 1e9) - init_ts;
        DEBUG(4, "Live Data message header read completed after " << delta_ts * 1000.0 << " ms");

        if (nread == header_bytes){

            int *iptr = (int *)replyArray.data();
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
                pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray.data(), data_msg_length, 5.0*WRITEREAD_TIMEOUT, &nread, &eomReason);
                epicsMutexUnlock(liveMutex_);
            
                epicsTimeGetCurrent(&ts);
                delta_ts = (ts.secPastEpoch + ts.nsec / 1e9) - init_ts;
                DEBUG(4, "Live Data message read completed after " << delta_ts << " seconds");
                DEBUG(4, "Live Data message read " << nread << " bytes");

                liveDataCallback(replyArray.data(), img_width, img_height);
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
