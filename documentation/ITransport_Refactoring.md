# ITransport Refactoring

## Motivation

The original driver called `pasynOctetSyncIO` directly inside `ADMBProtocolHandler.cpp`.
This made it impossible to test the binary-frame parsing logic without a live EPICS
installation and a real TCP connection to the analyser.

The refactoring introduces a thin transport abstraction (`ITransport`) so that the
parsing code can be exercised in isolation using a `MockTransport` — no EPICS, no
network, no hardware required.

---

## New Files

### `ADMBSAnalyserApp/src/ITransport.h`

Defines the abstract transport interface and the `TransportStatus` enum.

```cpp
enum TransportStatus { TransportSuccess=0, TransportTimeout=1, TransportError=3 };

class ITransport {
public:
    virtual TransportStatus read(char *buf, size_t maxBytes, double timeout,
                                 size_t *nread) = 0;
    virtual TransportStatus writeRead(const char *cmd, size_t cmdLen,
                                      char *reply, size_t replySize,
                                      double timeout,
                                      size_t *nwrite, size_t *nread) = 0;
    virtual TransportStatus flush() = 0;
};
```

Deliberately free of all EPICS and asyn headers.

---

### `ADMBSAnalyserApp/src/AsynTransport.h` / `AsynTransport.cpp`

Production implementation of `ITransport` that wraps `pasynOctetSyncIO`.
An instance is constructed after each successful `pasynOctetSyncIO->connect` call
in `ADMBConnectionManager.cpp` and deleted before the port is disconnected.

```
ITransport
    └── AsynTransport   (wraps asynUser* + pasynOctetSyncIO)
```

---

### `ADMBSAnalyserApp/src/FrameProtocol.h` / `FrameProtocol.cpp`

Pure binary-frame parsing extracted from `ADMBProtocolHandler.cpp`.
No EPICS / asyn / NDArray dependencies.

| Function | Reads | Returns |
|---|---|---|
| `readStatsFrame(ITransport&)` | 40-byte header | `StatsFrame` |
| `readDataFrame(ITransport&)` | 40-byte header + two pixel bodies | `DataFrame` |
| `readLiveFrame(ITransport&)` | 20-byte header + pixel body | `LiveFrame` |

Each return type carries an inner `Status` enum and the parsed fields.
`readDataFrame` transparently handles the **zero-dim placeholder** quirk: if both
body lengths in the first header are 0 (LabVIEW scan 2+ behaviour) the function
polls for the real follow-up header (up to `maxFollowAttempts × followUpTimeout`).

#### Binary frame format (big-endian int32 fields)

**Stats / Data header (40 bytes = 10 × int32):**

| Offset | Field |
|---|---|
| 0 | marker (must be `0xF0F0`) |
| 4 | index |
| 8 | acqState (0=standby, 1=running, 2=moving) |
| 12 | completedScans (or activeScan for stats) |
| 16 | width1 |
| 20 | height1 |
| 24 | msgLength1 (body bytes, 0 if absent) |
| 28 | width2 |
| 32 | height2 |
| 36 | msgLength2 |

**Live header (20 bytes = 5 × int32):**

| Offset | Field |
|---|---|
| 0 | marker |
| 4 | index |
| 8 | width |
| 12 | height |
| 16 | msgLength |

---

### `etc/tests/MockTransport.h`

Queue-based `ITransport` for unit tests.

```cpp
MockTransport t;
t.queueBytes(header.data(), header.size()); // pre-load bytes
t.queueBytes(body.data(), body.size());

DataFrame f = readDataFrame(t);              // exercise parser
assert(f.status == DataFrame::OK);
assert(t.lastWritten() == "expected cmd");  // inspect write side
```

Key methods:
- `queueBytes(data, len)` — push bytes that `read()` will return
- `lastWritten()` — string recorded by the last `writeRead()` call
- `flush()` — clears the queue
- `queueSize()` — bytes still waiting

---

### `etc/tests/test_FrameProtocol.cpp`

84 tests covering:

- `readStatsFrame`: valid frame, index=0, negative index, wrong/zero marker,
  empty transport (Timeout), partial read (20/40 bytes), extra bytes not consumed
- `readDataFrame`: normal frame, body1-only, zero-dim + real follow-up, multiple
  zero-dim placeholders, max-attempts exhausted, invalid marker in follow-up,
  empty transport, partial header, invalid marker, body1/body2 short reads,
  `acqState=2` pass-through, zero-dim single attempt
