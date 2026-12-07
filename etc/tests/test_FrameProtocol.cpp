// test_FrameProtocol.cpp
//
// Unit tests for the three binary-frame parsers in FrameProtocol.cpp.
// Compiled and run without any EPICS or asyn dependency.

#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <vector>

#include "FrameProtocol.h"
#include "MockTransport.h"

// ---------------------------------------------------------------------------
// Test machinery — keeps the file dependency-free (no test framework needed)
// ---------------------------------------------------------------------------

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL  %s  (line %d): %s\n", testName, __LINE__, #cond); \
        ++g_fail; \
    } else { \
        ++g_pass; \
    } \
} while(0)

// ---------------------------------------------------------------------------
// Binary helpers — build big-endian int32 buffers
// ---------------------------------------------------------------------------

static void appendBE32(std::vector<char> &v, int32_t val)
{
    uint32_t u = (uint32_t)val;
    v.push_back((char)((u >> 24) & 0xFF));
    v.push_back((char)((u >> 16) & 0xFF));
    v.push_back((char)((u >>  8) & 0xFF));
    v.push_back((char)((u      ) & 0xFF));
}

// 44-byte stats/data header (marker, msgId, then the original 10 fields)
static std::vector<char> makeDataHeader(int marker, int index, int acqState,
                                        int completedScans,
                                        int w1, int h1, int len1,
                                        int w2, int h2, int len2,
                                        int msgId = 0)
{
    std::vector<char> v;
    v.reserve(44);
    appendBE32(v, marker);
    appendBE32(v, msgId);
    appendBE32(v, index);
    appendBE32(v, acqState);
    appendBE32(v, completedScans);
    appendBE32(v, w1);
    appendBE32(v, h1);
    appendBE32(v, len1);
    appendBE32(v, w2);
    appendBE32(v, h2);
    appendBE32(v, len2);
    return v;  // exactly 44 bytes
}

// Convenience: valid stats header (marker=0xF0F0, only first 4 fields matter)
static std::vector<char> makeStatsHeader(int index, int acqState, int activeScan)
{
    return makeDataHeader(0xF0F0, index, acqState, activeScan, 0, 0, 0, 0, 0, 0);
}

// 44-byte live header (same template as stats/data; only marker, msgId, index,
// acqState, width, height and msgLength1 are used -- the rest are always 0)
static std::vector<char> makeLiveHeader(int index, int w, int h, int len, int msgId = 0, int acqState = 0)
{
    std::vector<char> v;
    v.reserve(44);
    appendBE32(v, 0xF0F0);
    appendBE32(v, msgId);
    appendBE32(v, index);
    appendBE32(v, acqState);
    appendBE32(v, 0);  // completedScans - unused in live mode
    appendBE32(v, w);
    appendBE32(v, h);
    appendBE32(v, len);
    appendBE32(v, 0);  // width2 - unused
    appendBE32(v, 0);  // height2 - unused
    appendBE32(v, 0);  // msgLength2 - unused
    return v;  // exactly 44 bytes
}

// Build a vector of `n` bytes all set to `fill`.
static std::vector<char> makeBody(int n, char fill = '\xAB')
{
    return std::vector<char>((size_t)n, fill);
}

// ============================================================================
// readStatsFrame tests
// ============================================================================

static void test_Stats_OKValidFrame()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeStatsHeader(/*index=*/7, /*acqState=*/1, /*activeScan=*/3));

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status    == StatsFrame::OK);
    CHECK(f.index     == 7);
    CHECK(f.acqState  == 1);
    CHECK(f.activeScan == 3);
    CHECK(t.queueSize() == 0);
}

static void test_Stats_IndexZero()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeStatsHeader(0, 0, 0));

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status     == StatsFrame::OK);
    CHECK(f.index      == 0);
    CHECK(f.acqState   == 0);
    CHECK(f.activeScan == 0);
}

static void test_Stats_NegativeIndex()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeStatsHeader(-1, 1, 2));

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::OK);
    CHECK(f.index  == -1);
}

static void test_Stats_WrongMarker()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0x1234, 5, 1, 0, 0, 0, 0, 0, 0, 0));

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::InvalidMarker);
}

