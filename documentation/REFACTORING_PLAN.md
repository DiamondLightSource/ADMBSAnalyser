# ADMBSAnalyser — Supervised Refactoring & Hardening Plan

**Status:** Proposal for review. No source files have been modified as part of producing this
document. Each phase below is a self-contained, independently reviewable unit of work — apply
one phase at a time, rebuild, run `etc/tests` and the simulator regression suite, and only then
move to the next phase.

**Baseline:** This plan continues from [README.md §9](../README.md#9-refactoring-history-and-code-quality),
which already documents Phases 1–5 (acquisition state-machine decomposition and subsystem
separation) and a "Remaining known issues" list. The phases below are numbered **Phase 6
onward** and absorb every item from §9.4, cross-checked against a fresh line-by-line audit of
all files in `ADMBSAnalyserApp/src/`. Current file sizes (as of this audit):

| File | Lines | Role |
|---|---:|---|
| `ADMBAnalyser.cpp` / `.h` | 1195 / 342 | Constructor, `writeInt32/writeFloat64/writeOctet`, param table declarations |
| `ADMBAcquisitionController.cpp` / `.h` | 1107 / 28 | Acquisition + live-data task loops and helpers |
| `ADMBParameterManager.cpp` / `.h` | 480 / 19 | EA↔EPICS parameter sync |
| `ADMBDataProcessor.cpp` / `.h` | 387 / 16 | Image callbacks, energy/lens scales |
| `ADMBProtocolHandler.cpp` / `.h` | 360 / 21 | asyn I/O, JSON command dispatch |
| `ADMBConnectionManager.cpp` / `.h` | 355 / 15 | Connect/disconnect/reconnect, heartbeat |
| `FrameProtocol.cpp` / `.h` | 366 / 142 | Binary frame parsing (testable, EPICS-free) |
| `EAVariable.cpp` / `.h` | 173 / 110 | Typed parameter value classes |
| `AcquisitionCounters.cpp` / `.h` | 55 / 52 | Scan/step counter arithmetic (testable, pure) |
| `AsynTransport.cpp` / `.h` | 45 / 33 | `ITransport` production implementation |
| `ITransport.h` | — / 45 | Transport abstraction (used for mocking) |
| `ImageArithmetic.h` | 25 | Pixel subtraction helper (testable, pure) |

See [Architecture_And_Operations.md](Architecture_And_Operations.md) for the system overview,
public API, error catalogue, and Mermaid diagrams referenced throughout this plan.

---

## How to use this plan

1. Work through phases **in order**. Later phases assume earlier ones are done (e.g. the
   logging-policy pass in Phase 7 makes the Phase 11 duplication cleanup easier to review because
   log output becomes trustworthy).
2. Every phase lists: **Goal**, **Actions**, **Risk**, and **Validation**. Stop at the end of each
   phase and wait for explicit sign-off before starting the next one.
3. "Risk: Low" = mechanical, behaviour-preserving, easily reverted. "Risk: Medium" = changes
   control flow but is covered by existing or newly-added tests. "Risk: High" = touches the
   acquisition state machine or protocol edge cases and **must** be validated against the
   simulator (`etc/simulator`) in Fixed, Swept, Dither and multi-image modes, and ideally on
   real hardware, before being trusted.
4. Validation baseline for every phase:
   ```bash
   make -C ADMBSAnalyserApp                 # full rebuild
   (cd etc/tests && make run)               # 168 unit tests
   (cd etc/simulator && pytest test_labview_simulator.py -q)  # 64 protocol tests
   ```
   Phases that touch the acquisition/protocol/connection files additionally require an
   IOC-against-simulator smoke test (start `labview_simulator.py`, start the example IOC, run
   one full acquisition in each mode).

---

## Phase 6 — Safety net before touching behaviour

**Goal:** Make subsequent refactoring measurable and reversible before changing any logic.

**Actions:**
1. Add `-Wall -Wextra` to `USR_CXXFLAGS` in `ADMBSAnalyserApp/src/Makefile` (test Makefile already
   uses these flags; production code does not). Fix any warnings that surface as a *separate*,
   reviewed commit — do not mix warning fixes with later behavioural phases.
2. Add an optional sanitizer build target (`ASAN`/`UBSAN` via a `make SANITIZE=1` style flag, or a
   separate `etc/tests` build variant) so the pure/testable units (`FrameProtocol`,
   `AcquisitionCounters`, `EAVariable`, `ImageArithmetic`) can be run under
   `-fsanitize=address,undefined`.
3. Tag the current passing state in version control (e.g. `git tag pre-phase6-baseline`) so every
   later phase can be diffed against a known-good point. *(Confirm with user before tagging —
   tagging is reversible but should not be done silently.)*
4. Capture current `etc/tests` and simulator pytest output as a checked-in baseline log (for
   comparison after each phase).

**Risk:** Low (no production logic changes; warning fixes are mechanical and each is individually
reviewable).

**Validation:** `make` succeeds with zero new warnings suppressed; all existing tests still pass.

**Status: done (2026-09-30).** Full results, exact commands, and totals are recorded in
[phase6_baseline_test_output.txt](phase6_baseline_test_output.txt) — re-run those same commands
after each later phase and diff against it. Summary:
- Added `-Wall -Wextra` to `ADMBSAnalyserApp/src/Makefile`; this surfaced 12 pre-existing
  `-Wunused-parameter` warnings (0 errors). All 12 were fixed mechanically in the same pass by
  dropping the unused parameter names from the `.cpp` definitions only (header declarations,
  and therefore the public API, are unchanged). Full production build now compiles with **zero**
  warnings.
- Added an opt-in `make SANITIZE=1` target to both `etc/tests/Makefile` and
  `ADMBSAnalyserApp/src/Makefile` (default off). Could not be exercised end-to-end in this
  environment — the ASan/UBSan *runtime* shared libraries are not installed here (a missing OS
  package, not a code issue); validate on a normal developer machine or CI image before relying
  on it.
- `etc/tests`: 783/783 individual checks passed (168 named test cases, 5 executables) — unchanged
  by the warning fixes, as expected.
- `etc/simulator`: 72/72 pytest cases passed, using a newly-created `etc/simulator/.venv`
  (Python 3.11; the environment's default `python3` is 3.6.8 and cannot run this suite — see
  `documentation/simulator.md` for the documented 3.10+ requirement).
- Did **not** create a git tag: tagging needs explicit confirmation per this phase's own action
  list and has not yet been confirmed with the user.
- **Three new findings surfaced while validating this phase** (not fixed here, since Phase 6 is
  scoped to tooling/warnings, not behaviour) have been filed into the phases below: a likely-dead
  free function `writeEnum()` (Phase 13), suspicious unused reference parameters in
  `handleAbortAfterScan()` (Phase 12), and a real memory-cleanup bug — `~EAVariable()` is not
  `virtual` despite polymorphic use via `unique_ptr<EAVariable>` (new Phase 8 item 8.18, flagged
  as high-priority despite being in the "later" phase list).

---

## Phase 7 — Logging policy standardisation

**Problem:** `DEBUG(level, message)` is used with levels **0–6** inconsistently across files (see
audit below). The IOC startup script comment says `debugLevel`: "0 = errors only, 5 = full trace"
but level-6 calls exist in `ADMBParameterManager.cpp` and `ADMBAnalyser.h`, several files log
genuine errors at level 1 instead of 0, and there is no distinction between *warning* and *info*.
`EAVariable.cpp` bypasses the macro entirely and writes errors straight to `std::cout`
(`declareError()`), so those messages never respect `debug_level` at all and are not timestamped.

**Adopted policy** (numeric scale kept at 0–5 for IOC-script compatibility):

| Level | Name | Meaning | Examples |
|---:|---|---|---|
| 0 | **ERROR / CRITICAL** | Operation failed, or driver cannot continue safely | connection failure, malformed JSON reply, marker ≠ `0xF0F0`, `epicsEventCreate` failure, SET rejected by LabVIEW |
| 1 | **WARNING** | Unexpected but handled condition; operator should be aware | reconnect attempt, parameter write blocked during acquisition, frame-index skip detected, stuck-sentinel watchdog triggered |
| 2 | **INFO** | Normal lifecycle event | connected/disconnected, acquisition started/stopped, scan completed, mode changed |
| 3 | **DEBUG** | Per-operation detail useful when diagnosing a specific issue | parameter name/value written, JSON command/response strings, frame dimensions |
| 4 | **DEBUG (verbose)** | High-frequency per-operation detail | per-poll status, array counters, index bookkeeping |
| 5 | **TRACE** | Function entry/exit, per-iteration/per-lookup detail | "`writeInt32` has been called", param-map lookups (currently level 6 in some files) |

**Actions:**
1. Grep every `DEBUG(n, ...)` call (all 6 driver `.cpp`/`.h` files) and reclassify `n` per the
   table above. This is almost entirely a matter of *changing the numeric literal*, not the
   message text — a mechanical, low-risk, file-by-file pass.
2. Collapse all level-6 calls to level 5 (`ADMBParameterManager.cpp`, `ADMBAnalyser.h`).
3. Route `EAVariable::declareError()` (and the enum `std::cout` error path in `EAEnum::setValue`)
   through the same `DEBUG(0, …)` macro used elsewhere, instead of raw `std::cout`. `EAVariable.h`
   currently has no dependency on `ADMBAnalyser.h`/the `DEBUG` macro — introduce a small
   logging-callback or function-pointer seam (set once at startup) so `EAVariable.cpp` stays
   EPICS-free and unit-testable, but its error messages still go through the timestamped log
   instead of bare stdout.
4. Document the table above as a comment directly above the `DEBUG` macro definition in
   `ADMBAnalyser.h` so future contributors don't have to rediscover the policy.
5. Add a one-line note in `README.md §7` (IOC Startup) clarifying that `debugLevel` follows this
   table.

**Risk:** Low for the reclassification (no control-flow change). Low-medium for the
`EAVariable` logging-callback seam — must not introduce a hard EPICS dependency into
`etc/tests`-compiled code; validate that `test_EAVariable` still builds without EPICS headers.

**Validation:** `etc/tests` still compiles and passes without linking EPICS; manually run the
driver at `debugLevel=0..5` against the simulator and confirm output volume increases
monotonically with the level and that genuine errors are visible even at level 0.

---

## Phase 8 — Memory-safety and resource-cleanup fixes

These are concrete, narrowly-scoped bug fixes identified by the audit (some already flagged in
README §9.4, some new). Each is independent and should be its own commit.

| # | Issue | File(s) | Fix | Risk |
|---|---|---|---|---|
| 8.1 | `energy_scale` / `lens_scale` allocated with `calloc()` in the constructor, never freed | `ADMBAnalyser.cpp` (ctor/dtor) | Free both in `~ADMBAnalyser()`, or switch to `std::vector<double>`/`unique_ptr<double[]>` | Low |
| 8.2 | `jg` (`JsonGenerator*`) allocated with `new` in `ADMBConnectionManager::makeConnection()`, never deleted on reconnect (leaks one instance per reconnect cycle); only implicitly freed via destructor on the *final* instance | `ADMBConnectionManager.cpp`, `ADMBAnalyser.h` | Change `jg` to `std::unique_ptr<JsonGenerator>`; `reset()` it instead of leaking a raw `new` on reconnect | Medium (touches a field read from 3 threads — pair with Phase 9) |
| 8.3 | `substract_images()` allocates with `new[]`; only freed on the single "last scan" code path in `dataCallback()` — leaks on any other path that might call it in future | `ADMBDataProcessor.cpp` | Either guarantee (with an assertion/comment) that the single call site is the only one, or return a `std::vector<char>`/`unique_ptr<char[]>` so ownership is unambiguous regardless of call site | Low |
| 8.4 | `pasynUser *tmp` obtained via `pasynCommonSyncIO->connect()` in the forced-reconnect block of `connect()` is never disconnected/freed | `ADMBConnectionManager.cpp` | Call `pasynCommonSyncIO->disconnect(tmp)` (or equivalent cleanup) once `tmp` is no longer needed | Low |
| 8.5 | `replyArray[nread] = '\0'` can write one byte past the buffer when `nread == returnBufferSize` | `ADMBProtocolHandler.cpp` (`asynWriteRead`) | Guard: `if (nread < replyArray.size()) replyArray[nread] = '\0'; else replyArray.back() = '\0';` | Low |
| 8.6 | `sprintf(cmd, jsonOut.c_str())` — `jsonOut` is used as a *format string*; any `%` byte in a parameter value (e.g. a user-entered scan name) is interpreted as a format specifier | `ADMBAnalyser.cpp` (`writeInt32`, `writeFloat64`, `setMBSValue`) | Replace with `snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str())` everywhere this pattern occurs | Low, but **security-relevant** (uncontrolled format string / potential crash or info leak) — prioritise this one |
| 8.7 | Constructor early-returns (`epicsEventCreate`/`epicsThreadCreate` failure) leave `energy_scale`/`lens_scale`/`paramMap` allocated with no cleanup | `ADMBAnalyser.cpp` (ctor) | Either reorder allocations so events/threads are created first, or add explicit cleanup before each early `return` | Low |
| 8.8 | `EAEnum::setValue(int)` stores the original (possibly negative) `v` after validating a `(unsigned)v < size()` cast, instead of storing the validated value | `EAVariable.cpp` | Store the unsigned/validated value, or reject negative input consistently (matches the fix already noted in README §9.4 for the *comparison*, extend it to the *assignment*) | Low |
| 8.9 | `EAEnum::getStringValue()` calls `allowed_values.at(value)` which throws `std::out_of_range` if constructed with an out-of-range initial value — an unhandled C++ exception inside an EPICS driver callback will terminate the IOC | `EAVariable.cpp` | Bounds-check and fall back to `declareError()` + a safe default instead of throwing | Medium (needs a test: construct out-of-range enum, confirm no crash) |
| 8.10 | Empty enum (`allowed_values.size()==0`) silently pushes a fallback `""` entry with the warning commented out | `EAVariable.cpp` | Re-enable the warning (routed through the Phase 7 logging seam) instead of silently masking a misconfiguration | Low |
| 8.11 | `liveDataCallback()` row-copy end pointer is one pixel short per row (documented in README §9.4 as an already-diagnosed bug, not yet fixed) | `ADMBDataProcessor.cpp` | Apply the fix already written in README §9.4 (`(i+1)*width*dataSize` instead of `((i+1)*width - 1)*dataSize`) | Medium — **user-visible data-correctness bug**, prioritise alongside 8.6 |
| 8.12 | Dead 8-byte debug loop in `dataCallback()` (`sizeof(char*)` used instead of array length) | `ADMBDataProcessor.cpp` | Remove, or fix the bound if it was meant to sample real data | Low |
| 8.13 | `EAVariable.h` contains a self include of itself (harmless due to include guards, but a confusing leftover) | `EAVariable.h` | Delete the erroneous self-include | Low |
| 8.14 | `EAInt::getRandomValidValue()` computes `rand() % (max - min)`; if a parameter is constructed with `max == min` this is modulo-by-zero, crashing the IOC | `EAVariable.cpp` | Guard `max == min` and return `min` directly | Low, but crash-on-misconfiguration — prioritise alongside 8.6/8.11 |
| 8.15 | `EADouble::getRandomValidValue()` casts `double` min/max to `int` before computing the modulo range (losing precision) and adds an unclamped random fraction, so the generated value can fall outside the parameter's own declared range | `EAVariable.cpp` | Rewrite using pure floating-point arithmetic instead of the int-cast modulo approach | Low (only used for test/diagnostic value generation — confirm it is not reachable from the live control path before/while fixing) |
| 8.16 | Enum-string cleanup loop that frees each entry of a manually-allocated array is not safe against an early return partway through the loop — some strings would never be freed | `ADMBParameterManager.cpp` | Replace the manually-managed array with `std::vector<std::string>` (or an RAII wrapper), removing the manual free loop entirely | Low-Medium — validate `readEnum()` output for all four enum parameters after the change |
| 8.17 | The `delete oldTransport; transportPtr = new AsynTransport(...)` pattern (repeated for all three transports in `ADMBConnectionManager.cpp`): if the allocation throws, the member is left permanently null with no retry — confirmed not a use-after-free (the corresponding asynUser fields are separate members), but still leaves the driver silently disconnected on that channel until the next explicit reconnect | `ADMBConnectionManager.cpp` | Build the replacement into a local smart pointer first, and only swap it into the member once construction has succeeded, so a failed allocation is clearly logged (Phase 7 ERROR level) instead of silently leaving the pointer null | Low |
| 8.18 | **(Found while validating Phase 6.)** `EAVariable`'s destructor is declared non-virtual (`~EAVariable();`) even though the class has many other `virtual` methods and is used polymorphically everywhere — `paramMap` is `std::map<int, std::unique_ptr<EAVariable>>` holding `EAInt`/`EADouble`/`EAEnum`/`EAString` instances. Destroying a derived object through a `unique_ptr<EAVariable>` (or a raw `EAVariable*`, as `etc/tests` does directly) is undefined behaviour and skips derived-class member destructors (e.g. `EAEnum`'s `std::vector<std::string> allowed_values`) — confirmed by GCC's `-Wdelete-non-virtual-dtor` warning, 4 occurrences in `etc/tests`. This is a real, currently-latent memory-cleanup bug in production code, not just test code. | `EAVariable.h` | Add `virtual` to the `~EAVariable();` declaration | Low — a near-zero-risk, one-word fix (base classes with virtual methods should always have virtual destructors); prioritise this alongside 8.6/8.11/8.14 |

