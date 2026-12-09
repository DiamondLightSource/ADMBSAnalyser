// AsynTransport.cpp
//
// Production implementation of ITransport wrapping pasynOctetSyncIO.
// Thin delegation: every method converts between asynStatus and TransportStatus.

#include <cassert>
#include <iostream>  // the DEBUG() macro pulled in via ADMBSAnalyser.h uses std::cout
#include "AsynTransport.h"
#include "ADMBSAnalyser.h"  // DEBUG() macro only; this file is never compiled into etc/tests

AsynTransport::AsynTransport(asynUser *pUser) : pUser_(pUser)
{
    // pUser must already be connected by the caller (see header); fail fast here
    // rather than crash later on the first read()/writeRead() against a null pointer.
    assert(pUser_ != nullptr);
}

TransportStatus AsynTransport::read(char *buf, size_t maxBytes, double timeout,
                                    size_t *nread)
{
    int eomReason = 0;
    asynStatus s = pasynOctetSyncIO->read(pUser_, buf, maxBytes, timeout,
                                          nread, &eomReason);
    if (eomReason != 0) {
        DEBUG(3, "AsynTransport::read: eomReason=" << eomReason);
    }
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
    if (eomReason != 0) {
        DEBUG(3, "AsynTransport::writeRead: eomReason=" << eomReason);
    }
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