static void test_Stats_ZeroMarker()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0, 5, 1, 0, 0, 0, 0, 0, 0, 0));

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::InvalidMarker);
}

static void test_Stats_EmptyTransport()
{
    const char *testName = __func__;
    MockTransport t;

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::Timeout);
}

static void test_Stats_PartialRead()
{
    const char *testName = __func__;
    MockTransport t;
    // Queue only 20 bytes of the 44-byte header.
    std::vector<char> partial = makeStatsHeader(1, 1, 0);
    partial.resize(20);
    t.queueBytes(partial);

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::PartialRead);
}

static void test_Stats_ExtraBytesNotConsumed()
{
    // MockTransport returns up to maxBytes per call; the extra 5 bytes that
    // are not part of the header should remain in the queue.
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeStatsHeader(1, 1, 0));
    char extra[5] = {1, 2, 3, 4, 5};
    t.queueBytes(extra, 5);

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::OK);
    CHECK(t.queueSize() == 5);
}

static void test_Stats_MsgIdMatchAcceptedImmediately()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 5, 1, 0, 0, 0, 0, 0, 0, 0, /*msgId=*/42));

    StatsFrame f = readStatsFrame(t, 0.1, /*expectedMsgId=*/42);

    CHECK(f.status == StatsFrame::OK);
    CHECK(f.msgId  == 42);
    CHECK(f.index  == 5);
    CHECK(t.queueSize() == 0);
}

static void test_Stats_StaleMsgIdDiscardedUntilMatch()
{
    const char *testName = __func__;
    MockTransport t;
    // Two stale headers (older msgIds) followed by the one we actually want.
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 0, 0, 0, 0, 0, 0, /*msgId=*/40));
    t.queueBytes(makeDataHeader(0xF0F0, 2, 1, 0, 0, 0, 0, 0, 0, 0, /*msgId=*/41));
    t.queueBytes(makeDataHeader(0xF0F0, 3, 1, 0, 0, 0, 0, 0, 0, 0, /*msgId=*/42));

    StatsFrame f = readStatsFrame(t, 0.1, /*expectedMsgId=*/42);

    CHECK(f.status == StatsFrame::OK);
    CHECK(f.msgId  == 42);
    CHECK(f.index  == 3);
    CHECK(t.queueSize() == 0);
}

static void test_Stats_StaleMsgIdExhaustsRetriesGivesTimeout()
{
    const char *testName = __func__;
    MockTransport t;
    // Only a stale frame is ever available; the matching one never arrives.
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 0, 0, 0, 0, 0, 0, /*msgId=*/40));

    StatsFrame f = readStatsFrame(t, 0.1, /*expectedMsgId=*/42, /*maxStaleReads=*/2);

    CHECK(f.status == StatsFrame::Timeout);
}

static void test_Stats_NegativeExpectedMsgIdDisablesCorrelation()
{
    // expectedMsgId < 0 preserves the pre-msgId behaviour: accept whatever comes back.
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 9, 1, 0, 0, 0, 0, 0, 0, 0, /*msgId=*/123));

    StatsFrame f = readStatsFrame(t, 0.1, /*expectedMsgId=*/-1);

    CHECK(f.status == StatsFrame::OK);
    CHECK(f.index  == 9);
}

// ============================================================================
// readDataFrame tests
// ============================================================================