**Risk:** Mostly low; 8.2/8.9 are medium because they touch multi-threaded lifetime and
exception-safety respectively — do those two with an explicit unit test (or a targeted
simulator-driven reconnect-loop test) before merging.

**Validation:** Run the full test suite; for 8.11 specifically, visually compare a live-data
frame's last-column pixel values against the corresponding full-image frame before/after the fix
(the simulator's synthetic Gaussian image makes this easy to spot-check).

---

## Phase 9 — Protocol and transport robustness (new findings, not in README 9.4)

Why this phase exists: the original README 9.4 'remaining known issues' list was written
before the transport/protocol-focused portion of this audit. The items below were found by a
line-by-line read of `FrameProtocol.cpp/.h`, `AsynTransport.cpp/.h`, and the I/O paths in
`ADMBProtocolHandler.cpp`/`ADMBConnectionManager.cpp`, and are not duplicates of anything in
Phases 6-8 above. Several are security/robustness-relevant because they involve trusting
unvalidated data read from the network.

| # | Issue | File(s) | Fix | Risk |
|---|---|---|---|---|
| 9.1 | `len1`/`len2` body-length fields are read as signed 32-bit values straight off the wire and passed to `readBody()` without validation; a negative value is accepted silently instead of being treated as a protocol error | `FrameProtocol.cpp` | Reject negative or implausibly large lengths before calling `readBody()`; log at ERROR and return a dedicated error status | Low fix; security-relevant — untrusted network input feeding a length used for a subsequent read |
| 9.2 | No check that a body's length matches width times height times 4 bytes — a mismatched-but-positive length is trusted as-is | `FrameProtocol.cpp` | Validate the length against the declared dimensions and reject with a specific status otherwise | Low |
| 9.3 | A partial-header read (e.g. 20 of 44 bytes received in one `read()` call) is not retried/accumulated — the function returns immediately, which can permanently desynchronise frame boundaries on a slow or fragmented TCP stream | `FrameProtocol.cpp` (`readOneHeader()`) | Accumulate partial reads across calls, bounded by a timeout, instead of discarding them | Medium — needs a MockTransport test delivering a header split across two reads |
| 9.4 | Zero-dimension placeholder detection re-uses the same len1/len2-both-zero check for live frames too, where only the width/height/len1 fields are meaningful for that frame type — the len2 half of the check is vacuous there; the explanation of why LabVIEW does this also only exists as a terse inline comment | `FrameProtocol.cpp` | Split into per-frame-type checks; cross-reference README 5.4's quirks table for the explanation instead of re-deriving it inline | Low |
| 9.5 | Stale-frame filtering (discarding frames whose msgId does not match) reads each full frame, including pixel bodies, before checking the ID — wasteful, and in a pathological backlog means re-reading up to roughly 200 full-size frames before giving up | `FrameProtocol.cpp` | Parse/peek the header's msgId before pulling the body; only read the body once the ID is confirmed to match | Medium — validate against the existing zero-dim-then-real tests plus a new backlog-simulation test |
| 9.6 | The debug-logging helper's timestamp formatting uses `std::localtime()`, which is not thread-safe in standard C++; `readDataFrame()`/`readLiveFrame()` run concurrently from the acquisition and live-data threads, so concurrent debug-log calls can corrupt the formatted timestamp | `FrameProtocol.cpp` | Use `localtime_r`/`gmtime_r`, or route through the same epicsTime-based timestamp approach already used by the DEBUG macro in `ADMBAnalyser.h` | Low — pairs naturally with Phase 7 (logging policy) and Phase 10 (thread-safety) |
| 9.7 | `AsynTransport`'s constructor stores the asynUser pointer with no null-check; a null pointer crashes on first use instead of failing fast with a clear error | `AsynTransport.cpp/.h` | Add an assert/check in the constructor | Low |
| 9.8 | `AsynTransport::read()`/`writeRead()` discard asyn's eomReason output parameter entirely; partial-line / unexpected-terminator conditions reported by asyn are silently lost | `AsynTransport.cpp` | Surface eomReason at DEBUG level so protocol desyncs are diagnosable from logs | Low |
| 9.9 | `TransportStatus` collapses all non-timeout asyn errors (disconnect, bad port, etc.) into one generic error value; callers cannot distinguish a lost connection from a configuration error | `ITransport.h`, `AsynTransport.cpp` | Consider widening the enum (e.g. add a distinct disconnected state) if asynStatus carries enough information; otherwise explicitly document the limitation | Low-Medium — touches a shared enum also used by MockTransport in etc/tests, update both together |
| 9.10 | `tryWriteReadCommand()`'s out-of-order-reply detection relies on the assumption that a reply index of zero means no real reply has been seen yet; a legitimate reply with id zero (e.g. after a LabVIEW-side restart resets its counter) would be misclassified as out-of-order | `ADMBProtocolHandler.cpp` | Track an explicit have-we-seen-any-reply flag instead of overloading zero as a sentinel | Medium — validate against a simulator-restart scenario |
| 9.11 | `flushData()` sleeps 0.01s between non-blocking poll reads; `flushLiveData()` has no equivalent sleep and will busy-spin at 100% of one core for as long as the live socket has continuous backlog | `ADMBProtocolHandler.cpp` | Add the same rate-limiting sleep to `flushLiveData()` (or replace both zero-timeout poll+sleep loops with a single non-zero-timeout read) | Low |
| 9.12 | The initial connect call in `ADMBConnectionManager::connect()` has no explicit timeout/abort path visible at this layer; if the LabVIEW host is unreachable at the network level, this could block the calling thread for longer than the documented 0.5s wait-connect window | `ADMBConnectionManager.cpp` | First characterise actual current behaviour against an unreachable host:port (do not assume asyn already bounds this); only then decide whether an explicit additional timeout/retry-with-backoff is needed | Medium — needs a measurement, not a guess, before changing anything |

**Risk:** See per-item ratings above; as a set, Medium overall — none of these are exercised by
the existing 46 FrameProtocol tests or the simulator's happy-path scenarios, so each fix should
land with a new test that reproduces the specific malformed/edge-case input first.

**Validation:** Extend `etc/tests/test_FrameProtocol.cpp` with malformed-input cases (negative
length, split header, backlog-of-wrong-msgId) before changing the corresponding production code,
so each fix can be shown to flip a previously-failing assertion to passing.

---

## Phase 10 — Thread-safety hardening

**Problem summary** (see [Architecture_And_Operations.md §"Concurrency model"](Architecture_And_Operations.md)
for the full thread diagram): the driver runs three threads that share mutable state —
`ADMBAnalyserTask` (acquisition), `ADMBAnalyserLiveDataTask` (live preview), and the EPICS
parameter-callback thread(s) that invoke `writeInt32`/`writeFloat64`/`writeOctet`. The asyn
port lock (`this->lock()`/`this->unlock()`) protects EPICS parameter state, but it does **not**
protect:

- `jg` (`JsonGenerator*`) — written/read from all three threads with no lock around the object
  itself (only around the EPICS parameter side-effects of using it).
- `controlTransport_` / `dataTransport_` / `liveDataTransport_` — replaced with `delete …; new …`
  on reconnect while another thread may be mid-`read()`/`writeRead()` on the old pointer.
- `liveMutex_` — currently scoped only around `connectLiveData()`'s connect call, not around the
  actual use of `liveDataTransport_` in `ADMBAnalyserLiveDataTask`, so it does not fully prevent
  the race it appears to guard against.

**Actions:**
1. Decide and document one rule: *all access to `jg`, and all three transport pointers, must hold
   the relevant mutex (`this->lock()` for `jg` and `controlTransport_`/`dataTransport_`;
   `liveMutex_` for `liveDataTransport_`) for the duration of the call, not just around connect.*
2. Widen `liveMutex_`'s scope so it is held for every `liveDataTransport_->read()` call in
   `ADMBAnalyserLiveDataTask`/`asynLiveDataRead`, not only during `connectLiveData()`.
3. Make transport pointer replacement atomic with respect to readers: acquire the mutex, swap the
   pointer (into a local `std::unique_ptr`/old-pointer variable), release the mutex, delete the
   old pointer outside the lock (avoids holding the lock during `delete`, but still prevents a
   reader from dereferencing a half-destroyed object).
4. After Phase 8.2 converts `jg` to a smart pointer, ensure every thread that dereferences `jg`
   does so while holding `this->lock()` (main driver mutex) — audit `ADMBAcquisitionController.cpp`
   and `ADMBProtocolHandler.cpp` call sites.
5. Add a code comment at the top of `ADMBAnalyser.h` next to `jg`, `controlTransport_`, etc.
   stating the locking rule from step 1, so it isn't silently violated by future changes.

**Risk:** Medium-High — this changes *when* locks are held around I/O, which can introduce new
deadlocks or serialise operations that were previously concurrent (e.g. widening `liveMutex_`
could momentarily block live-data delivery during a control-channel reconnect). Must be validated
with a stress test: run acquisition + live-data streaming simultaneously against the simulator
while repeatedly forcing reconnects (`CONNECT` PV) from a third client, watching for deadlock or
crash.

**Validation:** New test (see Phase 14.4) that exercises concurrent reconnect + live-data read
paths; manual soak test against the simulator for at least the duration of one full Swept-mode
acquisition with live-data enabled throughout.

---

## Phase 11 — Control-flow simplification and de-duplication

**Goal:** Reduce `ADMBAnalyser.cpp`'s `writeInt32`/`writeFloat64`/`writeOctet` (currently ~300–400
lines each with parallel logic) and `ADMBAcquisitionController.cpp`'s mode-dependent branches to
a smaller set of shared helpers, *without changing externally-visible behaviour*.

