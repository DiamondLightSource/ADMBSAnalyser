#ifndef MOCK_TRANSPORT_H
#define MOCK_TRANSPORT_H

#include <deque>
#include <string>
#include <cstring>
#include "ITransport.h"

/**
 * Queue-based mock transport for unit testing.
 *
 * Usage:
 *   MockTransport t;
 *   t.queueBytes(buf, len);   // pre-load bytes that read() will return
 *   readStatsFrame(t);        // exercise the function under test
 *   t.lastWritten();          // inspect what was last written
 */
class MockTransport : public ITransport
{
public:
    MockTransport() {}

    /** Pre-load bytes that subsequent read() calls will consume. */
    void queueBytes(const char *data, size_t len)
    {
        for (size_t i = 0; i < len; i++)
            readQueue_.push_back(data[i]);
    }

    /** Convenience overload for std::vector<char>. */
    void queueBytes(const std::vector<char> &v)
    {
        queueBytes(v.data(), v.size());
    }

    /** Make the next read() return TransportError with nread=0 (instead of
     *  TransportTimeout).  Useful for testing the PartialRead/PartialHeader
     *  branches that distinguish a protocol error from a simple timeout. */
    void queueError() { nextReadError_ = true; }

    /** Return the last command string passed to writeRead(). */
    const std::string &lastWritten() const { return lastWritten_; }

    /** Number of bytes still queued for reading. */
    size_t queueSize() const { return readQueue_.size(); }

    /** Cap how many bytes a single read() call returns, regardless of maxBytes or
     *  how much is queued -- simulates a TCP stream delivering data fragmented
     *  across multiple reads. 0 (the default) means no cap. */
    void setMaxBytesPerRead(size_t n) { maxBytesPerRead_ = n; }

    // --- ITransport ---

    virtual TransportStatus read(char *buf, size_t maxBytes, double /*timeout*/,
                                 size_t *nread) override
    {
        if (nextReadError_) {
            nextReadError_ = false;
            *nread = 0;
            return TransportError;
        }
        if (readQueue_.empty()) {
            *nread = 0;
            return TransportTimeout;
        }
        size_t cap = (maxBytesPerRead_ > 0) ? std::min(maxBytes, maxBytesPerRead_) : maxBytes;
        size_t n = std::min(cap, readQueue_.size());
        for (size_t i = 0; i < n; i++) {
            buf[i] = readQueue_.front();
            readQueue_.pop_front();
        }
        *nread = n;
        return TransportSuccess;
    }

    virtual TransportStatus writeRead(const char *cmd, size_t cmdLen,
                                      char *reply, size_t replySize,
                                      double timeout,
                                      size_t *nwrite, size_t *nread) override
    {
        lastWritten_.assign(cmd, cmdLen);
        *nwrite = cmdLen;
        return read(reply, replySize, timeout, nread);
    }

    virtual TransportStatus flush() override
    {
        readQueue_.clear();
        return TransportSuccess;
    }

private:
    std::deque<char> readQueue_;
    std::string      lastWritten_;
    bool             nextReadError_ = false;
    size_t           maxBytesPerRead_ = 0;
};

#endif /* MOCK_TRANSPORT_H */