static void test_Data_OKNormalFrame()
{
    const char *testName = __func__;
    MockTransport t;
    // Header: index=3, acqState=1, completedScans=2, image1: 4×2=8px×4bytes=32, image2: 2×2=4px×4bytes=16
    auto hdr = makeDataHeader(0xF0F0, 3, 1, 2, 4, 2, 32, 2, 2, 16);
    t.queueBytes(hdr);
    t.queueBytes(makeBody(32, '\x11'));
    t.queueBytes(makeBody(16, '\x22'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status        == DataFrame::OK);
    CHECK(f.index         == 3);
    CHECK(f.acqState      == 1);
    CHECK(f.completedScans == 2);
    CHECK(f.width1        == 4);
    CHECK(f.height1       == 2);
    CHECK((int)f.pixels1.size() == 32);
    CHECK(f.pixels1.size() >= 1 && f.pixels1[0] == '\x11');
    CHECK(f.width2        == 2);
    CHECK(f.height2       == 2);
    CHECK((int)f.pixels2.size() == 16);
    CHECK(f.pixels2.size() >= 1 && f.pixels2[0] == '\x22');
    CHECK(t.queueSize()   == 0);
}

static void test_Data_OKOnlyBody1()
{
    const char *testName = __func__;
    MockTransport t;
    // image2 has zero body length (len2=0)
    auto hdr = makeDataHeader(0xF0F0, 5, 1, 1, 3, 3, 36, 0, 0, 0);
    t.queueBytes(hdr);
    t.queueBytes(makeBody(36, '\xCC'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status              == DataFrame::OK);
    CHECK(f.index               == 5);
    CHECK((int)f.pixels1.size() == 36);
    CHECK(f.pixels2.empty());
}

static void test_Data_OKZeroDimThenReal()
{
    const char *testName = __func__;
    MockTransport t;
    // Zero-dim placeholder (len1=0, len2=0)
    t.queueBytes(makeDataHeader(0xF0F0, 10, 1, 2, 0, 0, 0, 0, 0, 0));
    // Real follow-up frame
    t.queueBytes(makeDataHeader(0xF0F0, 10, 1, 2, 5, 4, 80, 5, 4, 80));
    t.queueBytes(makeBody(80, '\xAA'));
    t.queueBytes(makeBody(80, '\xBB'));

    DataFrame f = readDataFrame(t, 0.0, 0.0, 0.0, /*maxAttempts=*/5);

    CHECK(f.status        == DataFrame::OK);
    CHECK(f.index         == 10);
    CHECK(f.width1        == 5);
    CHECK(f.height1       == 4);
    CHECK((int)f.pixels1.size() == 80);
    CHECK((int)f.pixels2.size() == 80);
}

static void test_Data_OKMultiZeroDimThenReal()
{
    const char *testName = __func__;
    MockTransport t;
    // Two zero-dim placeholders, then the real frame
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 1, 0, 0, 0, 0, 0, 0));
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 1, 0, 0, 0, 0, 0, 0));
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 1, 2, 3, 24, 2, 3, 24));
    t.queueBytes(makeBody(24, '\x01'));
    t.queueBytes(makeBody(24, '\x02'));

    DataFrame f = readDataFrame(t, 0.0, 0.0, 0.0, /*maxAttempts=*/5);

    CHECK(f.status              == DataFrame::OK);
    CHECK((int)f.pixels1.size() == 24);
    CHECK((int)f.pixels2.size() == 24);
}

static void test_Data_ZeroDimMaxAttemptsExhausted()
{
    const char *testName = __func__;
    MockTransport t;
    // Zero-dim placeholder — but no real frame ever arrives
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 0, 0, 0, 0, 0, 0));
    // The follow-up attempts will all get empty queue → Timeout

    DataFrame f = readDataFrame(t, 0.0, 0.0, 0.0, /*maxAttempts=*/3);

    CHECK(f.status == DataFrame::Timeout);
}

static void test_Data_ZeroDimThenInvalidMarker()
{
    const char *testName = __func__;
    MockTransport t;
    // Zero-dim placeholder, then a header with a bad marker
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 0, 0, 0, 0, 0, 0));
    t.queueBytes(makeDataHeader(0xDEAD, 1, 1, 0, 4, 4, 64, 4, 4, 64));

    DataFrame f = readDataFrame(t, 0.0, 0.0, 0.0, /*maxAttempts=*/5);

    CHECK(f.status == DataFrame::InvalidMarker);
}

static void test_Data_Timeout_EmptyTransport()
{
    const char *testName = __func__;
    MockTransport t;

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::Timeout);
}

static void test_Data_PartialHeader()
{
    const char *testName = __func__;
    MockTransport t;
    // Queue only 20 bytes — not a complete 44-byte header
    std::vector<char> partial = makeDataHeader(0xF0F0, 1, 1, 0, 0, 0, 0, 0, 0, 0);
    partial.resize(20);
    t.queueBytes(partial);

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::PartialHeader);
}