**Actions (each is a separate, reviewable commit):**
1. Extract the acquisition-blocking / connection-guard preamble common to `writeInt32` and
   `writeFloat64` (params-not-instantiated check, not-connected check, acquiring-mode gate) into
   one shared private method, e.g. `asynStatus checkWriteAllowed(asynUser*, int varIndex, const char *&reasonName)`,
   called from both. `writeOctet` should be audited for the same preamble and included if it
   applies.
2. Extract the repeated "mode == Fixed/Dither/Swept → parameter X is not settable" checks into a
   small static table (`{varIndex, disallowedModes[], errorMessage}`) evaluated once, instead of
   four near-identical `if` blocks per write function. This also directly addresses the
   ADMBParameterManager.cpp comment that "if a new enum param is added, code must be updated in 3
   places" — make the table the single source of truth and have `writeInt32`,
   `ADMBParameterManager::updateParameters`, and `createEAParams` all read from it.
3. Introduce a named constant (e.g. `constexpr int SWEPT_PREIMAGE_SENTINEL = -1033;` — replace
   the placeholder name with whatever the real semantic value is once confirmed against the
   LabVIEW spec) for the magic `-1033`-style sentinel currently repeated across
   `ADMBAcquisitionController.cpp`; add one comment explaining what it represents and why that
   specific value was chosen.
