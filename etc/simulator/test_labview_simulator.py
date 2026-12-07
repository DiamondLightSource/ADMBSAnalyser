"""
test_labview_simulator.py
=========================
Protocol-level regression tests for the LabVIEW Analyser Simulator
(etc/simulator/labview_simulator.py).

These tests exercise the full network interface — they start the simulator as a
subprocess, connect real TCP sockets, and verify correct JSON and binary
responses.  They act as a guard against breaking changes to both the simulator
and the protocol specification it implements.

Requires Python >= 3.10 and the packages in etc/simulator/requirements-simulator.txt.
Set up a virtual environment once, then activate it before running:

  uv venv --python 3.11 etc/simulator/.venv
  uv pip install --python etc/simulator/.venv/bin/python -r etc/simulator/requirements-simulator.txt

Running:
  # From the repository root:
  pytest etc/simulator/test_labview_simulator.py -v

  # Run one group only:
  pytest etc/simulator/test_labview_simulator.py -v -k "acquisition"

  # With coverage:
  pytest etc/simulator/test_labview_simulator.py --cov=etc/simulator/labview_simulator -v
"""

from __future__ import annotations

import json
import os
import socket
import struct
import subprocess
import sys
import time
from typing import Any

import pytest

import labview_simulator

# ---------------------------------------------------------------------------
# Configuration
# ---------------------------------------------------------------------------

JSON_PORT  = 15234   # Use non-default ports so the tests don't clash with a
DATA_PORT  = 15235   # running development instance on 1234/1235/1236.
LIVE_PORT  = 15236

SIMULATOR  = os.path.join(os.path.dirname(__file__), "labview_simulator.py")

MARKER     = 0xF0F0
TIMEOUT    = 5.0     # socket read timeout (seconds)

# ---------------------------------------------------------------------------
# Fixtures
# ---------------------------------------------------------------------------


@pytest.fixture(scope="module")
def simulator():
    """
    Start the simulator subprocess once for the whole module.
    Yields (json_port, data_port, live_port) and tears down afterwards.
    """
    cmd = [
        sys.executable, os.path.abspath(SIMULATOR),
        "--json-port", str(JSON_PORT),
        "--data-port", str(DATA_PORT),
        "--live-port", str(LIVE_PORT),
        "--frame-rate", "5.0",   # fast enough for timing tests to complete quickly
        "--live-rate",  "5.0",
        "--log-level",  "WARNING",
    ]
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )

    # Wait until all three ports are accepting connections (up to 5 s)
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        try:
            for port in (JSON_PORT, DATA_PORT, LIVE_PORT):
                s = socket.create_connection(("localhost", port), timeout=0.5)
                s.close()
            break
        except OSError:
            time.sleep(0.1)
    else:
        proc.terminate()
        pytest.fail("Simulator did not start within 5 seconds")

    yield JSON_PORT, DATA_PORT, LIVE_PORT

    proc.terminate()
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()


@pytest.fixture
def json_sock(simulator):
    """Fresh JSON control socket for each test."""
    s = socket.create_connection(("localhost", simulator[0]), timeout=TIMEOUT)
    yield s
    s.close()


@pytest.fixture
def data_sock(simulator):
    """Fresh data socket for each test."""
    s = socket.create_connection(("localhost", simulator[1]), timeout=TIMEOUT)
    time.sleep(0.05)   # allow simulator accept-thread to register the connection
    yield s
    s.close()


@pytest.fixture
def live_sock(simulator):
    """Fresh live-data socket for each test."""
    s = socket.create_connection(("localhost", simulator[2]), timeout=TIMEOUT)
    yield s
    s.close()


# ---------------------------------------------------------------------------
# Helper utilities
# ---------------------------------------------------------------------------


def send_cmd(sock: socket.socket, cmd: dict[str, Any]) -> dict[str, Any]:
    """Send one JSON command and return the parsed response."""
    sock.sendall((json.dumps(cmd) + "\r\n").encode())
    buf = b""
    while b"\n" not in buf:
        chunk = sock.recv(4096)
        assert chunk, "Connection closed by simulator"
        buf += chunk
    return json.loads(buf.split(b"\n")[0])


