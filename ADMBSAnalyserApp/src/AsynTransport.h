// AsynTransport.h
//
// Production implementation of ITransport that wraps pasynOctetSyncIO.
// Compiled only as part of libADMBSAnalyser.so — never included by tests.

#ifndef ASYN_TRANSPORT_H
#define ASYN_TRANSPORT_H

#include "ITransport.h"
#include "asynOctetSyncIO.h"

class AsynTransport : public ITransport {
public:
    // pUser must be a valid asynUser already connected via pasynOctetSyncIO->connect().
    explicit AsynTransport(asynUser *pUser);

    TransportStatus read(char *buf, size_t maxBytes, double timeout,
                         size_t *nread) override;

    TransportStatus writeRead(const char *cmd, size_t cmdLen,
                              char *reply, size_t replySize,
                              double timeout,
                              size_t *nwrite, size_t *nread) override;

    TransportStatus flush() override;

private:
    asynUser *pUser_;

    static TransportStatus fromAsyn(asynStatus s);
};

#endif // ASYN_TRANSPORT_H