4. Consolidate the duplicated `if (mode == "Fixed" || mode == "FixedTrigd" || mode == "Dither")`
   checks in `initAcquisitionParameters()` and `processNewIndex()` into a single
   `bool isFixedLikeMode(const std::string&)` helper.
5. Replace the repeated 12-line `setIntegerParam(...)` initialization block in the constructor
   with a small table/loop (`{paramIndex, defaultValue}` pairs) — purely mechanical, reduces
   ~70 lines to ~15.
6. In `ADMBParameterManager.cpp`, replace the hand-duplicated `SlitNo` enum-sync block with a call
   to the existing `syncEnumIndex` lambda (already used for `AcqMode`/`LensMode`/`PassEnergy`) so
   there is exactly one implementation of the enum-sync logic instead of two that can silently
   diverge.
7. Consolidate the duplicated mbbo-index to enum-string conversion logic for `AcqMode`/`LensMode`/
   `PassEnergy`/`SlitNo` (currently four near-identical inline blocks inside `writeInt32`) into one
   parameterised helper function.
8. Reduce the parameter-list length of `processNewIndex()` (16 reference parameters) and
   `handleImageDataReading()` (11 reference parameters) by grouping related in/out state into a
   small struct (e.g. `AcquisitionFrameState`) passed by reference, instead of a long list of
   individually-named reference parameters — purely a signature/readability change, the
   underlying logic is untouched.