def recv_exact(sock: socket.socket, n: int) -> bytes:
    """Receive exactly n bytes from sock."""
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        assert chunk, f"Connection closed after {len(data)} of {n} expected bytes"
        data += chunk
    return data


def param_map(response: dict[str, Any]) -> dict[str, Any]:
    """Return {name: value} dict from a GET/SET response values list."""
    return {p["name"]: p["value"] for p in response["values"]}


def param_type_map(response: dict[str, Any]) -> dict[str, str]:
    """Return {name: type} dict from a GET/SET response values list."""
    return {p["name"]: p["type"] for p in response["values"]}


def stop_acq(sock: socket.socket, msg_id: int = 99) -> None:
    """Send ACTION STOP and assert it succeeds (test teardown helper)."""
    r = send_cmd(sock, {"cmd": "ACTION", "id": msg_id, "values": "STOP"})
    assert r["response"] == "OK"


@pytest.mark.parametrize("use_numpy", [False, True])
def test_image_pixels_match_little_endian_driver(monkeypatch, use_numpy):
    if use_numpy and not labview_simulator._HAS_NUMPY:
        pytest.skip("NumPy is not installed")
    monkeypatch.setattr(labview_simulator, "_HAS_NUMPY", use_numpy)
    if use_numpy:
        monkeypatch.setattr(
            labview_simulator.np.random, "randint",
            lambda low, high, size, dtype: labview_simulator.np.zeros(size, dtype=dtype),
        )
    assert labview_simulator._make_image(1, 2, scan_count=2) == struct.pack("<ii", 8000, 8000)


# ---------------------------------------------------------------------------
# 1. Connection tests
# ---------------------------------------------------------------------------


class TestConnection:
    def test_json_port_accepts_connection(self, simulator):
        s = socket.create_connection(("localhost", simulator[0]), timeout=TIMEOUT)
        s.close()

    def test_data_port_accepts_connection(self, simulator):
        s = socket.create_connection(("localhost", simulator[1]), timeout=TIMEOUT)
        s.close()

    def test_live_port_accepts_connection(self, simulator):
        s = socket.create_connection(("localhost", simulator[2]), timeout=TIMEOUT)
        s.close()

    def test_reconnection_accepted(self, simulator):
        """Simulator must accept a second connection after the first closes."""
        for _ in range(2):
            s = socket.create_connection(("localhost", simulator[0]), timeout=TIMEOUT)
            s.close()

    def test_multiple_simultaneous_connections(self, simulator):
        """All three sockets can be open at the same time."""
        socks = [
            socket.create_connection(("localhost", p), timeout=TIMEOUT)
            for p in simulator
        ]
        for s in socks:
            s.close()


# ---------------------------------------------------------------------------
# 2. GET command
# ---------------------------------------------------------------------------


