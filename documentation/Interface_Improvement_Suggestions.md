# Interface Improvement Suggestions – ADMBSAnalyser / LabVIEW

**Document scope:** This document records observations made during analysis of the current C++ driver and LabVIEW (A1Soft / GenAcqTE) interface. Each item describes a limitation or inefficiency in the current design and suggests a concrete change that would address it. The suggestions are grouped by which side of the interface would need to change.

These are advisory recommendations only and are independent of the normative requirements described in `LabVIEW_Interface_Requirements.md`. None of these changes are required for the system to function as it does today.

---

## 1. LabVIEW-Side Changes

### 1.1 Push acquired frames rather than responding to poll requests (high impact)

**Current behaviour:** The acquisition loop requires two round trips per frame:

1. The driver sends `ACTION GET_ACQ_STATS` → LabVIEW writes a 40-byte status header to the data socket. The driver reads this to detect that a new frame index is available.
2. Only then does the driver send `ACTION GET_IMAGE` → LabVIEW writes the full 40-byte header + both image arrays to the data socket.

**Problem:** This doubles the number of JSON messages and socket reads per frame. It also means latency between frame completion and delivery to EPICS is at least two full command round trips (2 × up to 1.5 s timeout in the worst case).

**Suggestion:** LabVIEW should write the full header + image data to the data socket automatically as soon as each frame is complete, without waiting to be asked. The driver would then simply block on a read from the data socket. This removes the `GET_ACQ_STATS` action, the `asynDataStatsWriteRead()` function, and the two-stage polling logic from the C++ acquisition state machine entirely.

---

### 1.2 Apply SET commands unconditionally (medium impact)

**Current behaviour:** LabVIEW ignores a SET command when the new value is identical to the current value, and returns `OK` without touching the hardware.

**Problem:** This is normally harmless, but after certain configuration changes the detector voltages need to be physically reapplied even when the energy parameter has not numerically changed. Because LabVIEW silently discards the SET, the C++ driver contains a workaround function `reapplyVoltages()` that:

1. Sends `SET centreKe = <current_value> × 1.0001` (a tiny perturbation to make the value "new").
2. Waits for `OK`.
3. Sends `SET centreKe = <current_value>` (restores the original).

This adds two extra JSON round trips and an artificial perturbation to the energy scale in every situation where the workaround is triggered.

**Suggestion:** LabVIEW should always apply every SET command to the hardware, leaving it to the client not to send unnecessary SETs. If the no-op optimisation is retained for performance reasons, a separate action (e.g. `REAPPLY_VOLTAGES`) should be provided so the client can explicitly request reapplication without needing to perturb a parameter value.

---

### 1.3 Fix Image32Main reset on the last Fixed-mode scan (medium impact)

**Current behaviour:** A1Soft resets `Image32Main` to zero for the last scan in Fixed mode before the final frame is written to the socket.

**Problem:** The C++ driver must detect this condition using a `last_scan_` flag and reconstruct the correct image by subtracting the penultimate frame from the current accumulated buffer (`substract_images()`). This is fragile: it requires the driver to retain a copy of the previous frame in memory and applies image arithmetic that would not be necessary otherwise. If the A1Soft behaviour ever changes, the workaround may produce incorrect data silently.

**Suggestion:** Fix the `Image32Main` reset behaviour in A1Soft so it does not zero the image before the last frame is written. This would remove the `last_scan_` flag, the `substract_images()` helper, and the associated branching from the data processing path.

---

### 1.4 Make `numSteps` a directly settable parameter (low-to-medium impact)

**Current behaviour:** LabVIEW derives `numSteps` internally from `endKe` and `stepSize`. It is therefore read-only from the JSON interface.

**Problem:** When an operator sets `NumSteps` via an EPICS PV, the C++ driver must compute the required value as:

```
endKe = startKe + stepSize × numSteps
```

and then send `SET endKe = <computed_value>`. This indirect mapping is non-obvious to anyone reading the IOC configuration and can produce unexpected results if `startKe` or `stepSize` have not been set first.

**Suggestion:** Expose `numSteps` as a directly settable parameter in the LabVIEW JSON interface. LabVIEW can continue to derive `endKe` internally from the combination of `startKe`, `stepSize`, and `numSteps`. This would allow the C++ driver to send an unambiguous `SET numSteps = N` and remove the dependency on parameter ordering.

