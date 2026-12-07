#ifndef ADMBS_PROTOCOL_HANDLER_H
#define ADMBS_PROTOCOL_HANDLER_H

// This file (together with ADMBSProtocolHandler.cpp) groups the protocol and
// communication member functions of ADMBSAnalyser into a dedicated translation
// unit:
//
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
//
// ADMBSAnalyser.h is included in the .cpp; no additional header is needed here.

#endif // ADMBS_PROTOCOL_HANDLER_H