- `readLiveFrame`: full frame with body, empty body (len=0), timeout, partial
  header, invalid marker, body short read, large (4096-byte) body
- `MockTransport` self-tests: flush clears queue, `writeRead` records command,
  read returns `TransportTimeout` when empty, read consumes exact bytes

Run with:

```bash
cd etc/tests
make run
```

---

## Modified Files

### `ADMBSAnalyserApp/src/ADMBAnalyser.h`

Added three transport member fields after the existing `asynUser*` fields:

```cpp
ITransport *controlTransport_;
ITransport *dataTransport_;
ITransport *liveDataTransport_;
```

The `asynUser*` pointers are kept for connection management (connect/disconnect).

### `ADMBSAnalyserApp/src/ADMBAnalyser.cpp`

- Constructor: initializes all three transport pointers to `nullptr`
- Destructor: `delete`s all three transport pointers (no-op if still `nullptr`)

### `ADMBSAnalyserApp/src/ADMBConnectionManager.cpp`

After each successful port connect, the old transport is deleted and a new
`AsynTransport` is constructed from the freshly connected `asynUser*`:

```cpp
// in connect():
delete controlTransport_;
controlTransport_ = new AsynTransport(portUser_);

// in connectData():
delete dataTransport_;
dataTransport_ = new AsynTransport(portDataUser_);

// in connectLiveData():
delete liveDataTransport_;
liveDataTransport_ = new AsynTransport(portLiveDataUser_);
```

In `disconnect()`, all three are deleted and set to `nullptr` before the
underlying ports are disconnected.

### `ADMBSAnalyserApp/src/ADMBProtocolHandler.cpp`

All seven `pasynOctetSyncIO` call sites replaced:

| Old | New |
|---|---|
| `pasynOctetSyncIO->flush(portUser_)` | `controlTransport_->flush()` |
| `pasynOctetSyncIO->writeRead(portUser_, ...)` | `controlTransport_->writeRead(...)` |
| `pasynOctetSyncIO->read(portDataUser_, ...)` | `dataTransport_->read(...)` |
| `pasynOctetSyncIO->read(portLiveDataUser_, ...)` | `liveDataTransport_->read(...)` |

The three large inline parsing blocks (`asynDataStatsWriteRead`, `asynDataWriteRead`,
`asynLiveDataRead`) were replaced with single calls to the corresponding
`FrameProtocol` functions, reducing ~370 lines to ~150 lines.

### `ADMBSAnalyserApp/src/Makefile`

```makefile
ADMBSAnalyser_SRCS += AsynTransport.cpp
ADMBSAnalyser_INC  += AsynTransport.h
ADMBSAnalyser_INC  += ITransport.h

ADMBSAnalyser_SRCS += FrameProtocol.cpp
ADMBSAnalyser_INC  += FrameProtocol.h
```

### `etc/tests/Makefile`

Added `test_FrameProtocol` target; `make run` now executes all four suites.

---

## Architecture After Refactoring

```
ADMBProtocolHandler
        │
        │  calls
        ▼
  FrameProtocol           (pure binary parsing, testable without EPICS)
  readStatsFrame()
  readDataFrame()
  readLiveFrame()
        │
        │  via
        ▼
    ITransport  ◄────────────────────────────────────────────────┐
        │                                                        │
        ├── AsynTransport  (production: wraps pasynOctetSyncIO)  │
        │                                                        │
        └── MockTransport  (tests: queue-based byte injector) ───┘
```

---

## Test Suite Summary

| Suite | Tests | Covers |
|---|---|---|
| `test_AcquisitionCounters` | 180 | scan/step counter arithmetic (Fixed, Swept, Dither, consecutive, edge cases) |
| `test_EAVariable` | 249 | EAInt, EADouble, EAEnum, EAString — construction, setValue variants, bounds, random values, cross-type safety |
| `test_JsonGenerator` | 223 | JSON command building + response parsing, bad() error responses, all action builders |
| `test_FrameProtocol` | 102 | binary-frame parsers + MockTransport (happy-paths, all error statuses, zero-dim, large bodies, transport errors) |
| `test_ImageArithmetic` | 21 | `subtractImages()` pixel arithmetic (positive, negative, zero, mixed signs, zero-length, large array) |
| **Total** | **775** | |
