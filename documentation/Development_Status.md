# Development status and future work

This replaces the completed supervised refactoring plan. Git history contains
the detailed changes; this document records present capabilities and
candidate follow-ups, not a promise that every historical observation applies
to every server release.

## Achieved

| Area | Current capability |
|---|---|
| Structure | Driver methods grouped by acquisition, connection, protocol, parameters and processing; EPICS-independent counter, restriction and arithmetic helpers |
| Protocol | `ITransport` abstraction and mock-based frame tests; 44-byte header parsing, message-ID correlation, bounded length checks and placeholder handling |
| Resources | Owned EA parameters and buffers; per-channel transport mutexes and driver-lock guards; best-effort IOC-exit shutdown |
| Operations | Runtime control/standby timeouts, start delay, structured connection logging and health readbacks |
| Parameters | Direct NumSteps SET, local checks for selected inputs, enum/alias readback synchronisation and mode restrictions |
| Verification | Standalone C++ tests, simulator pytest suite, GitHub Actions for both, and an IOC/simulator smoke-test script |

## Outstanding candidates

| Priority | Candidate | Why / validation needed |
|---|---|---|
| Before publication | Establish a driver licence and vendor-document redistribution rights | `NOTICE` refers to a missing LICENSE; only the rights holder can decide these terms |
| Data integrity | Verify image byte order and final-scan reconstruction with known hardware patterns | Headers are byte-swapped but pixel bodies are copied unchanged; simulator emits little-endian pixels for little-endian IOCs, and hardware encoding remains unverified. The fixed-like correction subtracts the stored address-2 array, not explicitly a previous accumulated buffer. Follow the [hardware validation procedure](Hardware_Validation.md) before changing behaviour |
| Recovery | Fix initial connection failure leaving worker threads uncreated; test reconnect and IOC restart during a real run | Constructor returns before thread creation on failure; reconnect does not recreate them |
| Errors | Review `LastBuffer`, disconnected control I/O and write failure reporting | `getLastBuffer()` overwrites its read-error status message with success text; `asynWriteRead()` can return success when disconnected; some write paths also mask failures. Add integration tests before changing operator-visible behaviour |
| Concurrency | Serialize the entire shared JSON generator request/reply lifecycle and audit shutdown state | Per-channel pointer locks do not protect command construction; shutdown is best effort, not joined. Exercise concurrent writes, heartbeat, acquisition and reconnect |
| Protocol | Recover from corrupt stats headers and fragmented/short image bodies | Invalid stats markers currently return timeout without flushing; body reads are single calls. Test resynchronisation and avoid discarding valid in-flight frames |
| Frame safety | Validate dimensions and body presence together before callbacks; handle NDArray allocation failure | Current body-length checks allow a zero length with positive dimensions, and callbacks assume valid data and successful allocation. Add malformed-frame and allocation-failure tests |
| Coverage | Exercise all modes and multi-scan/multi-image, abort, pause, failure/reconnect and image values in an IOC integration environment | Existing smoke test covers one simulator acquisition and shutdown, not the complete state machine or hardware behaviour |
| Scale safety | Validate `numSteps` and `numSlice` against waveform buffer capacities on import | A future server may return counts larger than the fixed vectors |
| Reconnect latency | Bound initial TCP connect and avoid holding the driver lock over reconnect I/O | Older asyn can block in TCP connect; evaluate an asyn upgrade compatible with the site's EPICS stack and restructure locking with IOC tests |
| Server evolution | Confirm live-stream behaviour, header layout, IDs, state/index semantics and quirks per LabVIEW release | Vendor material and simulator do not always match the driver; keep captures and commissioning results with the release |

See also [interface suggestions](Interface_Improvement_Suggestions.md). Do not
remove a hardware workaround merely because the simulator passes: validate
against the relevant LabVIEW version and instrument.