class TestGetCommand:
    def test_get_all_returns_ok(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 1, "values": "*"})
        assert r["response"] == "OK"

    def test_get_all_echoes_id(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 42, "values": "*"})
        assert r["id"] == 42

    def test_get_all_returns_values_list(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 1, "values": "*"})
        assert isinstance(r["values"], list)
        assert len(r["values"]) > 0

    def test_get_all_each_entry_has_name_value_type(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 1, "values": "*"})
        for entry in r["values"]:
            assert "name"  in entry
            assert "value" in entry
            assert "type"  in entry

    def test_get_specific_parameter(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 2, "values": "centreKe"})
        assert r["response"] == "OK"
        p = param_map(r)
        assert "centreKe" in p

    def test_get_multiple_parameters(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 3, "values": "centreKe,frames,acqMode"})
        assert r["response"] == "OK"
        p = param_map(r)
        assert "centreKe"  in p
        assert "frames"    in p
        assert "acqMode"   in p

    def test_get_default_acq_mode(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 4, "values": "acqMode"})
        p = param_map(r)
        assert p["acqMode"] == "Fixed"

    def test_get_default_frames(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 5, "values": "frames"})
        p = param_map(r)
        assert p["frames"] == 1000

    def test_get_default_escalemin(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 6, "values": "EScaleMin"})
        p = param_map(r)
        assert abs(float(p["EScaleMin"]) - 57.686832) < 1e-4

    def test_get_default_roi(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 7, "values": "*"})
        p = param_map(r)
        assert p["startX"] == 218
        assert p["endX"]   == 1209
        assert p["startY"] == 178
        assert p["endY"]   == 927

    def test_get_enum_lists_present(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 8, "values": "*"})
        p = param_map(r)
        assert "PEList"       in p
        assert "LMList"       in p
        assert "AcqModeList"  in p
        assert "SlitNoList"   in p

    def test_get_acq_mode_list_contents(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 9, "values": "AcqModeList"})
        p = param_map(r)
        modes = p["AcqModeList"].split(",")
        for expected in ("Fixed", "Swept", "Dither"):
            assert expected in modes

    def test_get_param_types_correct(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "GET", "id": 10, "values": "*"})
        t = param_type_map(r)
        assert t["frames"]    == "Int"
        assert t["centreKe"]  == "Double"
        assert t["acqMode"]   == "String"

    def test_get_id_zero(self, json_sock):
        """id=0 is valid; simulator must echo it."""
        r = send_cmd(json_sock, {"cmd": "GET", "id": 0, "values": "frames"})
        assert r["id"] == 0

    def test_get_monotonic_ids_accepted(self, json_sock):
        for i in range(1, 6):
            r = send_cmd(json_sock, {"cmd": "GET", "id": i, "values": "frames"})
            assert r["response"] == "OK"
            assert r["id"] == i


# ---------------------------------------------------------------------------
# 3. SET command
# ---------------------------------------------------------------------------