9. **Flagged for investigation, not an automatic fix:** the "final frame arrives together with
   the completion flag" guard in `processNewIndex()` only prevents premature processing because
   of a surrounding index-comparison check elsewhere in the polling loop. If LabVIEW's completion
   flag and the final frame index ever arrive in the *same* poll, this ordering assumption could
   theoretically let the final frame through one poll earlier than intended. This has **not**
   been confirmed as a reproducible bug — add a dedicated simulator/unit test that forces this
   exact interleaving before deciding whether a fix is needed, rather than changing
   acquisition-completion logic speculatively.

**Risk:** Medium — these are behaviour-preserving by construction, but `writeInt32` in particular
is a large, security/safety-relevant gatekeeper (it is what prevents unsafe parameter writes
during acquisition), so each extraction must be followed by manually re-testing every documented
"parameter cannot be changed during acquisition" and "cannot be changed in mode X" error path.
Item 9 above must not be "fixed" without first reproducing it, per the note there.

**Validation:** Write characterisation tests first if possible (Phase 14 proposes extracting the
gatekeeping logic into a pure, testable function specifically so these rules can be unit tested
instead of re-verified by hand every time). At minimum, manually exercise every row of the
mode-constraint table (Fixed/Swept/Dither × NumSteps/DithSteps/LensMode/PassEnergy/AcqMode) before
and after the refactor and diff the resulting `ADStatusMessage` strings.

