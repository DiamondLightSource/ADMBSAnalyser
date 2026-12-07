// ITransport.h
//
// Minimal transport interface for the three TCP channels used by the driver.
//
// Deliberately free of all EPICS and asyn headers so that mock
// implementations can be compiled and unit-tested without an EPICS
// installation.  The production implementation (AsynTransport) wraps
// pasynOctetSyncIO and is compiled only as part of the main EPICS library.

#ifndef ITRANSPORT_H
#define ITRANSPORT_H

#include <cstddef>

// Status codes that mirror the relevant asynStatus enum values.
// Defined here independently so ITransport (and FrameProtocol) can be
// used without including asynDriver.h.
enum TransportStatus {
    TransportSuccess  = 0,   // maps to asynSuccess
    TransportTimeout  = 1,   // maps to asynTimeout
    TransportError    = 3    // maps to asynError
};

class ITransport {
public:
    virtual ~ITransport() {}

    // Read up to maxBytes into buf.  Sets *nread to the actual byte count.
    // Returns TransportTimeout when no data arrived within the given
    // timeout (a normal "not ready yet" condition for polling loops).
    virtual TransportStatus read(char *buf, size_t maxBytes, double timeout,
                                 size_t *nread) = 0;

    // Send cmd (cmdLen bytes) and receive the reply into reply (replySize bytes).
    // Sets *nwrite and *nread to the actual byte counts.
    virtual TransportStatus writeRead(const char *cmd, size_t cmdLen,
                                      char *reply, size_t replySize,
                                      double timeout,
                                      size_t *nwrite, size_t *nread) = 0;

    // Discard all pending input.
    virtual TransportStatus flush() = 0;
};

#endif // ITRANSPORT_H