class TestSetCommand:
    def test_set_returns_ok(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"frames": "500"}})
        assert r["response"] == "OK"

    def test_set_echoes_id(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "SET", "id": 77, "values": {"frames": "500"}})
        assert r["id"] == 77

    def test_set_updates_integer_param(self, json_sock):
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"frames": "250"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 2, "values": "frames"})
        assert param_map(r)["frames"] == 250

    def test_set_updates_double_param(self, json_sock):
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"centreKe": "123.456"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 2, "values": "centreKe"})
        assert abs(float(param_map(r)["centreKe"]) - 123.456) < 1e-3

    def test_set_updates_string_param(self, json_sock):
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"acqMode": "Swept"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 2, "values": "acqMode"})
        assert param_map(r)["acqMode"] == "Swept"
        # Restore
        send_cmd(json_sock, {"cmd": "SET", "id": 3, "values": {"acqMode": "Fixed"}})

    def test_set_multiple_params_at_once(self, json_sock):
        send_cmd(json_sock, {"cmd": "SET", "id": 1,
                             "values": {"frames": "800", "numScans": "3"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 2, "values": "frames,numScans"})
        p = param_map(r)
        assert p["frames"]   == 800
        assert p["numScans"] == 3

    def test_set_returns_full_param_list(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"frames": "100"}})
        assert isinstance(r["values"], list)
        assert len(r["values"]) > 10   # full parameter list, not just the set param

    def test_set_non_dict_values_returns_error(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": "bad"})
        assert r["response"] == "ERROR"

    def test_set_swept_recomputes_escale(self, json_sock):
        """Setting swept-mode energy parameters must update derived scale params."""
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"acqMode": "Swept"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 2, "values": {"stepSize": "0.01"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 3, "values": {"startKe": "50.0"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 4, "values": {"endKe": "60.0"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 5,
                                 "values": "EScaleMin,EScaleMult,numSteps"})
        p = param_map(r)
        assert abs(float(p["EScaleMin"])  - 50.0) < 1e-4
        assert abs(float(p["EScaleMult"]) - 0.01) < 1e-5
        # numSteps = (60-50)/0.01 + 1 = 1001
        assert int(p["numSteps"]) == 1001
        # Restore
        send_cmd(json_sock, {"cmd": "SET", "id": 6, "values": {"acqMode": "Fixed"}})

    def test_set_numsteps_directly_in_swept_mode(self, json_sock):
        """Setting numSteps directly in Swept mode must adjust endKe, not be overwritten."""
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"acqMode": "Swept"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 2, "values": {"startKe": "50.0"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 3, "values": {"stepSize": "0.01"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 4, "values": {"numSteps": "500"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 5, "values": "numSteps,endKe"})
        p = param_map(r)
        assert int(p["numSteps"]) == 500
        # endKe = startKe + (numSteps-1)*stepSize = 50 + 499*0.01 = 54.99
        assert abs(float(p["endKe"]) - 54.99) < 1e-3
        # Restore
        send_cmd(json_sock, {"cmd": "SET", "id": 6, "values": {"acqMode": "Fixed"}})

    def test_set_stepsize_updates_numsteps_in_swept_mode(self, json_sock):
        """Changing stepSize in Swept mode recomputes numSteps, keeping start/end fixed."""
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"acqMode": "Swept"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 2, "values": {"startKe": "50.0"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 3, "values": {"endKe": "60.0"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 4, "values": {"stepSize": "0.02"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 5,
                                 "values": "numSteps,startKe,endKe"})
        p = param_map(r)
        # numSteps = (60-50)/0.02 + 1 = 501
        assert int(p["numSteps"]) == 501
        assert abs(float(p["startKe"]) - 50.0) < 1e-4
        assert abs(float(p["endKe"])   - 60.0) < 1e-4
        # Restore
        send_cmd(json_sock, {"cmd": "SET", "id": 6, "values": {"acqMode": "Fixed"}})

    def test_set_centreke_shifts_window_in_swept_mode(self, json_sock):
        """Changing centreKe in Swept mode shifts startKe/endKe, keeping width fixed."""
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"acqMode": "Swept"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 2, "values": {"startKe": "50.0"}})
        send_cmd(json_sock, {"cmd": "SET", "id": 3, "values": {"endKe": "60.0"}})   # width=10
        send_cmd(json_sock, {"cmd": "SET", "id": 4, "values": {"centreKe": "70.0"}})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 5,
                                 "values": "startKe,endKe,centreKe"})
        p = param_map(r)
        # centre=70, width=10 → start=65, end=75
        assert abs(float(p["startKe"])  - 65.0) < 1e-4
        assert abs(float(p["endKe"])    - 75.0) < 1e-4
        assert abs(float(p["centreKe"]) - 70.0) < 1e-4
        # Restore
        send_cmd(json_sock, {"cmd": "SET", "id": 6, "values": {"acqMode": "Fixed"}})

    # --- Driver array format (values is a list of single-key objects) ----------

    def test_set_array_format_returns_ok(self, json_sock):
        """Driver sends SET values as a JSON array of single-key objects."""
        r = send_cmd(json_sock, {"cmd": "SET", "id": 10,
                                 "values": [{"frames": 500}]})
        assert r["response"] == "OK"

    def test_set_array_format_updates_param(self, json_sock):
        """Array-format SET must update the parameter correctly."""
        send_cmd(json_sock, {"cmd": "SET", "id": 10,
                             "values": [{"frames": 333}]})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 11, "values": "frames"})
        assert param_map(r)["frames"] == 333

    def test_set_array_format_multiple_params(self, json_sock):
        """Array-format SET with several parameters (as the driver sends on init)."""
        send_cmd(json_sock, {"cmd": "SET", "id": 10,
                             "values": [{"frames": 200}, {"numScans": 5}]})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 11, "values": "frames,numScans"})
        p = param_map(r)
        assert p["frames"]   == 200
        assert p["numScans"] == 5


# ---------------------------------------------------------------------------
# 4. ACTION command — non-acquisition actions
# ---------------------------------------------------------------------------