---

## Phase 12 — Comments and documentation accuracy pass

**Goal:** Treat the current code as ground truth; fix every comment/docstring that contradicts it,
and add explanations where intent, hardware assumptions, or edge cases are non-obvious. Do **not**
change any logic in this phase — comment-only diffs.

**Specific corrections identified by the audit:**

| Location | Problem | Correction |
|---|---|---|
| `ADMBAnalyser.h`, `totStepsSeeded_` comment | Says "Indicates whether TotSteps has been initially seeded from LabVIEW", but the flag is actually set to `true` inside `initAcquisitionParameters()` *after* the driver computes `totSteps`, not at the moment LabVIEW's raw value is first received | Reword to describe the actual guard: "Set once the driver has computed and pushed the first `totSteps` value for the current connection; used to prevent later idle `GET *` heartbeats from overwriting a value now owned by the acquisition state machine." |
| `ADMBParameterManager.cpp`, comment near the `totSteps` guard | Same inaccuracy, mirrored | Same correction, cross-reference the two locations |
| `ADMBConnectionManager.cpp`, `firstConnect_` guard in `connectData()` | Guard `if (!firstConnect_)` is dead code at the point it is reached during `makeConnection()`, because `firstConnect_` is already `false` by then (set earlier in the call chain) — comment does not mention this | Either fix the dead-code condition (confirm intended behaviour first — this may be a real bug, not just a comment issue; flag for Phase 8/11 follow-up) or, if intentional, document why |
| `ADMBParameterManager.cpp`, value-change detection in `updateParameters()` | Compares the incoming JSON value against the EPICS-cached value and suppresses the update if equal; correct for avoiding redundant PV processing, but if LabVIEW changes a value asynchronously to the same value EPICS already holds, the sync is silently a no-op with no confirmation logged — unclear whether this is by design | Document the intended behaviour explicitly (whichever it turns out to be) after confirming with whoever owns the LabVIEW-side semantics; do **not** change the comparison logic speculatively |
| `ADMBAnalyser.cpp`, block of "moved to X.cpp" comments left after Phase 5 subsystem split | Useful as a one-time migration note but reads as stale boilerplate long-term | Keep a single short pointer comment ("see `ADMBConnectionManager.cpp` for connection-lifecycle methods") rather than one comment per moved function |
| `ADMBAcquisitionController.cpp` line ~308, "Labview bug where frame index is shifted by an entire scan" | No version/reference, can't tell if still applicable to current A1Soft version | Cross-reference README §5.4 quirks table (which already documents this precisely) instead of re-describing it inline; note the A1Soft version this was last verified against (see README header: `v20250227`) |
| `ADMBAnalyser.h` / `ADMBDataProcessor.cpp`, Image32Main-zero workaround comments ("Required as temporary fix…") | Implies imminent removal with no tracking | Point to `documentation/Interface_Improvement_Suggestions.md` item 3, which already tracks this as a LabVIEW-side fix request; state clearly that the C++ workaround must remain until that LabVIEW change ships |
| `documentation/simulator.md` header warning | Says simulator doesn't mirror Swept mode, but the body of the same document describes Swept-mode support in detail (contradicted by the investigation in this audit) | Remove or update the outdated warning banner |
| `ADMBProtocolHandler.cpp`, asymmetric flush-on-error comment (marker check in `asynDataStatsWriteRead` flushes on bad marker, `asynLiveDataRead` does not) | No comment explains the asymmetry | Either make behaviour symmetric or document why the live channel deliberately does not flush (e.g. because losing one live-preview frame is harmless, whereas losing sync on the data channel would corrupt a real acquisition) |
| `ADMBAcquisitionController.cpp`, `handleAbortAfterScan()` | **(Found while validating Phase 6.)** Takes `acquire` and `numScans` by reference but never reads or writes either — the function instead calls `setIntegerParam(ADAcquire, 0)` directly to stop acquisition, bypassing the `acquire` reference the caller passed in. Confirmed by `-Wunused-parameter`. Unclear whether the caller's local `acquire` variable is expected to reflect the stop immediately (in which case this is a real bug, not just an unused parameter) or whether the next poll's `getIntegerParam` read makes it self-correcting | Investigate the caller's use of its local `acquire` variable immediately after calling this function; document the actual (correct) behaviour once confirmed, or fix if the caller does rely on the stale reference |

**Actions:**
1. Apply the corrections in the table above.
2. Sweep every file for comments containing "temporary", "workaround", "HACK", "for now",
   "TODO" and confirm each one still accurately describes current behaviour; cross-reference
   against `documentation/Interface_Improvement_Suggestions.md` (which already tracks the two
   real outstanding LabVIEW-side workarounds) so the C++ comments and that tracking document
   don't drift apart again.
3. Add short header-comment blocks (2–4 lines, not verbose docstrings) to any public method that
   currently has none, focusing on *why* rather than *what* (the "what" is usually obvious from
   the code and the name).

**Risk:** Low — comment-only changes, but review carefully since misreading the *current* logic
while "fixing" a comment could enshrine an incorrect description. Where genuinely unsure what the
code does, prefer flagging it as a question over guessing.

**Validation:** No functional validation needed; a documentation reviewer (or the beamline owner
who knows the LabVIEW side) should sanity-check the corrected explanations, especially the
`firstConnect_` dead-code note and the Image32Main workaround status.

---

## Phase 13 — Obsolete code removal (flagged risk for each deletion)