static void test_Data_InvalidMarker()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xBAAD, 2, 1, 0, 1, 1, 4, 1, 1, 4));

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::InvalidMarker);
}

static void test_Data_BodyReadError_Body1()
{
    const char *testName = __func__;
    MockTransport t;
    // Header says body1 = 100 bytes, but we only queue 50
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 5, 5, 100, 0, 0, 0));
    t.queueBytes(makeBody(50, '\xFF'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::BodyReadError);
}

static void test_Data_BodyReadError_Body2()
{
    const char *testName = __func__;
    MockTransport t;
    // Header says body2 = 80 bytes (consistent with 4x5 Int32 pixels), but we only queue 40
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 4, 4, 64, 4, 5, 80));
    t.queueBytes(makeBody(64, '\xAA'));  // body1 complete
    t.queueBytes(makeBody(40, '\xBB')); // body2 truncated

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::BodyReadError);
}

static void test_Data_AcqState2()
{
    // acqState=2 (motor moving) — parser returns it; caller decides to skip callback
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 4, 2, 1, 2, 2, 16, 2, 2, 16));
    t.queueBytes(makeBody(16, '\x01'));
    t.queueBytes(makeBody(16, '\x02'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status   == DataFrame::OK);
    CHECK(f.acqState == 2);
    CHECK(f.index    == 4);
}

static void test_Data_ZeroBodyBothFrames()
{
    // Both bodies have zero length — should trigger zero-dim placeholder path.
    // When no real frame follows, result is Timeout.
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 7, 1, 0, 0, 0, 0, 0, 0, 0));

    DataFrame f = readDataFrame(t, 0.0, 0.0, 0.0, /*maxAttempts=*/1);

    CHECK(f.status == DataFrame::Timeout);
}

static void test_Data_MsgIdMatchAcceptedImmediately()
{
    const char *testName = __func__;
    MockTransport t;
    auto hdr = makeDataHeader(0xF0F0, 3, 1, 0, 2, 2, 16, 0, 0, 0, /*msgId=*/7);
    t.queueBytes(hdr);
    t.queueBytes(makeBody(16, '\x11'));

    DataFrame f = readDataFrame(t, 0.1, 0.1, 0.1, 20, /*expectedMsgId=*/7);

    CHECK(f.status == DataFrame::OK);
    CHECK(f.msgId  == 7);
    CHECK(f.index  == 3);
    CHECK(t.queueSize() == 0);
}

static void test_Data_StaleMsgIdDiscardedUntilMatch()
{
    const char *testName = __func__;
    MockTransport t;
    // A stale, fully-formed frame (with its own body) followed by the real one.
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 2, 2, 16, 0, 0, 0, /*msgId=*/10));
    t.queueBytes(makeBody(16, '\xAA'));
    t.queueBytes(makeDataHeader(0xF0F0, 2, 1, 0, 2, 2, 16, 0, 0, 0, /*msgId=*/11));
    t.queueBytes(makeBody(16, '\xBB'));

    DataFrame f = readDataFrame(t, 0.1, 0.1, 0.1, 20, /*expectedMsgId=*/11);

    CHECK(f.status == DataFrame::OK);
    CHECK(f.msgId  == 11);
    CHECK(f.index  == 2);
    CHECK(f.pixels1.size() >= 1 && f.pixels1[0] == '\xBB');
    CHECK(t.queueSize() == 0);
}

static void test_Data_StaleMsgIdExhaustsRetriesGivesTimeout()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 2, 2, 16, 0, 0, 0, /*msgId=*/10));
    t.queueBytes(makeBody(16, '\xAA'));

    DataFrame f = readDataFrame(t, 0.1, 0.1, 0.1, 20, /*expectedMsgId=*/11, /*maxStaleReads=*/2);

    CHECK(f.status == DataFrame::Timeout);
}

// ============================================================================
// readLiveFrame tests
// ============================================================================