class TestActionBasic:
    def test_stop_returns_ok(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STOP"})
        assert r["response"] == "OK"

    def test_stop_acq_state_false(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STOP"})
        assert r["acqState"] == False

    def test_det_off_returns_ok(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "DET_OFF"})
        assert r["response"] == "OK"

    def test_startld_returns_ok(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 3, "values": "STARTLD"})
        assert r["response"] == "OK"

    def test_unknown_action_returns_error(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 4, "values": "BOGUS_ACTION"})
        assert r["response"] == "ERROR"
        assert "Error" in r

    def test_action_echoes_id(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 55, "values": "STOP"})
        assert r["id"] == 55


# ---------------------------------------------------------------------------
# 5. GET_ACQ_STATS — data-channel binary response
# ---------------------------------------------------------------------------


class TestGetAcqStats:
    def test_stats_returns_json_ok(self, json_sock, data_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "GET_ACQ_STATS"})
        assert r["response"] == "OK"

    def test_stats_writes_exactly_44_bytes(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        assert len(data) == 44

    def test_stats_marker_correct(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        marker = struct.unpack(">I", data[0:4])[0]
        assert marker == MARKER

    def test_stats_acq_state_standby_before_start(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STOP"})
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        acq_state = struct.unpack(">I", data[12:16])[0]
        assert acq_state == 0   # ACQ_STANDBY

    def test_stats_msgid_echoed(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 42, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        msg_id = struct.unpack(">i", data[4:8])[0]
        assert msg_id == 42

    def test_stats_fields_parseable(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        marker, msg_id, frame_idx, acq_state, active_scan = struct.unpack(">IiiII", data[:20])
        assert marker == MARKER
        assert acq_state in (0, 1, 2)
        assert active_scan >= 0


# ---------------------------------------------------------------------------
# 6. ACTION START / GET_IMAGE / STOP — acquisition flow
# ---------------------------------------------------------------------------


class TestAcquisitionFlow:
    def test_start_returns_ok(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        assert r["response"] == "OK"
        stop_acq(json_sock, 99)

    def test_start_acq_state_true(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        assert r["acqState"] == True
        stop_acq(json_sock, 99)

    def test_stats_acq_state_running_after_start(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.1)   # let the acquisition loop set state
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        acq_state = struct.unpack(">I", data[12:16])[0]
        assert acq_state == 1   # ACQ_RUNNING
        stop_acq(json_sock, 99)

    def test_frame_index_advances(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})

        def read_frame_index():
            send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_ACQ_STATS"})
            d = recv_exact(data_sock, 44)
            return struct.unpack(">i", d[8:12])[0]

        # At 5 Hz the frame counter must advance within 1 second
        time.sleep(1.0)
        idx = read_frame_index()
        assert idx >= 1, f"Frame index should have advanced, got {idx}"
        stop_acq(json_sock, 99)

    def test_get_image_returns_json_ok(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        r = send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_IMAGE"})
        assert r["response"] == "OK"
        # Drain the data socket so it is clean for the next test
        hdr = recv_exact(data_sock, 44)
        _, _, _, _, _, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        recv_exact(data_sock, b1 + b2)
        stop_acq(json_sock, 99)

    def test_get_image_header_marker(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_IMAGE"})
        hdr = recv_exact(data_sock, 44)
        marker = struct.unpack(">I", hdr[0:4])[0]
        assert marker == MARKER
        _, _, _, _, _, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        recv_exact(data_sock, b1 + b2)
        stop_acq(json_sock, 99)

    def test_get_image_msgid_echoed(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 77, "values": "GET_IMAGE"})
        hdr = recv_exact(data_sock, 44)
        msg_id = struct.unpack(">i", hdr[4:8])[0]
        assert msg_id == 77
        _, _, _, _, _, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        recv_exact(data_sock, b1 + b2)
        stop_acq(json_sock, 99)

    def test_get_image_correct_dimensions(self, json_sock, data_sock):
        """Image dimensions must match ROI: (endX-startX+1) × (endY-startY+1)."""
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_IMAGE"})
        hdr = recv_exact(data_sock, 44)
        _, _, _, _, _, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        assert w1 == 992   # endX(1209) - startX(218) + 1
        assert h1 == 750   # endY(927)  - startY(178) + 1
        recv_exact(data_sock, b1 + b2)
        stop_acq(json_sock, 99)

    def test_get_image_byte_lengths_consistent(self, json_sock, data_sock):
        """Declared byte lengths must equal width × height × 4."""
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_IMAGE"})
        hdr = recv_exact(data_sock, 44)
        _, _, _, _, _, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        assert b1 == w1 * h1 * 4
        assert b2 == w2 * h2 * 4
        recv_exact(data_sock, b1 + b2)
        stop_acq(json_sock, 99)

    def test_get_image_data_complete(self, json_sock, data_sock):
        """Simulator must send exactly b1+b2 image bytes after the header."""
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_IMAGE"})
        hdr = recv_exact(data_sock, 44)
        _, _, _, _, completed, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        images = recv_exact(data_sock, b1 + b2)
        assert len(images) == b1 + b2
        center1 = struct.unpack_from("<i", images, (w1 // 2) * 4)[0]
        center2 = struct.unpack_from("<i", images, b1 + (w2 // 2) * 4)[0]
        assert 4000 <= center1 <= 4050
        assert 4000 * max(1, completed) <= center2 <= 4000 * max(1, completed) + 50
        stop_acq(json_sock, 99)

    def test_get_image_two_images_returned(self, json_sock, data_sock):
        """Both Image1 and Image2 arrays must be present and independently sized."""
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.3)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "GET_IMAGE"})
        hdr = recv_exact(data_sock, 44)
        _, _, _, _, _, w1, h1, b1, w2, h2, b2 = struct.unpack(">IiiIIIIIIII", hdr)
        assert b1 > 0
        assert b2 > 0
        recv_exact(data_sock, b1 + b2)
        stop_acq(json_sock, 99)

    def test_stop_after_start_sets_standby(self, json_sock, data_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "START"})
        time.sleep(0.2)
        stop_acq(json_sock, 2)
        time.sleep(0.1)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 3, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        acq_state = struct.unpack(">I", data[12:16])[0]
        assert acq_state == 0   # ACQ_STANDBY

    def test_start_stop_start_cycle(self, json_sock):
        """Simulator must accept a second START after STOP without errors."""
        for i in range(2):
            r = send_cmd(json_sock, {"cmd": "ACTION", "id": i*2+1, "values": "START"})
            assert r["response"] == "OK"
            time.sleep(0.1)
            r = send_cmd(json_sock, {"cmd": "ACTION", "id": i*2+2, "values": "STOP"})
            assert r["response"] == "OK"

    def test_acquisition_completes_when_numscans_reached(self, json_sock, data_sock):
        """With numScans=2 at 5 Hz the acquisition must finish within 2 seconds."""
        send_cmd(json_sock, {"cmd": "SET", "id": 1, "values": {"numScans": "2"}})
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "START"})
        time.sleep(2.0)   # 2 scans × 0.2 s each = 0.4 s; plenty of margin
        send_cmd(json_sock, {"cmd": "ACTION", "id": 3, "values": "GET_ACQ_STATS"})
        data = recv_exact(data_sock, 44)
        acq_state = struct.unpack(">I", data[12:16])[0]
        assert acq_state == 0, f"Acquisition should have completed, acq_state={acq_state}"
        # Reset numScans to 0 (run-until-stop mode)
        send_cmd(json_sock, {"cmd": "SET", "id": 4, "values": {"numScans": "0"}})


# ---------------------------------------------------------------------------
# 7. Live-data stream
# ---------------------------------------------------------------------------


class TestLiveData:
    def test_startld_enables_streaming(self, json_sock, live_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STARTLD"})
        # At 5 Hz a frame should arrive within 1 s
        live_sock.settimeout(1.5)
        hdr = recv_exact(live_sock, 44)
        marker = struct.unpack(">I", hdr[0:4])[0]
        assert marker == MARKER
        byte_len = struct.unpack(">I", hdr[28:32])[0]
        recv_exact(live_sock, byte_len)

    def test_live_frame_header_fields(self, json_sock, live_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STARTLD"})
        live_sock.settimeout(1.5)
        hdr = recv_exact(live_sock, 44)
        marker, msg_id, frame_idx, acq_state, completed_scans, width, height, byte_len, w2, h2, b2 = \
            struct.unpack(">IiiIIIIIIII", hdr)
        assert marker    == MARKER
        assert frame_idx == -1     # live frames always use index -1
        assert width     > 0
        assert height    > 0
        assert byte_len  == width * height * 4
        recv_exact(live_sock, byte_len)

    def test_live_frame_data_complete(self, json_sock, live_sock):
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STARTLD"})
        live_sock.settimeout(1.5)
        hdr = recv_exact(live_sock, 44)
        width = struct.unpack(">I", hdr[20:24])[0]
        byte_len = struct.unpack(">I", hdr[28:32])[0]
        data = recv_exact(live_sock, byte_len)
        assert len(data) == byte_len
        assert 4000 <= struct.unpack_from("<i", data, (width // 2) * 4)[0] <= 4050

    def test_live_stream_stops_when_start_issued(self, json_sock, live_sock):
        """START must stop the live-data stream (per protocol spec)."""
        send_cmd(json_sock, {"cmd": "ACTION", "id": 1, "values": "STARTLD"})
        # Consume one frame first
        live_sock.settimeout(1.5)
        hdr = recv_exact(live_sock, 44)
        byte_len = struct.unpack(">I", hdr[28:32])[0]
        recv_exact(live_sock, byte_len)
        # Now send START — live streaming should stop
        send_cmd(json_sock, {"cmd": "ACTION", "id": 2, "values": "START"})
        time.sleep(0.5)
        send_cmd(json_sock, {"cmd": "ACTION", "id": 3, "values": "STOP"})


# ---------------------------------------------------------------------------
# 8. Unknown command
# ---------------------------------------------------------------------------


class TestUnknownCommand:
    def test_unknown_cmd_returns_error(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "BOGUS", "id": 1, "values": "*"})
        assert r["response"] == "ERROR"

    def test_data_cmd_removed_returns_error(self, json_sock):
        """DATA command was removed in commit 90633f7; must now return ERROR."""
        r = send_cmd(json_sock, {"cmd": "DATA", "id": 1, "index": 1})
        assert r["response"] == "ERROR"

    def test_unknown_cmd_echoes_id(self, json_sock):
        r = send_cmd(json_sock, {"cmd": "BOGUS", "id": 77, "values": "*"})
        assert r["id"] == 77

    def test_connection_usable_after_unknown_cmd(self, json_sock):
        """A bad command must not kill the connection."""
        send_cmd(json_sock, {"cmd": "BOGUS", "id": 1})
        r = send_cmd(json_sock, {"cmd": "GET", "id": 2, "values": "frames"})
        assert r["response"] == "OK"


# ---------------------------------------------------------------------------
# 9. Protocol robustness
# ---------------------------------------------------------------------------


class TestRobustness:
    def test_sequential_commands_all_succeed(self, json_sock):
        """Ten back-to-back commands must all return OK."""
        for i in range(1, 11):
            r = send_cmd(json_sock, {"cmd": "GET", "id": i, "values": "frames"})
            assert r["response"] == "OK", f"Command {i} failed"

    def test_id_always_echoed(self, json_sock):
        """Every response must echo back the exact id from the command."""
        for i in (0, 1, 100, 65535):
            r = send_cmd(json_sock, {"cmd": "GET", "id": i, "values": "frames"})
            assert r["id"] == i, f"id mismatch for {i}: got {r['id']}"

    def test_response_is_valid_json(self, json_sock):
        """Every line sent by the simulator must parse as valid JSON."""
        sock = json_sock
        sock.sendall((json.dumps({"cmd": "GET", "id": 1, "values": "*"}) + "\r\n").encode())
        buf = b""
        while b"\n" not in buf:
            buf += sock.recv(4096)
        line = buf.split(b"\n")[0]
        parsed = json.loads(line)  # must not raise
        assert isinstance(parsed, dict)