| Candidate | Evidence | Recommendation | Risk of removal |
|---|---|---|---|
| `JsonGenerator`'s `DATA` command / enum value | `documentation/Interface_Improvement_Suggestions.md` already flags this as present-but-unused by the driver | Confirm no test client or external tool depends on it (check `etc/simulator/real_client.py`, any beamline scripts outside this repo), then remove the enum value and its dispatch branch | **Medium** — cannot fully verify "no external consumer" from within this repo; recommend a deprecation warning log line for one release cycle before deleting outright |
| Duplicated RapidJSON headers in both `ADMBSAnalyserApp/JsonGenerator/` and `ADMBSAnalyserApp/src/rapidjson/` (and again under top-level `include/`) | Confirmed duplication across three locations | Consolidate to a single copy referenced via include path, remove the other two | **Low** — these are vendored third-party headers with no logic differences expected; diff the copies first to be certain before deleting any |
| Commented-out `// std::cout<<"WARNING: enum ... has no values"` in `EAVariable.cpp` | Dead comment masking a real gap (see Phase 8.10) | Re-enable via the Phase 7 logging seam rather than deleting the safeguard | N/A — this is a re-enable, not a deletion |
| `// unsigned int debug_level;` commented line above `int debug_level;` in `ADMBAnalyser.cpp` | Leftover from a prior type change, no explanatory value | Delete | **Low** |
| File-reorganisation trail comments ("moved to X.cpp") — see Phase 12 | Superseded by the one-line pointer comment proposed there | Delete after Phase 12's replacement lands | **Low** |
| Voltage-reapplication workaround (`reapplyVoltages()`) | README §9.3 states this was *already removed* — confirm no residual dead call sites or leftover constants remain anywhere in `ADMBAnalyser.cpp`/`.h` | Grep for any leftover references and delete if found | **Low** (should be a no-op if README is accurate; verify) |
| Hard-coded `dithSteps`/`centreKe` defaults | `documentation/Interface_Improvement_Suggestions.md` states this is already resolved | Same as above — verify no residue | **Low** |
| Free function `writeEnum(asynUser*, ...)` in `ADMBAnalyser.cpp` | **(Found while validating Phase 6.)** This is a free-standing function, not `ADMBAnalyser::writeEnum` — it does not override any asyn virtual method and is never called anywhere in the repo; it always returns `asynSuccess` and does nothing. Confirmed dead by `-Wunused-parameter` triggering on all 5 of its parameters | Confirm no external/downstream consumer expects an exported `writeEnum` symbol (unlikely, since it isn't declared in any header), then delete it | **Low** |

**General rule for this phase:** never delete a workaround for a LabVIEW quirk without first
confirming (a) the corresponding entry in README §5.4 / `Interface_Improvement_Suggestions.md`,
and (b) that the specific A1Soft version in use at the target beamline still exhibits or no
longer exhibits the quirk. Removing a still-needed workaround will reintroduce a silent
data-corruption bug, not a build failure — these are the most dangerous deletions in this plan.

**Validation:** Full test suite plus a real (or simulator) acquisition in every mode after each
removal; do not batch multiple removals into one commit.

---

## Phase 14 — Test coverage audit and additions

### Current coverage (verified)

| Layer | Tested? | How |
|---|---|---|
| `AcquisitionCounters.cpp` (pure scan/step arithmetic) | ✅ 14 tests | `etc/tests/test_AcquisitionCounters.cpp` |
| `EAVariable.cpp` (typed parameter values) | ✅ 44 tests | `etc/tests/test_EAVariable.cpp` |
| `FrameProtocol.cpp` (binary frame parsing) | ✅ 46 tests | `etc/tests/test_FrameProtocol.cpp`, using `MockTransport` |
| `JsonGenerator.cpp` (JSON build/parse) | ✅ 56 tests | `etc/tests/test_JsonGenerator.cpp` |
| `ImageArithmetic.h` (pixel subtraction) | ✅ 8 tests | `etc/tests/test_ImageArithmetic.cpp` |
| Full JSON+binary protocol against a server | ✅ 64 tests | `etc/simulator/test_labview_simulator.py` (drives the simulator directly, not the C++ driver) |
| `ADMBAnalyser.cpp` (`writeInt32`/`writeFloat64`/`writeOctet` gatekeeping) | ❌ none | Requires an EPICS/asyn runtime; not currently unit-testable |
| `ADMBAcquisitionController.cpp` (state machine glue, as opposed to the already-tested `AcquisitionCounters`) | ❌ none | Same — tightly coupled to `ADDriver`/asyn |
| `ADMBConnectionManager.cpp` (connect/reconnect/heartbeat) | ❌ none | Same |
| `ADMBParameterManager.cpp` (`updateParameters` sync logic, enum-list handling) | ❌ none | Same |
| `AsynTransport.cpp` | ❌ none (by design — it's the thin adapter `ITransport` exists to let you swap out) | N/A |
| End-to-end: real IOC + simulator, full acquisition cycle | ⚠️ Manual only | No automated harness currently runs the compiled driver against the simulator |

### Gaps and proposed additions, ordered by value/effort

1. **End-to-end IOC-vs-simulator smoke test (highest value).** Add a script
   (`etc/tests/run_ioc_simulator_smoketest.sh` or a `pytest` test under `etc/simulator/`) that:
   starts `labview_simulator.py`, starts the example IOC (`iocs/example`), uses `caput`/`caget`
   (or `pyepics`) to run one full acquisition in each of Fixed/Swept/Dither mode plus one
   multi-image sequence, and asserts final PV values (`CompletedScans_RBV`, image dimensions,
   `ADStatus`) are correct. This is the only way to regression-test
   `ADMBAcquisitionController`/`ADMBConnectionManager`/`ADMBParameterManager` short of manual
   testing, and it directly protects every phase above that touches those files.
2. **Extract and unit-test the `writeInt32` mode-constraint table** proposed in Phase 11.2. Once
   the "which parameters are blocked in which mode/acquisition-state" logic is a pure data
   table + pure lookup function, it can be tested directly (36+ combinations: 3 modes × 12
   parameters × acquiring/idle) without any EPICS dependency — closing the biggest coverage gap
   in the plan with the least effort, *if* Phase 11 has landed first.
3. **`FrameProtocol` edge cases not yet covered**, directly exercising the Phase 9 findings
   (verify against existing 46 tests and add if missing): a partial-header read that arrives in
   two `read()` calls (the analysis found the function does not retry — add a test asserting the
   current behaviour, whatever it is decided to be after Phase 9, so the behaviour is locked in);
   negative `len1`/`len2` fields from a malformed frame (Phase 9.1); a body length that doesn't
   match the declared width×height (Phase 9.2); the "all frames in backlog have wrong msgId"
   pathological case from the stale-frame filter (assert the function terminates in bounded time,
   does not hang — Phase 9.5).
4. **Concurrency test for Phase 10.** A test (can live in `etc/tests` using `MockTransport` plus
   real `epicsThread`/`epicsMutex` primitives, or a small standalone harness) that spins up two
   threads hammering `read()`/reconnect on a shared transport pointer under
   `-fsanitize=thread`/`-fsanitize=address` to catch the races Phase 10 aims to fix. Even a
   best-effort stress test (run for N seconds, assert no crash) is valuable given there's no
   existing concurrency coverage at all.
5. **`EAVariable` boundary/failure cases not yet covered**: out-of-range initial enum value
   (exercises the `std::out_of_range` risk in Phase 8.9); `EAInt`/`EADouble` random-value
   generation with `max == min` (Phase 8's zero-width-range crash risk, if not already fixed);
   malformed numeric strings passed to `setValue(std::string)`.
6. **Simulator-side fault injection**, extending `labview_simulator.py`/`test_labview_simulator.py`:
   deliberately drop/delay the control-channel connection mid-command, send a corrupt marker,
   send a truncated frame body, send out-of-order `id` values — then verify the driver
   recovers (reconnects, logs at the correct level per Phase 7, does not crash) rather than only
   testing the simulator's own correctness in isolation.
7. **Coverage reporting.** Add `--coverage`/`gcov` (or `llvm-cov`) output to the `etc/tests`
   Makefile so numeric coverage of the testable layers can be tracked over time, and wire
   `pytest --cov` (already available per `documentation/simulator.md`) into a single combined
   report.

**Risk:** Low — test additions are additive and do not change production code (aside from the
Phase 11 extraction that #2 depends on).

---

## Phase 15 — Feature and robustness improvements (longer-term, prioritised)

These go beyond "fix what's there" into "make it better"; each is independent and can be
scheduled after Phases 6–14 land. Ordered roughly by impact/effort ratio.

1. **Configurable timeouts and bounded retries.** `WRITEREAD_TIMEOUT`, `LABVIEW_STANDBY_TIMEOUT_MS`,
   `ACQ_STATS_POLL_INTERVAL`, and the `FrameProtocol` follow-up-read timeout/attempt-count are all
   compile-time constants. Expose the most operationally relevant ones (control-channel timeout,
   standby-wait timeout) as EPICS parameters or `ADMBAnalyserConfig()` constructor arguments so a
   slow/loaded LabVIEW host can be tuned without a rebuild.
2. **Parameter sanity/range validation at the write boundary.** Several EA parameters
   (`StartX/EndX/StartY/EndY`, `NumSteps`, `StepSize`) are validated by LabVIEW but not by the
   driver before sending; add local range checks (reusing the `EAInt`/`EADouble` min/max already
   stored in `EAVariable`) so obviously-invalid writes are rejected with a clear EPICS error
   *before* a network round trip, rather than relying entirely on LabVIEW's `ERROR` response.
3. **Structured / correlation-friendly logging.** Extend the Phase 7 logging macro to optionally
   emit key=value pairs (e.g. `evt=connect port=data status=ok latency_ms=12`) so log lines can be
   grepped/ingested by log-aggregation tooling, without breaking the existing human-readable
   format for interactive debugging (e.g. behind a compile-time or runtime flag).
4. **Observability: expose acquisition health as PVs.** e.g. a `LastFrameLatency_RBV`, a rolling
   count of stuck-sentinel watchdog triggers, and a reconnect counter — useful both for the
   control-room operator and for automated alerting, and cheap to add given the counters already
   exist internally (Phases 8-10 will have made their lifetimes and locking clear).
5. **Graceful shutdown / resource cleanup on IOC exit.** Currently there is no explicit shutdown
   hook that stops the two background threads and closes sockets cleanly; add an
   `epicsAtExit`/`iocShutdown` hook so `ADMBAnalyserTask`/`ADMBAnalyserLiveDataTask` exit their
   loops and connections are closed deterministically instead of relying on process termination.
6. **Thread-safety documentation as code, not just comments.** Once Phase 10 lands, consider a thin
   RAII lock-guard wrapper (`DriverLockGuard`, `LiveDataLockGuard`) instead of bare
   `this->lock()`/`this->unlock()` pairs, so a missed `unlock()` on an early return is caught by
   the type system (destructor-based unlock) rather than by code review.
7. **Async/non-blocking reconnect.** Today, a lost connection is detected and re-established
   synchronously inside the polling loop (with a hard-coded `sleep(1)`), which stalls the
   acquisition thread. Consider a dedicated reconnect watcher thread or asyn's own
   auto-connect/retry facilities so reconnection does not block frame polling for other,
   still-healthy channels.
8. **Performance: avoid double string search per command.** Already noted in README §9.4 — replace
   the two `std::string::find("{\"cmd\":\"GET\"}")` calls in `asynWriteRead` with a direct enum
   comparison on `jg->cmd`.
9. **CI integration.** No CI pipeline currently runs `etc/tests` or the simulator regression suite
   automatically (confirmed: no `.github/workflows`, `.gitlab-ci.yml`, or `Jenkinsfile` in this
   repo). Since both suites are already fast, headless, and dependency-light, wiring them into
   whatever CI system Diamond uses for EPICS support modules would catch regressions from every
   phase above automatically going forward — recommended as the very first "feature" item once
   the phases above stabilise.

---

## Summary checklist (tick off as each phase is approved and merged)

- [x] Phase 6 — Safety net (warnings, sanitizer build, baseline tag) — done 2026-09-30, see
      [phase6_baseline_test_output.txt](phase6_baseline_test_output.txt); tagging still pending
      explicit confirmation
- [ ] Phase 7 — Logging policy standardisation
- [ ] Phase 8 — Memory-safety / resource-cleanup fixes (18 sub-items, esp. 8.6, 8.11, 8.18 first)
- [ ] Phase 9 — Protocol and transport robustness (12 sub-items; new findings not in README §9.4)
- [ ] Phase 10 — Thread-safety hardening
- [ ] Phase 11 — Control-flow de-duplication
- [ ] Phase 12 — Comment/documentation accuracy pass
- [ ] Phase 13 — Obsolete code removal (each deletion individually risk-assessed)
- [ ] Phase 14 — Test coverage additions (end-to-end smoke test first)
- [ ] Phase 15 — Feature/robustness improvements (CI integration recommended first)