static void test_Live_OKWithBody()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeLiveHeader(/*index=*/2, /*w=*/8, /*h=*/4, /*len=*/128));
    t.queueBytes(makeBody(128, '\xCC'));

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status  == LiveFrame::OK);
    CHECK(f.index   == 2);
    CHECK(f.width   == 8);
    CHECK(f.height  == 4);
    CHECK((int)f.pixels.size() == 128);
    CHECK(f.pixels.size() >= 1 && f.pixels[0] == '\xCC');
    CHECK(t.queueSize() == 0);
}

static void test_Live_OKEmptyBody()
{
    // len=0 means no pixel data — still a valid frame
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeLiveHeader(1, 0, 0, 0));

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::OK);
    CHECK(f.pixels.empty());
}

static void test_Live_Timeout()
{
    const char *testName = __func__;
    MockTransport t;

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::Timeout);
}

static void test_Live_PartialHeader()
{
    const char *testName = __func__;
    MockTransport t;
    // Queue only 8 bytes (less than the 44-byte header)
    std::vector<char> partial = makeLiveHeader(1, 4, 4, 64);
    partial.resize(8);
    t.queueBytes(partial);

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::PartialHeader);
}

static void test_Live_InvalidMarker()
{
    const char *testName = __func__;
    MockTransport t;
    std::vector<char> h;
    appendBE32(h, 0x0000);  // wrong marker
    appendBE32(h, 0);       // msgId
    appendBE32(h, 1);       // index
    appendBE32(h, 0);       // acqState
    appendBE32(h, 0);       // completedScans - unused
    appendBE32(h, 4);       // width
    appendBE32(h, 4);       // height
    appendBE32(h, 64);      // msgLength1
    appendBE32(h, 0);
    appendBE32(h, 0);
    appendBE32(h, 0);
    t.queueBytes(h);

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::InvalidMarker);
}

static void test_Live_BodyReadError()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeLiveHeader(1, 4, 4, 64));
    t.queueBytes(makeBody(32, '\xDD'));  // only half the 64-byte body

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::BodyReadError);
}

static void test_Live_LargeBody()
{
    const char *testName = __func__;
    MockTransport t;
    const int len = 4096;
    t.queueBytes(makeLiveHeader(99, 64, 16, len));
    t.queueBytes(makeBody(len, '\x7F'));

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::OK);
    CHECK(f.index  == 99);
    CHECK(f.width  == 64);
    CHECK(f.height == 16);
    CHECK((int)f.pixels.size() == len);
    CHECK(t.queueSize() == 0);
}

static void test_Live_NegativeLenRejected()
{
    // Negative/implausible body lengths must be rejected the same way on the live channel
    // as on the data channel (see test_Data_NegativeLen1RejectedAsInvalid() etc. below).
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeLiveHeader(1, 0, 0, -5));

    LiveFrame f = readLiveFrame(t);

    CHECK(f.status == LiveFrame::InvalidBodyLength);
}

// ============================================================================
// MockTransport self-tests
// ============================================================================

static void test_Mock_FlushClearsQueue()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeStatsHeader(1, 1, 0));
    CHECK(t.queueSize() == 44);

    t.flush();
    CHECK(t.queueSize() == 0);
}

static void test_Mock_WriteReadRecordsCommand()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeStatsHeader(0, 0, 0));

    char reply[40];
    size_t nw = 0, nr = 0;
    t.writeRead("HELLO", 5, reply, sizeof(reply), 1.0, &nw, &nr);

    CHECK(std::string(t.lastWritten()) == "HELLO");
    CHECK(nw == 5);
    CHECK(nr == 40);
}

static void test_Mock_ReadReturnsTimeoutWhenEmpty()
{
    const char *testName = __func__;
    MockTransport t;
    char buf[10];
    size_t nread = 0;
    TransportStatus s = t.read(buf, sizeof(buf), 0.0, &nread);

    CHECK(s     == TransportTimeout);
    CHECK(nread == 0);
}

static void test_Mock_ReadConsumesExactBytes()
{
    const char *testName = __func__;
    MockTransport t;
    char data[6] = {1, 2, 3, 4, 5, 6};
    t.queueBytes(data, 6);

    char buf[4];
    size_t nread = 0;
    TransportStatus s = t.read(buf, 4, 0.0, &nread);

    CHECK(s     == TransportSuccess);
    CHECK(nread == 4);
    CHECK(buf[0] == 1 && buf[3] == 4);
    CHECK(t.queueSize() == 2);  // 2 bytes remain
}

