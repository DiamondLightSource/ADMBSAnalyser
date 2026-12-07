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

**Status: done (2026-09-30).** Summary:
- Audited all 305 `DEBUG(n, …)` calls across the 6 subsystem files + `ADMBAnalyser.h`
  (`FrameProtocol.cpp`'s separate `FP_DEBUG` macro is out of scope for this phase — it already
  has its own issue tracked in Phase 9.6).
- Collapsed all 16 level-6 calls to level 5 (`ADMBConnectionManager.cpp`, `ADMBDataProcessor.cpp`,
  `ADMBParameterManager.cpp`).
- Fixed 16 function-entry `"... has been called."` trace messages that were at level 3 instead of
  the policy's level 5 (10 in `ADMBProtocolHandler.cpp`, 5 in `ADMBConnectionManager.cpp`, 2 in
  `ADMBDataProcessor.cpp`; one further "called, timeout=…" entry trace in
  `ADMBConnectionManager.cpp::waitForLabViewStandby` was included for consistency).
- Fixed 8 severity-label mismatches: two `ADMBDataProcessor.cpp::validateImageSize()` messages
  said `"WARNING:"` but were logged at level 0 — these describe an auto-corrected, handled
  condition, so the **level** was changed to 1 (text was already correct). The other six
  (`ADMBDataProcessor.cpp`'s "could not set X to safe value" fallback-failure messages, and
  `ADMBParameterManager.cpp`'s "param type not recognised"/"param … not found" messages) describe
  genuine unhandled failures correctly logged at level 0 — these had their **text** corrected from
  `"WARNING:"` to `"ERROR:"` to match.
- Reclassified 25 messages from level 1 (WARNING) to level 2 (INFO) where the message described a
  routine, expected lifecycle step (e.g. `"Starting acquisition..."`, `"Connection Success, using
  port …"`, `"ADMBAnalyserTask running..."`) rather than an unexpected-but-handled condition. Left
  genuine warnings (blocked writes, LabVIEW quirk recovery, aborts, implausible-value guards) at
  level 1.
- **Revisited the level-0 acquisition start/end outcome summary lines** in
  `ADMBAcquisitionController.cpp` (added deliberately and recently by commit `0da604c`, "Add
  level-0 acquisition start/end summary log messages"). On reflection this was split more
  precisely rather than treated as one blanket exception:
  - The **failure** summaries (`"Acquisition failed: mode=…"`, `"Acquisition failed to start:
    mode=…"`) already correctly matched the ERROR/CRITICAL policy as-is — no exception was ever
    needed for these, they genuinely are error conditions. Left unchanged at level 0.
  - The **non-error outcome** summaries (`"Acquisition succeeded: mode=…"`, `"Acquisition
    partially succeeded: mode=…"` (abort-after-scan), `"Acquisition started: mode=…"`) do not
    describe errors and were moved to level 2 (INFO), matching the policy table's own
    "acquisition started/stopped" example with no exception required.
  - Since this means these events are no longer visible at the previous production default of
    `debugLevel=0`, the recommended production default has been changed to **`debugLevel=2`**
    (documented in the `ADMBAnalyser.h` policy comment and `README.md`'s IOC Startup section).
    At level 2, operators see errors, warnings, and all key lifecycle events (acquisition
    outcomes, connect/disconnect, mode changes) without the high-volume per-operation/per-poll
    detail of levels 3-5 — a better default than the old "errors only" for routine operation.
  - This removes the "deliberate exception" from the policy entirely: level 0 is now purely
    ERROR/CRITICAL with no carve-outs, which is simpler to reason about and matches Phase 7's
    goal of eliminating inconsistencies rather than documenting around them.
- **Did not** do an exhaustive line-by-line audit of every level 2/3/4 boundary (that's roughly
  150 remaining call sites) — this pass focused on the clearest, highest-impact
  policy violations (severity mislabeling, entry-trace consistency, false-WARNING downgrades,
  the level-6 elimination). A deeper pass on the 2/3/4 boundary could be a future follow-up but
  was judged disproportionate to its value for this phase.
- Added the policy table as a comment above the `DEBUG` macro in `ADMBAnalyser.h`, and a
  one-line pointer to it in `README.md`'s IOC Startup section.
- Added an `EAVariable::setErrorLogCallback()` seam: `declareError()` and `EAEnum::setValue`'s
  raw `std::cout` error path now route through it when set; `ADMBAnalyser.cpp::set_debug_level()`
  registers a callback that forwards to `DEBUG(0, …)`. `EAVariable.cpp` still has zero EPICS
  dependency (falls back to `std::cout` if the callback was never set, e.g. under `etc/tests`) —
  confirmed `test_EAVariable`/`test_JsonGenerator` still build and all 249/184 checks still pass.
- Rebuilt the full driver (0 warnings, 0 errors) and reran `etc/tests` (783/783 checks passed).
- Noted but **not fixed** (out of this phase's scope, left as-is): `EAVariable.h`'s self-include
  and the non-virtual destructor (Phase 8.13/8.18) were touched only minimally (adding the new
  callback member next to existing members) — no unrelated cleanup was bundled in.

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

**Status: done (2026-10-31).** Before implementing anything, re-verified every item against the
current code — a month had passed since this table was written, and several items turned out to
already be resolved or based on stale assumptions. Re-checking first avoided redoing work and
one outright incorrect fix:
- **8.8 — already resolved, no action taken.** `EAEnum::setValue(int)` already has an
  `if (v < 0) return 1;` guard before the unsigned cast, so by the time `value = v` executes `v`
  is guaranteed non-negative — storing `v` vs. the validated `u_v` makes no practical difference.
  The original finding was based on a stale read of this function.
- **8.11 — already resolved, no action taken.** The `liveDataCallback()`/`dataCallback()` flip
  loops already copy the full row (`(i+1)*width*dataSize`); searched the entire git history for
  the buggy `width - 1` pattern and it was fixed by a much older commit, predating even the
  `pre-phase6-baseline` tag. README §9.4 had simply never been updated to remove this item —
  corrected there too (see below).
- **8.12 — already resolved, no action taken.** No 8-byte debug loop exists anywhere in
  `ADMBDataProcessor.cpp`; likely removed during the original Phase 5 subsystem split.
- **8.1 / 8.7 — fixed together.** `energy_scale`/`lens_scale` changed from `calloc()`'d raw
  `double*` to `std::vector<double>` members in `ADMBAnalyser.h`; sized via `.assign()` in the
  constructor. This resolves the leak (vectors are always destructed, including on any
  constructor early-return) and, as a side effect, fixes a latent bug in `setEnergyScales()`
  where `memset(ptr, 0, MAX_ENERGY_SCALE)` zeroed only `MAX_ENERGY_SCALE` *bytes* instead of
  `MAX_ENERGY_SCALE` *doubles* — replaced with `std::fill()` over the whole vector.
- **8.2 — finding corrected, fixed anyway for consistency.** Re-reading `makeConnection()` showed
  `jg = new JsonGenerator()` only ever executes inside `if (firstConnect_)`, and `firstConnect_`
  is set `true` once (constructor) and `false` once, never reset — so `jg` is allocated exactly
  once per driver instance, not once per reconnect. **There is no leak.** Converted `jg` to
  `std::unique_ptr<JsonGenerator>` anyway (`jg.reset(new JsonGenerator())` — `std::make_unique`
  isn't available under `-std=c++11`) purely for RAII consistency with the rest of this phase;
  all existing `jg->...` call sites are unaffected since `unique_ptr` supports `->` transparently.
- **8.3 — fixed.** `substract_images()` now returns `std::vector<char>` instead of a raw
  `new[]`'d pointer; the single call site in `dataCallback()` no longer needs a manual `delete[]`.
- **8.4 — fixed.** `connect()` now calls `pasynCommonSyncIO->disconnect(tmp)` to release the
  temporary `asynUser` once the forced-reconnect sequence no longer needs it.
- **8.5 — fixed.** `asynWriteRead()` now guards the null-terminator write:
  `if (nread < replyArray.size()) replyArray[nread] = '\0'; else replyArray.back() = '\0';`.
- **8.6 — fixed, and the scope was much larger than originally scoped.** The plan only named
  `writeInt32`/`writeFloat64`/`setMBSValue` in `ADMBAnalyser.cpp`, but a full-codebase grep found
  **20** occurrences of the unsafe `sprintf(cmd, jsonOut.c_str())` pattern across
  `ADMBAnalyser.cpp` (13), `ADMBAcquisitionController.cpp` (6) and `ADMBParameterManager.cpp` (1).
  All 20 converted to `snprintf(cmd, sizeof(cmd), "%s", jsonOut.c_str())` (confirmed `cmd` is a
  true local `char cmd[EA_MAX_STRING]` array at every site, so `sizeof(cmd)` is correct).
- **8.9 — fixed.** `EAEnum::getStringValue()` now bounds-checks `value` against
  `allowed_values.size()` and returns a safe default (routed through `declareError()`, so it's
  visible in the log) instead of letting `std::vector::at()` throw `std::out_of_range` — which,
  uncaught inside an EPICS driver callback, would have terminated the IOC.
- **8.10 — fixed.** The commented-out empty-enum warning now goes through `declareError()`
  (using the Phase 7 logging seam) instead of being permanently silenced.
- **8.13 — fixed.** Removed the self-`#include "EAVariable.h"` line from `EAVariable.h`.
- **8.14 / 8.15 — fixed.** `EAInt::getRandomValidValue()`/`setRandomValue()` now guard
  `max <= min` (returns `min` instead of computing `rand() % 0`). `EADouble`'s equivalents were
  rewritten with pure floating-point arithmetic (`min + (max-min) * rand()/RAND_MAX`) instead of
  the broken int-cast-and-modulo approach, so generated values can no longer fall outside
  `[min, max]`.
- **8.16 — fixed.** The manually-managed `char* enumStrings[]` cleanup loop in
  `ADMBParameterManager.cpp` now owns each `epicsStrDup`'d string via
  `std::unique_ptr<char, void(*)(void*)>` (deleter `&free`), so cleanup happens automatically
  regardless of control flow — the manual `free()` loop after `doCallbacksEnum()` is gone.
- **8.17 — fixed.** All three `connect()`/`connectData()`/`connectLiveData()` transport-pointer
  replacements now construct the new `AsynTransport` into a local variable first and only then
  `delete` the old pointer and assign — a failed allocation can no longer leave the member
  permanently null with the old (working) transport already destroyed.
- **8.18 — fixed.** `~EAVariable()` is now `virtual` (all derived destructors become implicitly
  virtual too, no changes needed there). This eliminated all 4 `-Wdelete-non-virtual-dtor`
  warnings previously seen in `etc/tests` — confirmed by rebuilding before/after.
- Updated `README.md` §9.4 ("Remaining known issues") to match reality: most of its items were
  already resolved (some well before this phase started) and the list had simply never been
  updated; only the RapidJSON header duplication remains genuinely open there.
- Rebuilt the full driver (0 warnings, 0 errors) and reran `etc/tests` (783/783 checks passed,
  and the 4 non-virtual-destructor warnings are now gone from the test build output too).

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

**Status: done (2026-10-31).** Re-verified every item against the current code before changing
anything, same discipline as Phase 8 — one item (9.4) turned out to be moot, and one planned fix
(9.5) was caught by its own new test as actively unsafe and reverted before being shipped:
- **9.1 / 9.2 — fixed.** Added `validateBodyLength()`, applied to both data-frame bodies
  (`readFrameBodies()`) and the live-frame body (`readLiveFrame()`): rejects negative lengths,
  lengths over a 64 MB sanity ceiling, and positive-but-implausible lengths that don't match
  `width*height*4`. New `DataFrame`/`LiveFrame::InvalidBodyLength` status. Wired into
  `asynDataWriteRead()`/`asynLiveDataRead()` to trigger the same `flushData()`/`flushLiveData()`
  resync already used for `InvalidMarker` — the length field being wrong means there is no way to
  know how many bytes to drain otherwise, so this is the same class of recovery, not a new one.
  Added tests for negative, implausibly-large, and dimension-mismatched lengths on both channels;
  fixed three *existing* test fixtures whose header dimensions/lengths were already inconsistent
  but had never been validated before (one of which, `test_Data_NegativeLen1TreatedAsZeroBody`,
  explicitly asserted the old buggy behaviour by name — renamed and rewritten to assert the fix).
- **9.3 — fixed.** `readOneHeader()` now accumulates a 44-byte header across up to 6 reads
  instead of returning `PartialHeader` on the first short read. Added `MockTransport::
  setMaxBytesPerRead()` to `etc/tests/MockTransport.h` (previously every mock read satisfied the
  full request if enough bytes were queued, so fragmentation couldn't be simulated at all) and a
  new test that forces the header across 5 reads.
- **9.4 — found moot, no action taken.** Re-reading `readLiveFrame()` showed it does *not* share
  the zero-dim-placeholder logic with `readDataFrame()`/`readOneDataFrame()` at all — it has its
  own independent, simpler read path with no placeholder handling. The described "shared check"
  does not exist in the current code (possibly true of an older version; not of this one).
- **9.5 — investigated, reverted, documented as not safely fixable with this transport
  abstraction.** Implemented the planned fix (check msgId right after the header and skip the
  body read entirely for a stale frame) and it immediately broke
  `test_Data_StaleMsgIdDiscardedUntilMatch`: on a stream transport (TCP), a stale frame's body
  bytes are still sitting in the stream and *must* be read (even if then discarded) to keep the
  next header-read aligned — skipping them desynchronises every subsequent read. The "wasteful"
  full read the item described is therefore necessary for correctness, not a true inefficiency.
  Reverted to the original full-read-then-check behaviour and added a code comment explaining why,
  so this isn't rediscovered and reattempted later. No API change remains from this item.
- **9.6 — fixed.** `FP_DEBUG`'s timestamp formatting now uses `localtime_r` instead of
  `std::localtime`, removing the data race between the acquisition and live-data threads.
- **9.7 — fixed.** `AsynTransport`'s constructor now asserts `pUser_ != nullptr`.
- **9.8 — fixed.** `AsynTransport::read()`/`writeRead()` now log a non-zero `eomReason` at DEBUG
  level 3 instead of silently discarding it (required adding `ADMBAnalyser.h`/`<iostream>` to this
  file for the `DEBUG()` macro — safe since `AsynTransport.cpp` is never compiled into `etc/tests`).
- **9.9 — documented, not widened.** Added a comment on `TransportStatus` explaining the
  collapsed-error limitation and why it isn't being widened now (the only two callers already
  treat all such errors identically — flush/reconnect — so there is no behavioural benefit yet,
  and widening would require touching `MockTransport` and every caller for no immediate gain).
- **9.10 — fixed.** Added a `firstReplySeen_` member to `ADMBAnalyser`; `tryWriteReadCommand()`
  now only exempts a reply from the out-of-order check on the very first reply ever processed,
  not every time the reply id happens to be 0.
- **9.11 — fixed.** `flushLiveData()` now sleeps 0.01s between poll reads, matching `flushData()`,
  instead of busy-spinning at 100% of one core while draining a backlog.
- **9.12 — characterised (not fixed), per the plan's own instruction not to guess.** Read asyn's
  `drvAsynIPPort.c` (`/dls_sw/prod/.../asyn/4-41dls2/asyn/drvAsynSerial/drvAsynIPPort.c`) directly:
  the TCP `connect()` syscall is made with no `select()`/`poll()` wrapper and no non-blocking
  handling — `pasynUser->timeout` (and the `waitConnect(0.5)` calls in `connect()`) only bound
  *subsequent* reads/writes, never the initial connect. Confirmed, not assumed: a routable-but-
  unresponsive LabVIEW host can block the connect call for the OS's default TCP connect timeout
  (tens of seconds to minutes), not 0.5s. Documented this clearly at the call site; an actual fix
  needs either patching vendored asyn (out of scope) or a bounded-connect wrapper thread — too
  large a change to attempt speculatively here, added to the Phase 15 feature backlog instead.
- Rebuilt the full driver (0 warnings, 0 errors), reran `etc/tests` (all suites passing,
  `test_FrameProtocol` now 127 checks across 5 new/updated tests) and the simulator's 72 pytest
  cases.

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

**Status: done (2026-10-31), with one deliberately out-of-scope gap and one gap deferred to a
later phase.**
- **Transport-pointer races — fixed.** Added a minimal RAII guard, `EpicsMutexGuard` (locks on
  construction, unlocks on destruction, non-copyable), in `ADMBAnalyser.h`. Added two new mutexes,
  `controlMutex_` and `dataMutex_`, alongside the pre-existing `liveMutex_` — one per transport
  pointer. Every production function that dereferences, replaces, or deletes
  `controlTransport_`/`dataTransport_`/`liveDataTransport_` now holds the matching mutex for the
  full duration of that use (verified by an exhaustive workspace grep for all three pointer names,
  not just the functions already suspected): `connect()`/`connectData()`/`connectLiveData()`/
  `disconnect()` (`ADMBConnectionManager.cpp`), `asynWriteRead()`/`flushData()`/`flushLiveData()`/
  `asynDataStatsWriteRead()`/`asynDataWriteRead()`/`asynLiveDataRead()` (`ADMBProtocolHandler.cpp`),
  and `~ADMBAnalyser()`'s three deletes (`ADMBAnalyser.cpp`), which were the one remaining
  unguarded call site. `connectLiveData()` was restructured so its `EpicsMutexGuard` spans the
  connect/reconnect/pointer-swap sequence as one block, with `flushLiveData()` called
  (deliberately) just after the guard closes, since it takes `liveMutex_` itself.
- **Lock-order inversion found and fixed during review, not part of the original plan item.**
  While verifying the above, found that `asynDataStatsWriteRead()`/`asynDataWriteRead()` each did
  `this->unlock(); <I/O>; this->lock();` *nested inside* their new `dataMutex_` guard. Because
  `connectData()`/`disconnect()` may be entered with the asyn port lock already held (EPICS
  parameter-write convention) and then take `dataMutex_` nested inside *that*, the two paths had
  opposite lock orders — a classic circular-wait deadlock risk (acquisition thread: holds
  `dataMutex_`, blocks reacquiring the port lock; a concurrent reconnect/disconnect: holds the
  port lock, blocks acquiring `dataMutex_`). Fixed by moving the port-lock release to *before*
  taking `dataMutex_` and the reacquire to *after* releasing it, matching the pattern
  `asynLiveDataRead()` already used correctly. Documented the required invariant in a new comment
  block in `ADMBAnalyser.h` next to the transport-pointer declarations so it isn't reintroduced.
  `asynWriteRead()`/connect\*()/`disconnect()` don't have this problem since none of them release
  the port lock while holding a channel mutex, so the port lock is consistently outermost there.
- **`jg`'s internal counter race — documented, deliberately not fixed.** Added a `NOTE` comment on
  the `jg` member in `ADMBAnalyser.h`: `jg`'s own command/reply index counters are touched at ~20
  call sites before the result reaches `asynWriteRead()` (the only function that locks
  `controlMutex_` around `jg` use), so two threads building commands concurrently could interleave.
  Judged out of scope for this phase: the realistic failure mode is a benign "reply out of order"
  (already handled by Phase 9.10's `firstReplySeen_` fix), not a crash or corruption, and closing
  it properly needs routing every call site through one lock-build-send-parse helper — a larger
  refactor than this phase's scope, not a quick patch.
- **Concurrent-reconnect stress test (Phase 14.4) — not written in this phase.** `etc/tests` links
  neither EPICS nor asyn, so a test exercising the real `epicsMutexCreate`/`EpicsMutexGuard`/
  `ADMBConnectionManager.cpp`/`ADMBProtocolHandler.cpp` code under concurrent threads would need a
  built IOC (or a new EPICS-linked test target), which is Phase 14's job, not Phase 10's. Validated
  instead by: (1) a full rebuild (0 warnings, 0 errors) and `etc/tests` run (all suites still
  passing, unaffected since they don't compile the changed files), and (2) a manual, line-by-line
  lock-order review of every function touching `controlMutex_`/`dataMutex_`/`liveMutex_` and the
  asyn port lock together, tracing all call sites to confirm no two threads can acquire the two
  locks in opposite orders (documented above). An actual multi-thread soak test against the
  simulator (acquisition + live-data + repeated `CONNECT` toggling from a third client) was not run
  in this sandbox and remains a recommended follow-up before/alongside Phase 14.4.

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

**Status: done (2026-10-31), with two items intentionally not force-fitted and one deferred.**
Re-verified every item against the current code first, same discipline as prior phases — several
turned out to need a different shape than described, or didn't apply at all:
- **9.1-style re-check: item 7's "four near-identical inline blocks" — already one block, not
  four.** `writeInt32`'s `AcqMode`/`LensMode`/`PassEnergy`/`SlitNo` handling was already a single
  shared code path selecting the list param via a ternary, not four duplicated blocks. The actual
  duplication found was between that block and `readEnum()`'s independent re-implementation of the
  same "list param -> comma-split" logic, plus a third copy inside
  `ADMBParameterManager::updateParameters()`. Added two small shared helpers,
  `enumListParamIndex(varIndex)` and `splitCommaList(str)`, and routed all three call sites (plus
  `syncEnumIndex`, see below) through them.
- **6 — fixed.** `SlitNo`'s hand-duplicated enum-sync block in `ADMBParameterManager.cpp` now
  calls `syncEnumIndex(SlitNo, SlitNoList)` like the other three enums, instead of repeating the
  lambda's body inline. `syncEnumIndex` itself was also simplified to use the new
  `splitCommaList()` + `std::find()` instead of its own hand-rolled comma-split-and-match loop.
- **The "if a new enum param is added, code must be updated in 3 places" comment this item cites
  does not exist anywhere in the current code** (grepped for it and close variants — not found;
  possibly from an earlier draft or a different file). The underlying concern is still real and
  was reduced by the `enumListParamIndex()`/`splitCommaList()` consolidation above, which cut the
  places that re-implement "enum param -> list param -> parsed choices" from three independent
  copies to one. `createEAParams()` (which creates the `EAVariable` objects themselves from the
  JSON parameter definitions) was deliberately left out of this consolidation: its job is
  different enough (constructing typed variables, not parsing choice lists) that folding it into
  the same helper would be a larger, separate change for unclear benefit.
- **3 — fixed.** Added `SWEPT_INIT_SENTINEL` (`ADMBAnalyser.h`) replacing all 7 `-1033` literals in
  `ADMBAcquisitionController.cpp` (code and comments); confirmed its meaning first ("hardcoded in
  LabVIEW to signal swept-scan-not-yet-started") rather than inventing one.
- **4 — fixed.** Added a file-local `isFixedLikeMode(mode)` helper (`ADMBAcquisitionController.cpp`)
  and replaced all 6 call sites that tested mode membership (both the explicit
  `mode == "Fixed" || mode == "FixedTrigd" || mode == "Dither"` form and the equivalent
  `mode != "Swept"` form) with it. One call site (`handleAbortAfterScan`) used the logically
  equivalent but more convoluted `A || (!A && B)` form; simplified to `A || B` using the standard
  boolean identity (same truth table, verified by hand) while introducing the helper.
- **5 — fixed.** The constructor's ~20 repeated `setIntegerParam(X, 0)`/`setDoubleParam(X, 0.0)`
  lines replaced with two small arrays (`zeroIntParams`/`zeroDoubleParams`) and a loop over each;
  `NDColorMode`/`NDDataType`/`NDArrayCallbacks` (ADCore base-class params with non-zero/non-generic
  values) were deliberately left as individual calls since they don't fit the "all default to
  zero" pattern.
- **2 — fixed, narrower than literally described but same effect.** The repeated
  `if (mode == "Fixed") { if (varIndex == X) {...return asynError;} ... }` chains in both
  `writeInt32` and `writeFloat64` (10 param/mode combinations total) are now one table,
  `ModeRestriction[]`, built fresh per call inside a new `paramRestrictedInMode()` helper (the
  table can't be a file-scope `static const` because `NumSteps`/`DithSteps`/`StepSize`/`StartKE`/
  `EndKE` are asyn parameter indices assigned at runtime by `createParam()`, not compile-time
  constants — confirmed by an initial build failure when this was first tried as a global). Every
  one of the 10 original `ADStatusMessage` strings was hand-verified character-for-character
  against the generated text before and after, since there is no live-IOC test harness in this
  sandbox to exercise `writeInt32`/`writeFloat64` directly (they require real EPICS/asyn — see
  Phase 14).
- **1 — investigated, deliberately not force-unified.** Compared `writeInt32`'s and
  `writeFloat64`'s "not yet instantiated" guards and "acquiring" gates line by line. The
  "not instantiated" guards are *not* actually identical: `writeInt32` special-cases
  `ADMBAnalyserConnect_` to still allow a reconnect attempt; `writeFloat64` has no equivalent
  (there is no float "Connect" parameter), so it unconditionally returns `asynSuccess`. The
  "acquiring" gates are substantively different business rules, not just differently-named copies
  of the same logic: `writeInt32` only allows `NumScans`/`ADNumExposures` writes during
  acquisition (with extra race-avoidance validation); `writeFloat64` allows a different, larger
  set (`ADAcquireTime`/`CentreKE`/`DeflX`/`DeflY`) but only in Fixed/FixedTrigd modes. Forcing
  these into one shared function would mean either a generalised parameter/mode/rule table (which
  is really item 2's job, already done above for the simpler mode-restriction rules) or a
  flag-riddled function that is harder to follow than the two current ones. Concluded that a
  full merge is not a safe, low-risk, behaviour-preserving change as described, and did not
  attempt it speculatively — consistent with the Risk/Validation notes above, which call out that
  there is no automated way to verify behaviour-preservation here.
- **8 — not attempted in this phase; deferred.** Confirmed the current signature sizes:
  `processNewIndex()` has 19 parameters (11 by-reference) and `handleImageDataReading()` has 11
  (matching the plan's estimate once counted the same way). A struct-based refactor here touches
  the single most safety-critical part of the codebase (the acquisition state machine's main
  `while(1)` loop in `ADMBAnalyserTask()`) with no automated test coverage for this exact call
  path (it needs real EPICS/asyn — see Phase 14) to catch a subtle mistake. Given the high
  verification burden relative to the "readability only" benefit, and consistent with this
  project's discipline of not making speculative changes to acquisition-critical logic without a
  way to verify behaviour-preservation, this is deferred rather than rushed. Recommended as a
  good candidate to revisit once Phase 14 provides an EPICS-linked test harness for
  `ADMBAcquisitionController.cpp`.
- **9 — investigated, confirmed as a real theoretical gap, not fixed.** Re-read `processNewIndex()`
  and confirmed the described ordering assumption exists as stated: the "final frame index visible
  but completion flag not ready" guard relies on an interleaving that has not been proven
  impossible. No reproduction was attempted (per the item's own instruction not to guess), and no
  fix was made. Adding a dedicated test for this requires either a simulator-driven, timing-precise
  interleaving test or a unit test with direct access to `processNewIndex()` — both need the
  EPICS-linked test harness Phase 14 is building; tracked there rather than invented ad hoc here.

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

**Status: done (2026-10-31).** Comment-only changes; re-verified every claim against current code
before writing anything, and re-read the actual logic (not just the old comment) for each item.
Two of the ten table rows turned out to describe something different from what current code
does — documented accurately rather than forcing the plan's original description:
- **`totStepsSeeded_` — fixed, one of two locations.** The one-line member comment in
  `ADMBAnalyser.h` was indeed stale as described; reworded to describe the actual guard.
  `ADMBParameterManager.cpp`'s comment at the point of use was already accurate (not stale) —
  no change needed there; confirmed by reading both side by side.
- **`firstConnect_` guard in `connectData()` — investigated, found NOT dead code (plan was
  wrong).** Traced every call site: `makeConnection()` calls `connect()`, `connectData()`, then
  `connectLiveData()` *before* setting `firstConnect_ = false`, so on the very first connection
  the guard is correctly skipped (matches `connect()`'s own comment). But `connectData()` is
  *also* called directly from `startAcquisition()` (to force a fresh TCP session before every
  START) — at that point `firstConnect_` has long since been `false`, so the guard legitimately
  runs there. Two call paths, two different (both correct) outcomes — not dead code. Added a
  comment explaining this at `connectData()`'s guard (which previously had none at all, unlike
  `connect()`'s detailed one) and the equivalent one in `connectLiveData()`.
- **`updateParameters()` value-change no-op — documented as asked, not changed.** Added a comment
  stating plainly what happens today (silent no-op, no log line, indistinguishable from "LabVIEW
  didn't update this value at all") without asserting whether that is by design, since this
  cannot be confirmed without the LabVIEW-side owner's input, per the item's own instruction.
- **"moved to X.cpp" trail comments — consolidated.** Replaced roughly a dozen scattered
  one-per-function comments across `ADMBAnalyser.cpp` with one short block near the top of the
  file listing each subsystem file and its responsibility.
- **Frame-index-shift bug comment — cross-referenced.** Pointed `ADMBAcquisitionController.cpp`'s
  inline description at README §5.4 (which already documents this precisely) and recorded the
  A1Soft version (`v20250227`) it was last verified against, instead of leaving an undated,
  unreferenced inline description.
- **Image32Main-zero workaround comments — fixed, 3 locations.** `ADMBAnalyser.h`,
  `ADMBDataProcessor.cpp` (×2), and `ADMBAcquisitionController.cpp` all now point at
  `documentation/Interface_Improvement_Suggestions.md` §1.3 and state plainly that the C++
  workaround must stay until the LabVIEW-side fix ships, instead of implying imminent removal.
- **`documentation/simulator.md` header banner — fixed.** Confirmed the body of the document
  describes Swept-mode support in real detail (frame indexing, a dedicated derived-recompute
  test group) and the actual "Limitations" section lists only a narrow, specific gap (the
  motor-positioning/moving-state phase isn't modelled) — replaced the blanket "Swept mode isn't
  mirrored" banner with an accurate pointer to that section.
- **`ADMBProtocolHandler.cpp` flush-on-bad-marker asymmetry — documented a different (corrected)
  asymmetry than the plan described.** Re-read all three `InvalidMarker` handlers: the plan said
  `asynDataStatsWriteRead` flushes and `asynLiveDataRead` doesn't — currently it's the reverse:
  `asynDataWriteRead()` and `asynLiveDataRead()` both call their channel's flush on a bad marker;
  `asynDataStatsWriteRead()` does not (likely because this header is re-requested every poll
  anyway). Documented the current behaviour and flagged it as unconfirmed-by-design rather than
  "fixing" an asymmetry that no longer matches the one originally reported.
- **`handleAbortAfterScan()`'s unused `acquire`/`numScans` — investigated and confirmed safe, not
  a bug.** Traced the call site in `ADMBAnalyserTask()`: the very next call after
  `handleAbortAfterScan()` is `handleAcquisitionEndSequence(acquire)`, whose first line is
  `getIntegerParam(ADAcquire, &acquire)` — so the caller's local `acquire` is unconditionally
  refreshed from the just-updated EPICS parameter before it is ever read. Confirmed, not
  speculated; documented at the function definition.
- **Sweep for "temporary"/"workaround"/"HACK"/"for now"/"TODO" — done.** Found only the three
  Image32Main locations above in driver code (handled); the `rapidjson`/`JsonGenerator` vendored
  headers' internal `TODO` is third-party code, left untouched; `etc/simulator/real_client.py`'s
  `TODO` is in an untracked file outside the scope of this plan.
- **Short header-comment blocks for undocumented public methods — added to 9.** `flushData()`,
  `flushLiveData()`, `ADMBAnalyserLiveDataTask()`, `setMBSValue()`, `setEnergyScales()`,
  `asynPortConnect()`, `asynPortDisconnect()`, `tryWriteReadCommand()`, `doJsonCommand()`
  previously had no explanatory comment at their definition; all other public methods already
  had one (verified by checking each declaration in `ADMBAnalyser.h` against its `.cpp`
  definition).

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

**Status: done (2026-10-31).** Re-verified every candidate against current code before touching
anything; four of the eight turned out to be already resolved with nothing left to remove, one
required correcting a wrong assumption about which copy was actually dead before it was safe to
delete:
- **`JsonGenerator`'s `DATA` command — moot, already removed.** `JsonGenerator.h`'s `actionType`
  enum has no `DATA` value and no dispatch branch for it. The simulator's own test suite
  (`TestUnknownCommand`) confirms a `{"cmd": "DATA", ...}` request now gets the generic
  "unknown command" error path, not special handling — nothing to delete on the C++ side.
  Checked `etc/simulator/real_client.py` too (readable though untracked): no `"DATA"` command
  usage there either, only unrelated identifiers like `data_sock`/`DATA_PORT`.
- **RapidJSON header duplication — fixed, but the plan's "three duplicate copies" framing was
  wrong.** `include/` (top-level) is not a hand-maintained duplicate at all: it is empty in `git
  ls-files` (zero tracked files) and only exists locally because the EPICS build system installs
  `JsonGenerator`'s `INC +=` list there on every build — confirmed by deleting its contents and
  rebuilding from scratch, which regenerated it correctly. `ADMBSAnalyserApp/src/rapidjson/`,
  however, *was* a genuine dead duplicate, kept alive only because `ADMBAnalyser.cpp` was the one
  file in the whole codebase using prefixed `#include "rapidjson/document.h"` instead of the flat
  `#include "document.h"` every other file uses — switched those two includes to the flat form
  (verified `ADMBSAnalyserApp/Makefile`'s `DIRS` orders `JsonGenerator` before `src`, so the
  top-level `include/` it populates is always ready before `ADMBAnalyser.cpp` compiles) and then
  deleted `src/rapidjson/` entirely. Verified with a fully-clean rebuild (removed all `O.*` build
  dirs *and* emptied `include/` first, to simulate a cold checkout) before and after the deletion.
- **Commented-out enum-has-no-values warning in `EAVariable.cpp` — moot, already resolved.** This
  is not a dead comment to re-enable: it is live code today, routed through `declareError()` (the
  Phase 7 logging seam) exactly as the plan's recommendation describes. No change needed.
- **`// unsigned int debug_level;` — fixed.** Deleted the stale leftover comment.
- **File-reorganisation trail comments — already done.** Consolidated in Phase 12.
- **`reapplyVoltages()` — moot, confirmed no residue.** Grepped the whole repo: zero matches in
  any `.cpp`/`.h` file, only documentation references describing its prior removal.
- **Hard-coded `dithSteps`/`centreKe` defaults — moot, confirmed no residue.** No
  `hardcodeDefaults()`-style function exists anywhere; the only `dithSteps`/`centreKe` code
  references are the normal parameter read/write/validation paths, not startup overrides.
- **Free function `writeEnum(asynUser*, ...)` — fixed.** Confirmed (again) it is dead — not
  `ADMBAnalyser::writeEnum`, never called, all 5 parameters unused — and deleted it.

Rebuilt the full driver from a completely clean state (0 warnings, 0 errors) and reran `etc/tests`
(all suites still passing) after every deletion, not just at the end, per this phase's "do not
batch multiple removals into one commit" instruction — each of the three code deletions above is
its own commit.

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

**Status: done (2026-10-31), with item 1 partially validated and two items found already
covered.** Re-verified every item against the current test suite before adding anything new —
two turned out to already be covered by Phase 9's work, and item 1 got further than any prior
phase's "needs a live IOC" items by actually attempting it:
- **1 — attempted for real (not just assumed infeasible), partially validated, full automated
  script not committed.** Built `iocs/example` (succeeded), started `etc/simulator/
  labview_simulator.py`, and booted the built IOC executable directly against it. The log
  confirms genuine end-to-end interoperation: `connect()`/`connectData()`/`connectLiveData()`
  all succeeded, `getAll()` imported 51 EA parameters from the simulator's JSON responses, and
  the live-data task began polling — this is real evidence the driver and simulator correctly
  interoperate at the full protocol level, not just under `MockTransport`. However, driving the
  IOC externally via `caget`/`caput` to script an actual acquisition timed out ("channel connect
  timed out") even with `EPICS_CA_ADDR_LIST` pinned to `127.0.0.1` and auto-addr-list disabled;
  `ss -tulnp` showed only `caRepeater` listening, not the IOC's own CA server, pointing at a
  sandbox networking restriction (not a driver defect — the driver side was clearly working per
  the log). Did not commit a `caget`/`caput`-based smoke-test script, since it could not be
  validated here and committing unvalidated test automation risks looking like a confirmed-working
  harness when it isn't. Recommended as the first thing to retry on a machine/container where EPICS
  CA networking is confirmed to work.
- **2 — fixed.** Extracted the pure table-scan-and-format logic from
  `ADMBAnalyser::paramRestrictedInMode()` (Phase 11) into a new header-only, EPICS-free
  `ModeRestriction.h` (`checkModeRestriction()`), since the table itself still has to be built
  from runtime asyn parameter indices but the lookup logic does not. Added
  `etc/tests/test_ModeRestriction.cpp` (31 checks: every disallowed row, the allowed
  counterparts, an unrelated parameter, an unknown mode, and an empty table) as a new always-on
  `etc/tests` target — no EPICS dependency needed.
- **3 — found already covered, no new tests needed.** Checked every named case against the
  existing 127 `test_FrameProtocol.cpp` checks: partial-header-across-multiple-reads
  (`setMaxBytesPerRead` test), negative length fields, width×height mismatch
  (`test_Data_LengthMismatchedWithDimensionsRejected`), and the stale-msgId-backlog bounded
  termination (`test_*_StaleMsgIdExhaustsRetriesGivesTimeout`) were all already added during
  Phase 9. Nothing left to add here.
- **4 — fixed.** Added `etc/tests/test_ConcurrentTransportPattern.cpp`: a real-`epicsMutex`
  stress test reproducing the exact delete-and-replace / check-then-use locking pattern Phase 10
  introduced (writer thread repeatedly deletes+replaces a pointer under the mutex, two reader
  threads repeatedly null-check-then-use under the same mutex, 20000 iterations each), using a
  poisoned-on-destruction toy object so a sanitizer or logic bug would be caught, not just luck.
  This is opt-in (`make CONCURRENCY=1 run`) since it is the only target in `etc/tests` that needs
  a real EPICS base (confirmed `libCom`/`epicsMutex` link and run correctly in this sandbox first)
  — kept out of the default `make`/`make run` so the rest of the suite stays dependency-light.
  Verified it does *not* exercise the real `ADMBAnalyser` class (that needs `ADDriver`/asyn,
  out of scope here) — it validates the locking *pattern*, not the production integration.
  Could not run it under `SANITIZE=1` in this sandbox (ASan/UBSan runtime libs still missing,
  same pre-existing limitation as Phase 6); ran clean under a plain build.
- **5 — fixed.** `EAEnum`'s out-of-range-index and `EAInt`'s malformed-numeric-string cases were
  already covered; the one genuine gap was `max == min` for `EAInt`/`EADouble` random-value
  generation — the Phase 8.14 guard (`max <= min` returns `min`) existed but had no dedicated
  test. Added `test_EAInt_randomValue_maxEqualsMin_returnsMinNoCrash()` and the `EADouble`
  equivalent.
- **6 — not attempted.** Verifying driver-side recovery from simulator-side fault injection
  needs the same live-IOC harness as item 1, which hit the same sandbox networking limitation;
  tracked together with item 1 as a follow-up once that is unblocked.
- **7 — fixed.** Added an opt-in `make COVERAGE=1 coverage` target to `etc/tests/Makefile`
  (`--coverage`/`gcov`, filtered to just the production sources under test, excluding
  `/usr/include` and RapidJSON's own internals which are pure noise here). Ran it once to
  confirm it works end-to-end: `AcquisitionCounters.cpp` 100%, `FrameProtocol.cpp` 90.21%,
  `JsonGenerator.cpp` 72.86%, `EAVariable.cpp` 27.78% of lines executed by the current suite —
  these numbers are a legitimate finding (not a target to hit in this phase), showing
  `EAVariable.cpp` has the most untested branches despite having the most test *functions*.
  Did not attempt a combined C++/Python coverage report: `pytest --cov` is already available
  per `documentation/simulator.md`, and merging the two into one artifact needs real tooling
  (e.g. `gcovr`/`lcov`, neither installed here) that is better scoped as part of Phase 15's CI
  integration than invented ad hoc here.

Rebuilt the full driver (0 warnings, 0 errors) and reran the full default `etc/tests` suite
(253/253, 184/184, 127/0 failed, 21/0 failed, 31/0 failed across the five always-on targets)
after every change, plus the two new opt-in targets individually.

---

## Phase 15 — Feature and robustness improvements (longer-term, prioritised)

These go beyond "fix what's there" into "make it better"; each is independent and can be
scheduled after Phases 6–14 land. Ordered roughly by impact/effort ratio.

1. **Configurable timeouts and bounded retries.** `WRITEREAD_TIMEOUT`, `LABVIEW_STANDBY_TIMEOUT_MS`,
   `ACQ_STATS_POLL_INTERVAL`, and the `FrameProtocol` follow-up-read timeout/attempt-count are all
   compile-time constants. Expose the most operationally relevant ones (control-channel timeout,
   standby-wait timeout) as EPICS parameters or `ADMBAnalyserConfig()` constructor arguments so a
   slow/loaded LabVIEW host can be tuned without a rebuild.
2. **Bounded initial connect (Phase 9 item 9.12 follow-up).** Confirmed by reading asyn's
   `drvAsynIPPort.c` that the initial TCP `connect()` has no timeout of its own — a routable-but-
   unresponsive LabVIEW host can block `ADMBConnectionManager::connect()`'s calling thread for the
   OS's default TCP connect timeout (tens of seconds to minutes). Fixing this needs either patching
   the vendored asyn module (avoid — out of this driver's scope) or a bounded-connect wrapper (e.g.
   a watchdog thread that aborts/retries the connect attempt after a configurable timeout).

   **Update (2026-12-03): recommend upgrading the vendored asyn module instead of building a
   custom watchdog.** Checked the public `epics-modules/asyn` repository
   (https://github.com/epics-modules/asyn) rather than relying solely on the locally vendored
   copy. Upstream `drvAsynIPPort.c`'s `connectIt()` now sets the socket non-blocking *before*
   calling `connect()`, then bounds the wait with `poll()` using `pasynManager->
   getAutoConnectTimeout()` as the timeout, verifying success via `getsockopt(SOL_SOCKET,
   SO_ERROR)` — i.e. upstream has already solved exactly this problem. This was added in commit
   `e1987063` ("Add TCP port connection timeout", 11 Mar 2025) and refined by PR #211
   ("nonblocking-connect-poll") merged 18 May 2026; the first tagged release containing it is
   **R4-46** (30 Jul 2026) — the previous tag, R4-45, does not have it.
   Directly compared the locally vendored copy
   (`/dls_sw/prod/R3.14.12.7/support/asyn/4-41dls2/asyn/drvAsynSerial/drvAsynIPPort.c`, based on
   R4-41 from 2020) and confirmed it still does a fully blocking `connect()` with
   `setNonBlock(fd, 1)` only called *after* `connect()` returns (i.e. too late to bound the
   connect itself) — so this driver's instance of the problem is real, but the right fix is
   **upgrading the site's vendored asyn module to R4-46 or later**, not reimplementing
   (and then having to maintain) a custom bounded-connect watchdog that duplicates logic
   upstream now provides. Upgrading a shared support module is a site-wide decision outside
   this driver's own repository, so it is **not done as part of this plan** — flagging it here
   for whoever owns the asyn module version at the beamline to action, rather than
   implementing a workaround that would become redundant (and an extra thing to remove later)
   once the upgrade happens.
3. **Parameter sanity/range validation at the write boundary.** Several EA parameters
   (`StartX/EndX/StartY/EndY`, `NumSteps`, `StepSize`) are validated by LabVIEW but not by the
   driver before sending; add local range checks (reusing the `EAInt`/`EADouble` min/max already
   stored in `EAVariable`) so obviously-invalid writes are rejected with a clear EPICS error
   *before* a network round trip, rather than relying entirely on LabVIEW's `ERROR` response.

   **Update (2026-12-03): implemented, after discovering several of the stored min/max bounds
   this item assumed were trustworthy were themselves wrong.** Cross-checked every bound against
   `documentation/LabVIEW_Interface_Requirements.md` and real LabVIEW/hardware behaviour before
   using any of them to reject operator input (a wrong bound is worse than no validation, since
   it actively blocks legitimate writes):
   - `NumSteps`: stored max was `500`; confirmed real limit is `8192` (matches the driver's own
     pre-existing `MAX_NO_OF_STEPS` constant and the simulator's `MAX_STEPS`) — fixed and
     enforced in `writeInt32`.
   - `StepSize`: stored bound was `0.0–10000.0`; confirmed no real upper limit exists, and the
     real minimum is `0.000761` (LabVIEW coerces back to this if a lower value is entered) —
     fixed the minimum and enforced only the lower bound in `writeFloat64`.
   - `DithSteps`: previously constructed via the 2-arg `EAInt` ctor, defaulting to `min=max=0`
     (would have rejected every real write). Confirmed real LabVIEW behaviour is fuzzy (accepts
     0 up to ~1,000,000 before a *different* parameter reports a voltage overrange; the meaning
     of 0 itself is unconfirmed) — too fuzzy to safely hard-validate, so only the unambiguous
     part (reject negative values) is enforced; the constructor was fixed to `(0, 1000000)` as a
     non-broken approximation, not a hard limit.
   - `StartX/EndX/StartY/EndY`: stored max was `5000`. Investigated whether this could be
     replaced with a live, LabVIEW-sourced camera resolution (the user's initial expectation, to
     avoid the bound drifting out of sync with real hardware) — confirmed via code inspection
     that no such independent source exists: `ADMaxSizeX_RBV`/`ADMaxSizeY_RBV` are themselves
     derived from this same stored `endX`/`endY` max, not from any LabVIEW GET parameter. The
     user confirmed there is no other parameter reporting the camera's true max resolution, so
     `5000` remains a generous, driver-side sanity ceiling (not a fabricated/wrong value as
     first suspected) and is enforced as-is.
   - `CentreKE/StartKE/EndKE`: stored bound was `±10000.0`; confirmed wrong by direct LabVIEW
     testing (values over 10 million are accepted). No safe replacement bound is known, so these
     three are **deliberately left unvalidated** at the write boundary — the stored bound is kept
     only as harmless construction metadata, with a comment explaining it must not be trusted.

   Implemented as a new `ADMBAnalyser::checkIntRange()` helper (reused by `NumSteps`, the
   `ADMinX`/`ADMinY`/`ADSizeX`/`ADSizeY` ROI write paths, and the `DithSteps` negative-value
   guard) plus an inline lower-bound-only check for `StepSize` in `writeFloat64`. Rejected writes
   return `asynError` with a descriptive `ADStatusMessage` before any `asynWriteRead` call, so
   LabVIEW is never contacted for an already-known-invalid value. Full rebuild (0 warnings/
   errors) and `etc/tests` (253/184/127/21/31, all passing — these files aren't compiled into
   the test suite, so this was a regression check, not new coverage).

4. **Structured / correlation-friendly logging.** Extend the Phase 7 logging macro to optionally
   emit key=value pairs (e.g. `evt=connect port=data status=ok latency_ms=12`) so log lines can be
   grepped/ingested by log-aggregation tooling, without breaking the existing human-readable
   format for interactive debugging (e.g. behind a compile-time or runtime flag).

   **Update (2026-12-03): implemented as a new, additive `DEBUG_KV()` macro.** Rather than
   mechanically converting all ~300 existing `DEBUG()` call sites (high-risk, low value — the
   existing human-readable format is fine as-is for interactive use), added a second macro,
   `DEBUG_KV(level, kv, message)`, gated by a new runtime flag (`structured_logging_enabled`,
   off by default so output is byte-for-byte unchanged unless explicitly turned on). When the
   flag is on, `DEBUG_KV` prefixes its message with the `kv` key=value fields; when off, it's
   identical to a plain `DEBUG()` call. Toggle at runtime via a new iocsh command,
   `ADMBAnalyserSetStructuredLogging(1)`. Converted the connection-lifecycle log lines in
   `ADMBConnectionManager.cpp` (`connect()`/`connectData()`/`connectLiveData()`/`disconnect()`)
   to `DEBUG_KV` as the worked example, including a genuine `latency_ms` field timed around each
   connect call — e.g. `evt=connect port=data status=ok latency_ms=12`, matching this item's own
   example exactly. All other call sites are untouched and remain plain `DEBUG()`; converting
   further call sites (e.g. acquisition start/stop, reconnect) can follow the same pattern
   incrementally as the need arises, rather than as one large speculative sweep.
5. **Observability: expose acquisition health as PVs.** e.g. a `LastFrameLatency_RBV`, a rolling
   count of stuck-sentinel watchdog triggers, and a reconnect counter — useful both for the
   control-room operator and for automated alerting, and cheap to add given the counters already
   exist internally (Phases 8-10 will have made their lifetimes and locking clear).

   **Update (2026-12-03): implemented all three.** Added three new asyn `int32` parameters,
   backed by persistent (IOC-lifetime, not per-acquisition) member variables, and corresponding
   `longin` db records (`LastFrameLatency_RBV`, `ReconnectCount_RBV`, `StuckCount_RBV`):
   - `LastFrameLatency_RBV` (ms): computed in `dataCallback()` from the already-existing
     per-frame `epicsTimeGetCurrent()` call, as the delta since the previous data frame
     (skipped for the first frame of a run, since there's no previous one to diff against).
   - `ReconnectCount_RBV`: incremented in `makeConnection()`'s existing "parameters already
     instantiated" branch — i.e. only on a genuine *re*connect, not the IOC's initial connect.
   - `StuckCount_RBV`: incremented in `handleUnchangedIndexConditions()` at the exact point the
     pre-existing `stuckSentinelCount > 50` watchdog threshold fires and the acquisition is
     aborted, so it's a persistent tally of a pre-existing event, not new detection logic.

   No new detection/threshold logic was added — all three simply surface state and events that
   already existed; validated with a full clean rebuild (0 warnings/errors), `etc/tests`
   (253/184/127/21/31, unaffected), and a real IOC boot confirming the three new db records
   load without error.

6. **Graceful shutdown / resource cleanup on IOC exit.** Currently there is no explicit shutdown
   hook that stops the two background threads and closes sockets cleanly; add an
   `epicsAtExit`/`iocShutdown` hook so `ADMBAnalyserTask`/`ADMBAnalyserLiveDataTask` exit their
   loops and connections are closed deterministically instead of relying on process termination.

   **Update (2026-12-03): implemented via a new `shutdown()` method registered with
   `epicsAtExit()` in the constructor.** Added a `volatile bool shutdownRequested_` member;
   both task loops changed from `while(1)` to `while (!shutdownRequested_)`.
   `ADMBAnalyserTask()`'s idle-wait on `startEventId_` (which would otherwise block
   indefinitely) now also checks `shutdownRequested_` immediately after waking and returns if
   set; `shutdown()` signals `startEventId_` once so that wait is never left blocked until
   process exit. `shutdown()` then calls the existing `disconnect()` to close all three
   channels deterministically. This is explicitly documented as best-effort, not a guarantee:
   `epicsAtExit` hooks run just before process termination, and this driver has no portable,
   joinable handle on either `epicsThreadCreate`-launched thread, so there is no way to block
   here until both have actually observed the flag and returned — a short `epicsThreadSleep(0.2)`
   gives them a real chance to on a normal shutdown, consistent with how this gap is described
   in this item's own text.

   **Validation note:** full clean rebuild (0 warnings/errors) and `etc/tests`
   (253/184/127/21/31, unaffected — these files need a real EPICS/asyn runtime, same
   precondition as every other acquisition-loop change in this plan). Attempted to validate the
   actual `epicsAtExit` firing end-to-end by booting the real IOC and driving it via the iocsh
   `exit` command over piped stdin; this did **not** work in this sandbox — confirmed (by first
   trying a harmless `dbl` command) that non-interactive invocations of this IOC do not process
   *any* piped stdin commands here at all, not something specific to `exit` or this change. This
   is the same category of sandbox limitation already documented in Phase 14 item 1 (CA
   networking) — `epicsAtExit()` itself is a long-standing, standard EPICS Base mechanism used
   for exactly this purpose across many drivers, so the implementation follows the idiomatic
   pattern, but end-to-end confirmation of the hook firing on a real "exit" should be the first
   thing re-checked on a machine/container where interactive iocsh is confirmed to work.

7. **Thread-safety documentation as code, not just comments.** Once Phase 10 lands, consider a thin
   RAII lock-guard wrapper (`DriverLockGuard`, `LiveDataLockGuard`) instead of bare
   `this->lock()`/`this->unlock()` pairs, so a missed `unlock()` on an early return is caught by
   the type system (destructor-based unlock) rather than by code review.

   **Update (2026-12-03): implemented as two new guards, `DriverLockGuard` and
   `DriverUnlockGuard`, next to the existing `EpicsMutexGuard`.** Audited all ~20 bare
   `this->lock()`/`this->unlock()` pairs across the driver before converting anything, since
   they turned out to be two genuinely different shapes needing different guards:
   - **`DriverLockGuard`** (locks on construction, unlocks on destruction) — for the
     "acquire once near the top, release on every exit path" shape. Only one real instance of
     this shape existed, `liveDataCallback()`, and it was already a live example of exactly the
     risk this item describes: it only stayed correct because its one early return remembered
     to call `this->unlock()` first — a future second early return could easily have forgotten
     to. Converted to a single `DriverLockGuard` declared once near the top; also used for three
     small, previously-manual `lock()`/`getIntegerParam()`/`unlock()` reads in
     `asynLiveDataRead()` for consistency.
   - **`DriverUnlockGuard`** (unlocks on construction, relocks on destruction) — the far more
     common shape in this driver: the port lock is already held on entry and must be
     *temporarily released* around one blocking call, then reliably reacquired — including on
     an early return. `asynDataStatsWriteRead()`/`asynDataWriteRead()` had exactly this latent
     risk already (a nested early return that happened to remember an explicit `this->lock()`
     first); converting these to `DriverUnlockGuard` means a future added early return inside
     that scope can no longer forget to reacquire the lock. Also converted the simpler,
     already-safe instances for consistency: the two STANDBY-wait call sites and the abort-wait
     in `ADMBAnalyser.cpp`, `readStatus()` in `ADMBConnectionManager.cpp`, the four
     flush/sleep call sites in `ADMBAcquisitionController.cpp`, and `dataCallback()`'s two
     `doCallbacksGenericPointer()` call sites in `ADMBDataProcessor.cpp`.
   - **Found redundant, not implemented: `LiveDataLockGuard`.** The plan's second suggested
     name turned out to already be fully covered by Phase 10's `EpicsMutexGuard` (which wraps
     `liveMutex_`/`dataMutex_`/`controlMutex_`, including the live-data channel) — creating a
     second, near-duplicate class for the same epicsMutexId-locking job would add confusion for
     no benefit. Used the `DriverUnlockGuard` name instead for the real, distinct need found
     above (the asyn port lock's own "unlock/relock" shape), which the original plan text didn't
     anticipate as a separate case.
   - **Deliberately left unconverted:** the two whole-loop-scoped `this->lock()`/`this->unlock()`
     calls bracketing `ADMBAnalyserTask()`'s entire `while` loop, and the idle-wait's
     `this->unlock()` before `epicsEventWait(startEventId_)` (added in item 6) — the latter
     deliberately returns still-unlocked on the `shutdownRequested_` path (the thread is exiting
     for good), which a guard would silently undo by relocking on scope exit. A comment at each
     explains why it's intentionally not wrapped, so this isn't "fixed" again by mistake later.

   Validated with a full clean rebuild (0 warnings/errors) and `etc/tests`
   (253/184/127/21/31, unaffected — these files need a real EPICS/asyn runtime).

8. **Async/non-blocking reconnect.** Today, a lost connection is detected and re-established
   synchronously inside the polling loop (with a hard-coded `sleep(1)`), which stalls the
   acquisition thread. Consider a dedicated reconnect watcher thread or asyn's own
   auto-connect/retry facilities so reconnection does not block frame polling for other,
   still-healthy channels.
9. **Performance: avoid double string search per command.** Already noted in README §9.4 — replace
   the two `std::string::find("{\"cmd\":\"GET\"}")` calls in `asynWriteRead` with a direct enum
   comparison on `jg->cmd`.
10. **CI integration.** No CI pipeline currently runs `etc/tests` or the simulator regression suite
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
- [x] Phase 7 — Logging policy standardisation — done 2026-09-30 (see status note in that phase)
- [x] Phase 8 — Memory-safety / resource-cleanup fixes — done 2026-10-31 (15 fixed, 3 found
      already resolved — 8.8/8.11/8.12; see status note in that phase)
- [x] Phase 9 — Protocol and transport robustness — done 2026-10-31 (9 fixed, 9.4 found moot,
      9.5 investigated+reverted as unsafe for a stream transport, 9.12 characterised and
      deferred to Phase 15; see status note in that phase)
- [x] Phase 10 — Thread-safety hardening — done 2026-10-31 (transport-pointer races fixed with
      `EpicsMutexGuard` + `controlMutex_`/`dataMutex_`/`liveMutex_`; a lock-order inversion found
      during review was fixed too; `jg`'s internal-counter race documented as deliberately out of
      scope; concurrency stress test deferred to Phase 14.4; see status note in that phase)
- [x] Phase 11 — Control-flow de-duplication — done 2026-10-31 (6 of 9 items fixed: enum
      list-parsing consolidated, SlitNo enum-sync deduped, SWEPT_INIT_SENTINEL constant, 
      isFixedLikeMode() helper, constructor init table, mode-restriction table; item 1's full
      preamble merge and item 8's struct refactor deliberately not force-fitted — both need a
      live-IOC test harness to verify behaviour-preservation safely, deferred to/after Phase 14;
      item 9 confirmed as a real theoretical gap, not fixed, also deferred to Phase 14; see
      status note in that phase)
- [x] Phase 12 — Comment/documentation accuracy pass — done 2026-10-31 (all 10 audit items
      corrected; 2 turned out to describe stale/reversed behaviour on re-verification — the
      `firstConnect_` guard is not dead code, and the flush-on-bad-marker asymmetry runs the
      opposite way to how the plan described it — documented accurately instead of forcing the
      original description; see status note in that phase)
- [x] Phase 13 — Obsolete code removal — done 2026-10-31 (4 of 8 items were already moot on
      re-verification -- DATA command, EAVariable enum-warning, reapplyVoltages, hardcoded
      dithSteps/centreKe defaults; deleted `src/rapidjson/` after switching ADMBAnalyser.cpp's
      two includes to the flat form everyone else uses (the plan's "three duplicate copies"
      framing was wrong -- top-level include/ is an untracked build artifact, not a duplicate);
      also deleted the stale `debug_level` comment and the dead free-function `writeEnum()`;
      see status note in that phase)
- [x] Phase 14 — Test coverage additions — done 2026-10-31 (end-to-end IOC+simulator smoke test
      genuinely attempted -- built and booted the IOC against the simulator and confirmed real
      protocol-level interop in the log, but caget/caput-driven scripting hit a sandbox CA
      networking limit; extracted+unit-tested the Phase 11 mode-restriction table
      (`ModeRestriction.h`, 31 new checks); added an opt-in real-`epicsMutex` concurrency stress
      test; added the one missing `EAVariable` boundary case (`max == min`); added an opt-in
      `gcov` coverage-report target; 2 items found already covered by Phase 9; see status note
      in that phase)
- [ ] Phase 15 — Feature/robustness improvements (CI integration recommended first)
