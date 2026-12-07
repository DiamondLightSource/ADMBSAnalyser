#!/usr/bin/env python3
"""
LabVIEW Analyser Simulator for ADMBSAnalyser EPICS Driver
==========================================================
Simulates the A1Soft/GenAcqTE LabVIEW TCP interface so that the EPICS driver
can be developed and tested without the real analyser hardware.

Requires Python >= 3.10 (uses structural pattern matching — PEP 634).
Recommended: Python 3.11 or 3.12.  Set up a virtual environment first:

  uv venv --python 3.11 etc/simulator/.venv
  uv pip install --python etc/simulator/.venv/bin/python -r etc/simulator/requirements-simulator.txt

Three independent TCP server sockets (all ports configurable):

  JSON/control  (default 1234)  synchronous command/response in line-delimited JSON
  Data          (default 1235)  binary image data written on demand
  Live-data     (default 1236)  continuous ~3 Hz live preview stream

Protocol reference: documentation/LabVIEW_Interface_Requirements.md

Usage:
  python3 labview_simulator.py [--json-port N] [--data-port N] [--live-port N]
                               [--frame-rate Hz] [--live-rate Hz] [--log-level LEVEL]

  python3 labview_simulator.py --frame-rate 2.0 --log-level DEBUG
"""

import sys
from typing import Any

if sys.version_info < (3, 10):
    sys.exit(
        f"Python 3.10 or later is required (found {sys.version}). "
        "See etc/simulator/requirements-simulator.txt for setup instructions."
    )


import argparse
import json
import logging
import math
import random
import socket
import struct
import threading
import time

# ---------------------------------------------------------------------------
# Optional numpy for fast image generation
# ---------------------------------------------------------------------------
try:
    import numpy as np
    _HAS_NUMPY = True
except ImportError:
    _HAS_NUMPY = False

# ---------------------------------------------------------------------------
# Protocol constants
# ---------------------------------------------------------------------------
MARKER = 0xF0F0        # Header validity marker (all binary messages)

ACQ_STANDBY = 0        # acqState codes
ACQ_RUNNING  = 1
ACQ_MOVING   = 2

# ---------------------------------------------------------------------------
# Default parameter store
# Initialised from a real GET "*" response captured 2026-07-10.
# Order is preserved so that GET "*" responses match what the real instrument
# returns.  Format: (json_name, initial_value, json_type_string)
# ---------------------------------------------------------------------------
_PARAM_DEFS = [
    # --- Acquisition control --------------------------------------------------
    ("frames",        1000,                   "Int"),
    ("numSteps",      992,                    "Int"),
    ("passEnergy",    "PE050",                "String"),
    ("lensMode",      "L4Ang0d8",             "String"),
    ("numScans",      0,                      "Int"),
    ("totSteps",      1,                      "Int"),
    ("actScans",      0,                      "Int"),
    ("dithSteps",     20,                     "Int"),
    ("startKe",       57.686832,              "Double"),
    ("stepSize",      0.004056,               "Double"),
    ("endKe",         61.709987,              "Double"),
    ("width",         4.023155,               "Double"),
    ("centreKe",      59.697989,              "Double"),
    ("firstEnergy",   59.697989,              "Double"),
    ("deflX",         0.0,                    "Double"),
    ("deflY",         0.0,                    "Double"),
    ("acqMode",       "Fixed",                "String"),
    ("startX",        218,                    "Int"),
    ("endX",          1209,                   "Int"),
    ("startY",        178,                    "Int"),
    ("numSlice",      750,                    "Int"),
    ("endY",          927,                    "Int"),
    # --- Detector / ADC -------------------------------------------------------
    ("discr",         5,                      "Int"),
    ("adcMask",       5,                      "Int"),
    ("adcOffset",     0,                      "Int"),
    ("pCntType",      2,                      "Int"),
    ("pcMask",        9,                      "Int"),
    ("softBinX",      1,                      "Int"),
    ("softBinY",      1,                      "Int"),
    # --- Scale parameters (read-only from driver perspective) -----------------
    ("EScaleMult",    0.004056,               "Double"),
    ("EScaleMax",     61.705931,              "Double"),
    ("EScaleMin",     57.686832,              "Double"),
    ("YScaleMult",    0.0,                    "Double"),
    ("YScaleMax",     0.0,                    "Double"),
    ("YScaleMin",     0.0,                    "Double"),
    ("YScaleName",    "X Map Angle(Degrees)", "String"),
    ("XScaleMult",    0.052027,               "Double"),
    ("XScaleMax",     19.666379,              "Double"),
    ("XScaleMin",     -19.302187,             "Double"),
    ("XScaleName",    "Y Angle(Degrees)",     "String"),
    # --- Status / read-only ---------------------------------------------------
    ("state",         "STANDBY",              "String"),
    ("OverRange",     "0",                    "String"),
    ("OverRArr",      "",                     "String"),
    # --- Enum option lists ----------------------------------------------------
    ("PEList",        "PE001,PE002,PE005,PE010,PE020,PE050,PE100,PE200", "String"),
    ("LMList",        "L4Ang0d8,L4Ang1d6,L4Ang3d9,L4MAng0d7,L4MSpat5,L5Ang0d3,L5Ang0d46,L5Ang0d4", "String"),
    ("AcqModeList",   "Fixed,FixedTrigd,Swept,Dither",                  "String"),
    ("SlitNo",        "0",                    "String"),
    ("SlitNoList",    "0,1,2,3,4,5,6,7,8,9", "String"),
    ("Connection",    "LowA1L4.txt",          "String"),
    ("ConnList",      "LowA1L4.txt",          "String"),
    ("MonitorOn",     "0",                    "String"),
]