static void test_Mock_QueueError_ReturnsTransportError()
{
    const char *testName = __func__;
    MockTransport t;
    t.queueError();

    char buf[10];
    size_t nread = 99;
    TransportStatus s = t.read(buf, sizeof(buf), 0.0, &nread);

    CHECK(s     == TransportError);
    CHECK(nread == 0);
}

// --- Additional Stats tests -------------------------------------------------

static void test_Stats_TransportErrorGivesPartialRead()
{
    // When the transport returns TransportError (not Timeout) with nread==0,
    // readStatsFrame should return PartialRead (not Timeout).
    const char *testName = __func__;
    MockTransport t;
    t.queueError();  // next read() will return TransportError, nread=0

    StatsFrame f = readStatsFrame(t);

    CHECK(f.status == StatsFrame::PartialRead);
}

// --- Additional Data tests --------------------------------------------------

static void test_Data_OKOnlyBody2()
{
    // len1==0 (empty body1), len2>0 (real body2)
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 2, 1, 1, 0, 0, 0, 4, 4, 64));
    t.queueBytes(makeBody(64, '\xCC'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status              == DataFrame::OK);
    CHECK(f.index               == 2);
    CHECK(f.pixels1.empty());
    CHECK((int)f.pixels2.size() == 64);
    CHECK(t.queueSize()         == 0);
}

static void test_Data_NegativeLen1RejectedAsInvalid()
{
    // A negative length must be rejected as corrupt, not silently
    // treated as a valid zero-length body (the previous, buggy behaviour).
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 3, 1, 0, 0, 0, -1, 2, 2, 16));
    t.queueBytes(makeBody(16, '\xAB'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::InvalidBodyLength);
}

static void test_Data_ImplausiblyLargeLenRejected()
{
    // A length far beyond any real frame must be rejected
    // outright rather than attempting to read/allocate that many bytes.
    const char *testName = __func__;
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 0, 0, 200000000, 0, 0, 0));

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::InvalidBodyLength);
}

static void test_Data_LengthMismatchedWithDimensionsRejected()
{
    // A positive, plausible length that doesn't match
    // width*height*4 must still be rejected (e.g. a corrupted length field
    // that happens to decode to a small positive number).
    const char *testName = __func__;
    MockTransport t;
    // 4x4 Int32 pixels should be 64 bytes, not 60.
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 0, 4, 4, 60, 0, 0, 0));
    t.queueBytes(makeBody(60, '\xCC'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::InvalidBodyLength);
}

