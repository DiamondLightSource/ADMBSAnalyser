// AsynTransport.cpp
//
// Production implementation of ITransport wrapping pasynOctetSyncIO.
// Thin delegation: every method converts between asynStatus and TransportStatus.

#include "AsynTransport.h"

AsynTransport::AsynTransport(asynUser *pUser) : pUser_(pUser) {}

TransportStatus AsynTransport::read(char *buf, size_t maxBytes, double timeout,
                                    size_t *nread)
{
    int eomReason = 0;
    asynStatus s = pasynOctetSyncIO->read(pUser_, buf, maxBytes, timeout,
                                          nread, &eomReason);
    return fromAsyn(s);
}

TransportStatus AsynTransport::writeRead(const char *cmd, size_t cmdLen,
                                         char *reply, size_t replySize,
                                         double timeout,
                                         size_t *nwrite, size_t *nread)
{
    int eomReason = 0;
    asynStatus s = pasynOctetSyncIO->writeRead(pUser_,
                                               cmd, cmdLen,
                                               reply, replySize,
                                               timeout,
                                               nwrite, nread, &eomReason);
    return fromAsyn(s);
}

TransportStatus AsynTransport::flush()
{
    return fromAsyn(pasynOctetSyncIO->flush(pUser_));
}

TransportStatus AsynTransport::fromAsyn(asynStatus s)
{
    switch (s) {
        case asynSuccess: return TransportSuccess;
        case asynTimeout: return TransportTimeout;
        default:          return TransportError;
    }
}