# ---------------------------------------------------------------------------
# Synthetic image generation
# ---------------------------------------------------------------------------

def _make_image(width, height, scan_count=1):
    """
    Return little-endian Int32 pixels for the driver's linux-x86_64 target.
    Content: Gaussian band centred in the energy (X) axis, scaled by scan_count.
    Falls back to a pure-Python implementation if numpy is unavailable.
    """
    peak = 4000 * scan_count
    cx   = width // 2
    sx   = max(width // 10, 1)

    if _HAS_NUMPY:
        x   = np.arange(width, dtype=np.float64)
        row = (peak * np.exp(-0.5 * ((x - cx) / sx) ** 2)).astype(np.int32)
        img = np.tile(row, (height, 1))
        # Add Poisson-like noise
        noise = np.random.randint(0, 51, (height, width), dtype=np.int32)
        return (img + noise).astype("<i4").tobytes()
    else:
        # Pure-Python: compute one row, tile it (no per-pixel noise for speed)
        row_vals = [
            int(peak * math.exp(-0.5 * ((x - cx) / sx) ** 2))
            for x in range(width)
        ]
        row_bytes = struct.pack("<" + "i" * width, *row_vals)
        return row_bytes * height


# ---------------------------------------------------------------------------
# LabVIEW Simulator
# ---------------------------------------------------------------------------

class LabViewSimulator:
    """
    Simulates the LabVIEW A1Soft/GenAcqTE TCP server interface.

    All mutable state is protected by self._lock.
    Socket connections are stored in self._data_conn / self._live_conn and
    protected by their own per-connection locks.
    """

    def __init__(self, json_port=1234, data_port=1235, live_port=1236,
                 frame_rate=1.0, live_rate=3.0):
        self.json_port  = json_port
        self.data_port  = data_port
        self.live_port  = live_port
        self.frame_rate = max(0.05, frame_rate)   # acquisition Hz (updated when 'frames' changes)
        self.live_rate  = max(0.5,  live_rate)    # live-data Hz
        self._nominal_frame_rate = self.frame_rate
        self._base_frames        = next(v for n, v, _ in _PARAM_DEFS if n == "frames")

        # Shared state - all protected by self._lock
        self._lock            = threading.Lock()
        self._params          = {name: [val, typ] for name, val, typ in _PARAM_DEFS}
        self._acq_state       = ACQ_STANDBY
        self._frame_index     = 0
        self._active_scan     = 0
        self._completed_scans = 0
        self._live_streaming  = False

        # Data socket connection - set by the data server thread, read by JSON thread
        self._data_conn      = None
        self._data_conn_lock = threading.Lock()

        # Acquisition thread
        self._acq_thread   = None
        self._acq_stop_evt = threading.Event()

        self._log = logging.getLogger("simulator")

    # -----------------------------------------------------------------------
    # Parameter helpers
    # -----------------------------------------------------------------------

    def _pval(self, name: str, default: Any =None):
        """Return current value of a parameter (no lock - caller must hold it)."""
        entry = self._params.get(name)
        return entry[0] if entry else default

    def _set_param_locked(self, name: str, raw_value) -> None:
        """Update one parameter, coercing to the declared type. Caller holds lock."""
        entry = self._params.get(name)
        if entry is None:
            return
        match entry[1]:
            case "Int":
                try:
                    entry[0] = int(float(raw_value))
                except (ValueError, TypeError):
                    pass
            case "Double":
                try:
                    entry[0] = float(raw_value)
                except (ValueError, TypeError):
                    pass
            case _:
                entry[0] = str(raw_value)

    def _recompute_derived_locked(self, changed=None):
        """
        Recompute interdependent swept-mode energy parameters after a SET,
        mirroring the logic that LabVIEW itself applies on the real instrument.
        `changed` is the set of parameter names explicitly written in this SET call.
        Caller holds self._lock.

        Rules (Swept mode only — Fixed/Dither/FixedTrigd only update EScale):
          centreKe  → shift window keeping width (and numSteps/stepSize) constant
                       → updates startKe, endKe
          startKe   → keep endKe and stepSize fixed → update numSteps
                       (clamp stepSize if numSteps would exceed MAX_NO_OF_STEPS)
          endKe     → keep startKe and stepSize fixed → update numSteps
                       (clamp stepSize if numSteps would exceed MAX_NO_OF_STEPS)
          stepSize  → keep startKe and endKe fixed → update numSteps
                       (clamp to MAX_NO_OF_STEPS if needed)
          numSteps  → keep startKe and stepSize fixed → update endKe
        """
        MAX_STEPS = 8192   # LabVIEW upper limit (ADMBSAnalyser.h: MAX_NO_OF_STEPS)
        changed = changed or set()
        mode = self._pval("acqMode", "Fixed")

        if mode == "Swept":
            start     = float(self._pval("startKe",  57.0))
            end       = float(self._pval("endKe",    61.0))
            step_size = float(self._pval("stepSize",  0.01))
            centre    = float(self._pval("centreKe", 59.0))

            if "centreKe" in changed:
                # Shift the whole window keeping width and numSteps constant.
                width = end - start
                start = centre - width / 2.0
                end   = centre + width / 2.0
                self._params["startKe"][0] = start
                self._params["endKe"][0]   = end

            elif "numSteps" in changed:
                # User set numSteps directly — derive endKe to match.
                num_steps = max(1, int(self._pval("numSteps", 1)))
                end = start + (num_steps - 1) * step_size
                self._params["endKe"][0] = end

            else:
                # startKe, endKe, or stepSize changed — derive numSteps.
                if "stepSize" in changed:
                    # Clamp step size so we don't exceed MAX_STEPS.
                    if step_size > 0.0 and end > start:
                        if (end - start) / step_size > MAX_STEPS:
                            step_size = (end - start) / MAX_STEPS
                            self._params["stepSize"][0] = step_size
                elif "startKe" in changed or "endKe" in changed:
                    # Clamp step size for the new range.
                    if step_size > 0.0 and end > start:
                        if (end - start) / step_size > MAX_STEPS:
                            step_size = (end - start) / MAX_STEPS
                            self._params["stepSize"][0] = step_size

            # Derive numSteps from the (possibly updated) range and step size.
            if step_size > 0.0 and end > start:
                num_steps = max(1, int(round((end - start) / step_size)) + 1)
            else:
                num_steps = max(1, int(self._pval("numSteps", 1)))
            self._params["numSteps"][0] = num_steps

            # Update centreKe to track the window centre.
            self._params["centreKe"][0] = (start + end) / 2.0
            # Update width.
            self._params["width"][0] = end - start

            # Update energy scale parameters.
            self._params["EScaleMin"][0]   = start
            self._params["EScaleMult"][0]  = step_size
            self._params["EScaleMax"][0]   = start + (num_steps - 1) * step_size
            self._params["firstEnergy"][0] = start
            self._params["startKe"][0]     = start
            self._params["endKe"][0]       = end

        else:
            # Fixed / Dither / FixedTrigd: only centreKe may be set.
            # Update EScale centred on centreKe.
            centre    = float(self._pval("centreKe",  59.0))
            step_size = float(self._pval("stepSize", 0.004056))
            num_steps = int(self._pval("numSteps",  992))
            e_min = centre - (num_steps // 2) * step_size
            self._params["EScaleMin"][0]   = e_min
            self._params["EScaleMult"][0]  = step_size
            self._params["EScaleMax"][0]   = e_min + (num_steps - 1) * step_size
            self._params["firstEnergy"][0] = e_min

        # totSteps
        num_scans = int(self._pval("numScans", 0))
        num_steps = int(self._pval("numSteps", 1))
        mode = self._pval("acqMode", "Fixed")
        if mode in ("Fixed", "Dither", "FixedTrigd"):
            self._params["totSteps"][0] = num_scans if num_scans > 0 else 1
        else:
            self._params["totSteps"][0] = (num_steps * num_scans
                                            if num_scans > 0 else num_steps)

        # frame_rate scales inversely with the 'frames' count so that each
        # acquisition step takes frames/base_frames times as long.
        current_frames = int(self._pval("frames", self._base_frames))
        if current_frames > 0:
            self.frame_rate = max(0.05,
                self._nominal_frame_rate * self._base_frames / current_frames)

    # -----------------------------------------------------------------------
    # Image / binary data builders
    # -----------------------------------------------------------------------

    def _image_dims(self):
        """Return (width, height) from current ROI + binning parameters."""
        with self._lock:
            sx   = int(self._pval("startX",   218))
            ex   = int(self._pval("endX",    1209))
            sy   = int(self._pval("startY",   178))
            ey   = int(self._pval("endY",     927))
            binx = max(1, int(self._pval("softBinX", 1)))
            biny = max(1, int(self._pval("softBinY", 1)))
        return max(1, (ex - sx + 1) // binx), max(1, (ey - sy + 1) // biny)

    def _build_acq_stats(self, msg_id):
        """44-byte acquisition status header (GET_ACQ_STATS response)."""
        with self._lock:
            frame_idx   = self._frame_index
            acq_state   = self._acq_state
            active_scan = self._active_scan
        # Byte layout: marker(4) msgId(4) frame_index(4, signed) acq_state(4) active_scan(4) padding(24)
        return struct.pack(">IiiII", MARKER, msg_id, frame_idx, acq_state, active_scan) + b"\x00" * 24

    def _build_image_payload(self, msg_id):
        """44-byte image header + Image1 + Image2 (GET_IMAGE response)."""
        with self._lock:
            frame_idx  = self._frame_index
            acq_state  = self._acq_state
            comp_scans = self._completed_scans
        w, h = self._image_dims()
        img_bytes = w * h * 4
        img1 = _make_image(w, h, scan_count=1)
        img2 = _make_image(w, h, scan_count=max(1, comp_scans))
        header = struct.pack(">IiiIIIIIIII",
                             MARKER, msg_id, frame_idx, acq_state, comp_scans,
                             w, h, img_bytes,
                             w, h, img_bytes)
        return header + img1 + img2

    def _build_live_frame(self):
        """44-byte live-data header (shares the Stats/Data template) + image."""
        with self._lock:
            acq_state = self._acq_state
        w, h = self._image_dims()
        img_bytes = w * h * 4
        img = _make_image(w, h, scan_count=1)
        # Byte layout: marker msgId(unused=-1) index=-1 acqState completedScans=0
        #              width1 height1 len1 width2=0 height2=0 len2=0
        header = struct.pack(">IiiIIIIIIII",
                             MARKER, -1, -1, acq_state, 0,
                             w, h, img_bytes,
                             0, 0, 0)
        return header + img

    # -----------------------------------------------------------------------
    # Data socket writer
    # -----------------------------------------------------------------------

    def _write_data(self, payload):
        """Write binary payload to the data socket. Called from JSON thread."""
        with self._data_conn_lock:
            conn = self._data_conn
        if conn is None:
            self._log.warning("Data socket not connected — cannot write %d bytes", len(payload))
            return
        try:
            conn.sendall(payload)
            self._log.debug("Wrote %d bytes to data socket", len(payload))
        except OSError as exc:
            self._log.error("Data socket write error: %s", exc)

    # -----------------------------------------------------------------------
    # JSON command handlers
    # -----------------------------------------------------------------------

    def _cmd_get(self, values, msg_id):
        with self._lock:
            if values == "*":
                param_list = [{"name": n, "value": v, "type": t}
                              for n, (v, t) in self._params.items()]
            else:
                names = [s.strip() for s in str(values).split(",")]
                param_list = []
                for name in names:
                    entry = self._params.get(name)
                    if entry:
                        param_list.append({"name": name, "value": entry[0], "type": entry[1]})
        return json.dumps({"response": "OK", "id": msg_id, "values": param_list}) + "\r\n"

    def _cmd_set(self, values, msg_id):
        # The driver sends values as a JSON array of single-key objects:
        #   [{"param1": val1}, {"param2": val2}, ...]
        # Normalise that into a plain dict so the rest of the handler is uniform.
        if isinstance(values, list):
            merged = {}
            for item in values:
                if isinstance(item, dict):
                    merged.update(item)
            values = merged
        if not isinstance(values, dict):
            return json.dumps({"response": "ERROR", "id": msg_id,
                               "Error": "SET values must be a JSON object or array"}) + "\r\n"
        with self._lock:
            for name, val in values.items():
                self._set_param_locked(name, val)
            self._recompute_derived_locked(changed=set(values.keys()))
            param_list = [{"name": n, "value": v, "type": t}
                          for n, (v, t) in self._params.items()]
        return json.dumps({"response": "OK", "id": msg_id, "values": param_list}) + "\r\n"

    def _cmd_action(self, values, msg_id):
        """
        Handle an ACTION command.
        Returns (json_response_str, binary_data_or_None).
        binary_data is written to the data socket AFTER the JSON ACK is sent.
        """
        action = str(values).strip()
        self._log.info("ACTION %s", action)

        with self._lock:
            running = (self._acq_state == ACQ_RUNNING)

        match action:
            case "START":
                # Stop any running acquisition first
                self._acq_stop_evt.set()
                if self._acq_thread and self._acq_thread.is_alive():
                    self._acq_thread.join(timeout=2.0)

                with self._lock:
                    mode = self._pval("acqMode", "Fixed")
                    # Fixed/Dither: frame_index starts at 1; Swept: starts at 0
                    self._frame_index     = 0  # will increment to 1 on first tick
                    self._active_scan     = 0
                    self._completed_scans = 0
                    self._acq_state       = ACQ_RUNNING
                    self._live_streaming  = False  # spec: STARTLD is stopped by START
                    self._params["actScans"][0]  = 0
                    self._params["state"][0]     = "RUNNING"

                self._acq_stop_evt.clear()
                self._acq_thread = threading.Thread(target=self._acquisition_loop,
                                                    name="AcqLoop", daemon=True)
                self._acq_thread.start()
                resp = json.dumps({"response": "OK", "id": msg_id, "acqState": True}) + "\r\n"
                return resp, None

            case "STOP":
                self._acq_stop_evt.set()
                with self._lock:
                    self._acq_state              = ACQ_STANDBY
                    self._params["state"][0]     = "STANDBY"
                resp = json.dumps({"response": "OK", "id": msg_id, "acqState": False}) + "\r\n"
                return resp, None

            case "DET_OFF":
                resp = json.dumps({"response": "OK", "id": msg_id, "acqState": False}) + "\r\n"
                return resp, None

            case "STARTLD":
                with self._lock:
                    self._live_streaming = True
                resp = json.dumps({"response": "OK", "id": msg_id, "acqState": running}) + "\r\n"
                return resp, None

            case "GET_ACQ_STATS":
                # Build data before sending ACK (driver reads data socket after ACK)
                stats = self._build_acq_stats(msg_id)
                resp  = json.dumps({"response": "OK", "id": msg_id, "acqState": running}) + "\r\n"
                return resp, stats

            case "GET_IMAGE":
                # Image generation may take time; driver waits for ACK then has 1.5 s to read data
                payload = self._build_image_payload(msg_id)
                resp    = json.dumps({"response": "OK", "id": msg_id, "acqState": running}) + "\r\n"
                return resp, payload

            case _:
                self._log.warning("Unknown action: %r", action)
                resp = json.dumps({"response": "ERROR", "id": msg_id,
                                   "Error": f"Unknown action: {action}"}) + "\r\n"
                return resp, None

    # -----------------------------------------------------------------------
    # Acquisition loop (runs in its own thread)
    # -----------------------------------------------------------------------

    def _acquisition_loop(self):
        self._log.info("Acquisition loop started (frame_rate=%.3f Hz)", self.frame_rate)

        with self._lock:
            num_scans = int(self._pval("numScans", 0))
            mode      = self._pval("acqMode", "Fixed")
            num_steps = int(self._pval("numSteps", 992)) if mode == "Swept" else 1

        scan = 0
        step = 0   # only used in Swept mode

        # Swept mode pre-roll: real analyser emits a few frames with negative
        # frame_index before the sweep proper starts; the driver ignores these.
        if mode == "Swept":
            pre_roll = random.randint(1, 5)
            self._log.debug("Swept pre-roll: %d frame(s)", pre_roll)
            for i in range(pre_roll, 0, -1):
                period = 1.0 / max(0.05, self.frame_rate)
                if self._acq_stop_evt.wait(timeout=period):
                    self._log.info("Acquisition loop stopped during pre-roll")
                    return
                with self._lock:
                    self._frame_index = -i

        while True:
            period = 1.0 / max(0.05, self.frame_rate)
            if self._acq_stop_evt.wait(timeout=period):
                break
            with self._lock:
                if mode in ("Fixed", "Dither"):
                    scan += 1
                    # frame_index is 1-based for Fixed/Dither
                    self._frame_index     = scan
                    self._active_scan     = scan
                    self._completed_scans = scan
                    self._params["actScans"][0] = scan
                    done = (num_scans > 0 and scan >= num_scans)
                else:  # Swept
                    step += 1
                    if step > num_steps:
                        step = 1
                        scan += 1
                        self._completed_scans = scan
                        self._params["actScans"][0] = scan
                    # frame_index is 0-based for Swept
                    self._frame_index   = step - 1
                    self._active_scan   = scan + 1
                    done = (num_scans > 0 and scan >= num_scans and step >= num_steps)

                if done:
                    self._acq_state              = ACQ_STANDBY
                    self._params["state"][0]     = "STANDBY"
                    self._log.info("Acquisition complete (%d scans)", scan)
                    return

        self._log.info("Acquisition loop stopped")

    # -----------------------------------------------------------------------
    # TCP server loops
    # -----------------------------------------------------------------------

    def _run_server(self, port, handler, label):
        """Accept connections on `port` in a loop, calling `handler(conn, addr)`."""
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        srv.bind(("", port))
        srv.listen(5)
        self._log.info("%s server listening on port %d", label, port)
        while True:
            try:
                conn, addr = srv.accept()
                self._log.info("%s connected from %s:%d", label, *addr)
                try:
                    handler(conn, addr)
                except Exception as exc:
                    self._log.error("%s handler error: %s", label, exc)
                finally:
                    try:
                        conn.close()
                    except OSError:
                        pass
                self._log.info("%s disconnected from %s:%d", label, *addr)
            except Exception as exc:
                self._log.error("%s server accept error: %s", label, exc)
                time.sleep(0.5)

    # --- JSON handler ---

    def _json_handler(self, conn, addr):
        buf = b""
        while True:
            try:
                chunk = conn.recv(4096)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.strip()
                if not line:
                    continue
                self._log.debug("JSON RX: %s", line.decode(errors="replace"))
                try:
                    msg = json.loads(line)
                except json.JSONDecodeError as exc:
                    self._log.warning("JSON parse error: %s", exc)
                    continue
                self._dispatch(msg, conn)

    def _dispatch(self, msg, conn):
        cmd    = msg.get("cmd", "")
        msg_id = msg.get("id", 0)
        values = msg.get("values")
        data_payload = None

        match cmd:
            case "GET":
                response = self._cmd_get(values, msg_id)
            case "SET":
                response = self._cmd_set(values, msg_id)
            case "ACTION":
                response, data_payload = self._cmd_action(values, msg_id)
            case _:
                self._log.warning("Unknown command: %r", cmd)
                response = json.dumps({"response": "ERROR", "id": msg_id,
                                       "Error": f"Unknown command: {cmd}"}) + "\r\n"

        self._log.debug("JSON TX: %s", response.rstrip())
        try:
            conn.sendall(response.encode())
        except OSError as exc:
            self._log.error("JSON send failed: %s", exc)
            return

        # Write binary data to data socket AFTER sending the JSON ACK.
        # The driver reads the data socket immediately after receiving the ACK.
        if data_payload:
            self._write_data(data_payload)

    # --- Data socket handler ---

    def _data_handler(self, conn, addr):
        """
        Store the connected data socket so the JSON handler can write to it.
        The driver never sends data on this socket; we just drain any stray bytes.
        """
        with self._data_conn_lock:
            self._data_conn = conn
        self._log.info("Data socket ready")
        try:
            while True:
                chunk = conn.recv(256)
                if not chunk:
                    break
        except OSError:
            pass
        finally:
            with self._data_conn_lock:
                if self._data_conn is conn:
                    self._data_conn = None
        self._log.info("Data socket closed")

    # --- Live-data handler ---

    def _live_handler(self, conn, addr):
        """Stream live-data frames at self.live_rate Hz until the connection drops."""
        interval = 1.0 / self.live_rate
        self._log.info("Live-data socket ready (%.1f Hz)", self.live_rate)
        while True:
            with self._lock:
                streaming = self._live_streaming
            if streaming:
                try:
                    frame = self._build_live_frame()
                    conn.sendall(frame)
                    self._log.debug("Live frame: %d bytes", len(frame))
                except OSError as exc:
                    self._log.warning("Live-data send failed: %s", exc)
                    break
            time.sleep(interval)

    # -----------------------------------------------------------------------
    # Start
    # -----------------------------------------------------------------------

    def start(self):
        """Start all three server threads and block until KeyboardInterrupt."""
        servers = [
            (self.json_port, self._json_handler, "JSON"),
            (self.data_port, self._data_handler, "Data"),
            (self.live_port, self._live_handler, "Live"),
        ]
        for port, handler, label in servers:
            threading.Thread(target=self._run_server,
                             args=(port, handler, label),
                             name=f"{label}Server",
                             daemon=True).start()

        self._log.info(
            "Simulator ready  JSON=:%d  Data=:%d  Live=:%d  frame_rate=%.1f Hz",
            self.json_port, self.data_port, self.live_port, self.frame_rate,
        )
        if not _HAS_NUMPY:
            self._log.warning(
                "numpy not found — using slow pure-Python image generation. "
                "Install numpy for faster image synthesis."
            )
        try:
            while True:
                time.sleep(1)
        except KeyboardInterrupt:
            self._log.info("Simulator stopped.")


# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------

def main():
    p = argparse.ArgumentParser(
        description="LabVIEW Analyser Simulator for ADMBSAnalyser EPICS driver",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    p.add_argument("--json-port",  type=int,   default=1234,
                   help="TCP port for JSON control channel")
    p.add_argument("--data-port",  type=int,   default=1235,
                   help="TCP port for binary data channel")
    p.add_argument("--live-port",  type=int,   default=1236,
                   help="TCP port for live-data channel")
    p.add_argument("--frame-rate", type=float, default=1.0,
                   help="Acquisition frame/scan rate in Hz")
    p.add_argument("--live-rate",  type=float, default=3.0,
                   help="Live-data streaming rate in Hz")
    p.add_argument("--log-level",  default="INFO",
                   choices=["DEBUG", "INFO", "WARNING", "ERROR"],
                   help="Logging verbosity")
    args = p.parse_args()

    logging.basicConfig(
        format="%(asctime)s.%(msecs)03d [%(levelname)s] %(threadName)-14s %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
        level=getattr(logging, args.log_level),
        stream=sys.stdout,
    )

    sim = LabViewSimulator(
        json_port  = args.json_port,
        data_port  = args.data_port,
        live_port  = args.live_port,
        frame_rate = args.frame_rate,
        live_rate  = args.live_rate,
    )
    sim.start()


if __name__ == "__main__":
    main()