---

### 1.5 Provide a lightweight heartbeat response (low impact)

**Current behaviour:** While idle, the driver sends `GET *` approximately once per second. LabVIEW serialises and returns all ~50 parameters with every response.

**Problem:** This generates a significant amount of JSON encoding, socket traffic, and JSON parsing on both sides for the sole purpose of confirming that the connection is alive. Most of the parameter values returned have not changed.

**Suggestion:** Add a `PING` action that LabVIEW responds to with a minimal `{"response":"OK","id":N}`. The driver would use `PING` for the heartbeat and reserve `GET *` for after a reconnection and after any SET that could cause a cascade of parameter changes.

---

### 1.6 Send a "ready" notification after accepting a connection (low impact)

**Current behaviour:** After the C++ driver reconnects, it unconditionally sleeps for 1 second before sending the first JSON command. A comment in the code explains this is needed because LabVIEW may not have finished processing the reconnection event.

**Problem:** The 1-second delay occurs on every connection, including normal operation restarts, making the startup time longer than necessary. It is also an arbitrary constant that may not be sufficient on a slow machine.

**Suggestion:** After accepting a new client connection on the JSON socket, LabVIEW should send an unsolicited `{"response":"READY"}` (or similar) message to indicate it is ready to receive commands. The C++ driver would read and discard this token before proceeding, removing the need for the fixed sleep. This is a standard handshake pattern in TCP server design.

---

## 2. C++ Driver-Side Changes (Independent of LabVIEW)

### 2.1 Use the existing MONITOR_ON / MONITOR_OFF actions (medium impact)

**Current behaviour:** The `MONITOR_ON` and `MONITOR_OFF` actions are fully defined in the `JsonGenerator` and recognised by the JSON parser, but the C++ driver never sends them. The live-data socket streams at ~3 Hz at all times, regardless of whether an acquisition is in progress.

**Problem:** During an acquisition, the live-data thread and the acquisition thread share the LabVIEW server and potentially the same network path. The live stream is unnecessary during a measurement and consumes LabVIEW CPU and encoding time that could otherwise be used for the actual acquisition.

**Suggestion:** Send `ACTION MONITOR_OFF` on the JSON socket immediately before sending `ACTION START`, and `ACTION MONITOR_ON` after acquisition completes. The live-data socket thread on the C++ side can continue to run but will simply read zero bytes (or time out) during the acquisition period.

---

### 2.2 Move hardcoded defaults to the IOC startup script (low impact)

**Current behaviour:** The function `hardcodeDefaults()` sets `dithSteps = 18` and `centreKe = 200.0` unconditionally on every first connection. These values are constants compiled into the driver source code.

**Problem:** Changing the defaults requires recompiling the driver. These are not physical constants; they are site-specific or experiment-specific starting values that may need to be different for different installations or experimental configurations.

**Suggestion:** Remove `hardcodeDefaults()` and instead set these values via the IOC startup script (st.cmd) using `dbpf` or autosave/restore, which is the standard EPICS approach for commissioning defaults. This makes the values visible, configurable, and version-controllable without recompilation.

---

### 2.3 Consolidate the duplicate frame-request code paths (low impact)

**Current behaviour:** Two mechanisms exist for requesting image data from LabVIEW: the `ACTION GET_IMAGE` path (used by the production driver) and the `DATA` command type (present in the `JsonGenerator` enum and methods but never sent by the driver).

**Problem:** Dead code increases maintenance burden and can confuse anyone reading the protocol implementation or the JSON schema.

**Suggestion:** Remove the unused `DATA` command from `JsonGenerator` and from the LabVIEW server if it provides no benefit over `ACTION GET_IMAGE`. If it is retained for future use or for the test client, it should be documented as such.

---

### 2.4 Use sequential IDs in the test client (low impact)

**Current behaviour:** `testClient.py` generates message IDs using `random.randrange(100)`.

**Problem:** With only 100 possible values, ID collisions are likely within a short test session. When the driver detects that an incoming reply ID does not match the last command ID, it logs an out-of-order error and discards the reply. Using the test client to reproduce and diagnose protocol issues may therefore produce false-positive error reports.

**Suggestion:** Replace `random.randrange(100)` with a sequential counter (e.g. a module-level integer incremented for each call). This makes the test client behave in the same way as the production driver and makes the out-of-order detection mechanism meaningful during testing.