static void test_Data_LargeBody()
{
    const char *testName = __func__;
    const int len = 4096;  // 32x32 Int32 pixels
    MockTransport t;
    t.queueBytes(makeDataHeader(0xF0F0, 1, 1, 1, 32, 32, len, 32, 32, len));
    t.queueBytes(makeBody(len, '\x01'));
    t.queueBytes(makeBody(len, '\x02'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status              == DataFrame::OK);
    CHECK((int)f.pixels1.size() == len);
    CHECK((int)f.pixels2.size() == len);
    CHECK(t.queueSize()         == 0);
}

static void test_Data_FragmentedHeaderAccumulated()
{
    // A 44-byte header delivered across several short reads
    // (simulating TCP fragmentation) must still be parsed correctly, not
    // discarded as PartialHeader on the first short read. The body (8 bytes,
    // 2x1 Int32 pixels) is kept within the same per-read cap since readBody()
    // itself does not retry/accumulate -- only the header does.
    const char *testName = __func__;
    MockTransport t;
    t.setMaxBytesPerRead(10);  // forces the 44-byte header across 5 reads
    t.queueBytes(makeDataHeader(0xF0F0, 7, 3, 0, 2, 1, 8, 0, 0, 0));
    t.queueBytes(makeBody(8, '\x42'));

    DataFrame f = readDataFrame(t);

    CHECK(f.status             == DataFrame::OK);
    CHECK(f.index              == 7);
    CHECK((int)f.pixels1.size() == 8);
}

static void test_Data_TransportErrorGivesPartialHeader()
{
    // TransportError on the initial header read (nread==0) should give
    // PartialHeader rather than Timeout.
    const char *testName = __func__;
    MockTransport t;
    t.queueError();

    DataFrame f = readDataFrame(t);

    CHECK(f.status == DataFrame::PartialHeader);
}

static void test_Data_PartialFollowUpContinues()
{
    // Zero-dim placeholder; the follow-up slot has only 20 bytes (< 44).
    // The partial read must trigger the `continue` branch, not crash or error.
    // With maxAttempts=1, the single attempt sees a partial and the loop exits
    // → Timeout.
    const char *testName = __func__;
    MockTransport t;
    // Zero-dim header
    t.queueBytes(makeDataHeader(0xF0F0, 5, 1, 2, 0, 0, 0, 0, 0, 0));
    // Partial follow-up: only 20 bytes, not the full 44-byte header
    std::vector<char> partial = makeDataHeader(0xF0F0, 5, 1, 2, 3, 3, 36, 3, 3, 36);
    partial.resize(20);
    t.queueBytes(partial);

    // Attempt 0: reads an incomplete header; loop exhausted → Timeout
    DataFrame f = readDataFrame(t, 0.0, 0.0, 0.0, /*maxAttempts=*/1);

    CHECK(f.status       == DataFrame::Timeout);
    CHECK(t.queueSize()  == 0);   // all queued bytes were consumed
}

// ============================================================================
// main
// ============================================================================

int main()
{
    // readStatsFrame
    test_Stats_OKValidFrame();
    test_Stats_IndexZero();
    test_Stats_NegativeIndex();
    test_Stats_WrongMarker();
    test_Stats_ZeroMarker();
    test_Stats_EmptyTransport();
    test_Stats_PartialRead();
    test_Stats_ExtraBytesNotConsumed();
    test_Stats_MsgIdMatchAcceptedImmediately();
    test_Stats_StaleMsgIdDiscardedUntilMatch();
    test_Stats_StaleMsgIdExhaustsRetriesGivesTimeout();
    test_Stats_NegativeExpectedMsgIdDisablesCorrelation();

    // readDataFrame
    test_Data_OKNormalFrame();
    test_Data_OKOnlyBody1();
    test_Data_OKZeroDimThenReal();
    test_Data_OKMultiZeroDimThenReal();
    test_Data_ZeroDimMaxAttemptsExhausted();
    test_Data_ZeroDimThenInvalidMarker();
    test_Data_Timeout_EmptyTransport();
    test_Data_PartialHeader();
    test_Data_InvalidMarker();
    test_Data_BodyReadError_Body1();
    test_Data_BodyReadError_Body2();
    test_Data_AcqState2();
    test_Data_ZeroBodyBothFrames();
    test_Data_MsgIdMatchAcceptedImmediately();
    test_Data_StaleMsgIdDiscardedUntilMatch();
    test_Data_StaleMsgIdExhaustsRetriesGivesTimeout();

    // readLiveFrame
    test_Live_OKWithBody();
    test_Live_OKEmptyBody();
    test_Live_Timeout();
    test_Live_PartialHeader();
    test_Live_InvalidMarker();
    test_Live_BodyReadError();
    test_Live_LargeBody();
    test_Live_NegativeLenRejected();

    // MockTransport self-tests
    test_Mock_FlushClearsQueue();
    test_Mock_WriteReadRecordsCommand();
    test_Mock_ReadReturnsTimeoutWhenEmpty();
    test_Mock_ReadConsumesExactBytes();
    test_Mock_QueueError_ReturnsTransportError();

    // Additional Stats tests
    test_Stats_TransportErrorGivesPartialRead();

    // Additional Data tests
    test_Data_OKOnlyBody2();
    test_Data_NegativeLen1RejectedAsInvalid();
    test_Data_ImplausiblyLargeLenRejected();
    test_Data_LengthMismatchedWithDimensionsRejected();
    test_Data_FragmentedHeaderAccumulated();
    test_Data_LargeBody();
    test_Data_TransportErrorGivesPartialHeader();
    test_Data_PartialFollowUpContinues();

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
