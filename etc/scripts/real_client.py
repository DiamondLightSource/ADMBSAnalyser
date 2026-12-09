#! python3
"""
Minimal, headless TCP client for the electron analyser (real hardware or simulator).

--------------------------------------------------
--> python real_client.py --sweep-test

Connects to the JSON command port and the binary data port, applies a fixed set
of acquisition parameters, then runs a number of START/STOP acquisition cycles,
saving the final image of each iteration into a single stacked .npy file.
Based on the protocol used by client_simulator.py, but without the GUI/threading.

--------------------------------------------------
--> python real_client.py --flood-test 5
--> python real_client.py --flood-test 5 --with-image

Applies acquisition parameters, starts an acquisition and sends a flood of frames to the server,
optionally saving the resulting image.
Adds a meaningful report of the acquisition results, including the number of frames received and any errors encountered:
e.g. achieved request rate (req/s), JSON-side id mismatches (control-channel backlog), data-port matched/unmatched/corrupt
frame counts (data-channel backlog / the "all-zero response" failure mode seen before), backlog depth (how many stale frames
get skipped per request), round-trip latency (min/median/max), "acqState" breakdown (standby/running/moving) of matched frames.

==>'GET_ACQ_STATS' alone is not the bottleneck (measured 0.4ms to 5.0ms latency).
LabVIEW comfortably answers this trivial status query at ~55x the driver's actual poll rate (50-100Hz) with zero backlog,
even while genuinely running a scan.
==>'GET_IMAGE' is the actual bottleneck (measured 66.6ms to 70.9ms latency for a 40ms exposure image).
It requires a much larger transfer (44-byte header + up to two full pixel arrays), which can limit the achievable request rate.
LabVIEW is answering every single request correctly — it's just that each GET_IMAGE genuinely takes ~67ms end-to-end for full-size images.
Internally, Labview can achieve a real internal cadence of ~40ms/frame; each GET_IMAGE round trip is ~1.7x slower than LabVIEW's own frame period.

--------------------------------------------------
--> python real_client.py --size-test 15 1,2,4,8

Applies a size-comparison mode to evaluate the impact of different image resolutions on the acquisition performance
(first arg = samples per size, second = comma-separated bin factors).

==> That ~67ms scales with image size (network/transfer-bound, would improve with a smaller ROI/binning).
bin	    bytes	    latency	    throughput
1	    3,453,560	67.8ms	    ~50.9 MB/s
2	    862,356	    17.9ms	    ~48.2 MB/s
4	    214,656	    4.5ms	    ~47.7 MB/s
8	    53,148	    1.3ms	    ~40.9 MB/s

--------------------------------------------------
CONCLUSIONS:
GET_IMAGE latency scales essentially linearly with byte count (48-51 MB/s throughput held constant from 53KB up to 3.4MB)
with only ~1-2ms of fixed overhead on top.
The actual lever is image size vs. exposure/scan speed, i.e. a genuine spatial-resolution-vs-temporal-fidelity trade-off
for the beamline scientist to decide per experiment (how much binning is acceptable for a given analysis).

"""

import json
import random
import socket
import sys
import time

import numpy

# ==========================================================================
# CONFIG
# ==========================================================================
HOST = "x.x.x.x"  # or 'localhost'; set to the real analyser host
JSON_PORT = 1234
DATA_PORT = 1235

# TODO: placeholder values - adjust to real acquisition settings as needed.
PARAMETERS = {
    "acqMode": "FixedTrigd",
    "numScans": 1,
    "lensMode": "L4Ang0d8",
    "passEnergy": "PE020",
    "frames": 500,
    "stepSize": 0.02,
    "numSteps": 100,
    "centreKe": 20.0,
    # Fixed baseline so results don't depend on binning left over from a
    # previous --size-test run (which changes softBinX/softBinY and never
    # resets them -- LabVIEW keeps whatever binning was last set).
    "softBinX": 1,
    "softBinY": 1,
}

STARTUP_DELAY_S = 1
NUM_ITERATIONS = 1
POLL_INTERVAL_S = 0.2
ACQ_TIMEOUT_S = 60
OUTPUT_PATH = "acquired_images.npy"

# 44-byte frame header offsets (big-endian), shared by GET_ACQ_STATS/GET_IMAGE replies:
# marker, msgId, index, acqState, completedScans, width1, height1, len1, width2, height2, len2.
HEADER_SIZE = 44


class ServerDisconnected(Exception):
    pass


class FrameNotReady(Exception):
    """Raised when a data-port read times out before any bytes arrive (not yet fatal)."""
    pass


# ==========================================================================
# JSON COMMAND BUILDERS
# ==========================================================================
def cmd_set(par, val):
    return '{{"cmd":"SET","id":{},"values":{{"{}":"{}"}}}}'.format(random.randrange(100), par, val)


def cmd_start():
    return '{{"cmd":"ACTION","id":{},"values":"START"}}'.format(random.randrange(100))


def cmd_stop():
    return '{{"cmd":"ACTION","id":{},"values":"STOP"}}'.format(random.randrange(100))


def cmd_get_acq_stats(id_=None):
    return '{{"cmd":"ACTION","id":{},"values":"GET_ACQ_STATS"}}'.format(id_ if id_ is not None else random.randrange(100))


def cmd_get_image(id_=None):
    return '{{"cmd":"ACTION","id":{},"values":"GET_IMAGE"}}'.format(id_ if id_ is not None else random.randrange(100))


# ==========================================================================
# SOCKET HELPERS
# ==========================================================================
def configure_socket(sock, timeout_s=3):
    sock.settimeout(timeout_s)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
    return sock


def connect_to_server():
    json_sock = configure_socket(socket.socket(socket.AF_INET, socket.SOCK_STREAM))
    data_sock = configure_socket(socket.socket(socket.AF_INET, socket.SOCK_STREAM))
    try:
        json_sock.connect((HOST, JSON_PORT))
        data_sock.connect((HOST, DATA_PORT))
    except (ConnectionRefusedError, TimeoutError, OSError):
        json_sock.close()
        data_sock.close()
        raise
    return json_sock, data_sock


def send_msg(json_sock, cmd):
    """Send a JSON command and read back the \\r\\n-terminated reply."""
    json_sock.sendall((cmd + "\r\n").encode())

    string = ""
    char_ret = False
    start_time = time.time()
    while True:
        try:
            data = json_sock.recv(1)
        except (ConnectionResetError, OSError) as exc:
            raise ServerDisconnected(f"JSON recv failed: {exc}")
        if data == b"":
            raise ServerDisconnected("JSON socket closed by server")
        if data == b"\r":
            char_ret = True
        elif data == b"\n" and char_ret:
            break
        elif time.time() - start_time > 5:
            raise ServerDisconnected("JSON reply timeout")
        else:
            char_ret = False
            string += data.decode("utf-8")
    return string


def recv_exact(sock, nbytes):
    data = bytearray()
    while len(data) < nbytes:
        try:
            chunk = sock.recv(nbytes - len(data))
        except socket.timeout:
            # No bytes at all yet: harmless, caller can just try again later.
            # Bytes already received: the stream is now desynchronised, so it's fatal.
            if len(data) == 0:
                raise FrameNotReady()
            raise ServerDisconnected("Data socket timed out mid-frame; stream desynchronised")
        if chunk == b"":
            raise ServerDisconnected(f"Data socket closed after {len(data)}/{nbytes} bytes")
        data.extend(chunk)
    return bytes(data)


def read_frame(data_sock, tolerate_bad_marker=False):
    """Read one 44-byte header (+ pixel payload(s) if present) from the data port.

    With tolerate_bad_marker=True, a corrupt/all-zero header (observed in practice
    when LabVIEW is flooded with requests faster than it can answer) is returned
    as {"marker_valid": False} instead of raising, so a flood test can keep going
    and count these instead of treating the very thing it's probing for as fatal.
    """
    header = recv_exact(data_sock, HEADER_SIZE)

    marker = int.from_bytes(header[0:4], byteorder="big", signed=False)
    if marker != 0xF0F0:
        if tolerate_bad_marker:
            return {"marker_valid": False}
        raise ServerDisconnected(f"Bad frame marker: {hex(marker)}")

    msg_id = int.from_bytes(header[4:8], byteorder="big", signed=False)
    index = int.from_bytes(header[8:12], byteorder="big", signed=True)
    acq_state = int.from_bytes(header[12:16], byteorder="big", signed=False)
    completed_scans = int.from_bytes(header[16:20], byteorder="big", signed=False)
    width = int.from_bytes(header[20:24], byteorder="big", signed=False)
    height = int.from_bytes(header[24:28], byteorder="big", signed=False)
    length = int.from_bytes(header[28:32], byteorder="big", signed=False)
    cur_width = int.from_bytes(header[32:36], byteorder="big", signed=False)
    cur_height = int.from_bytes(header[36:40], byteorder="big", signed=False)
    cur_length = int.from_bytes(header[40:44], byteorder="big", signed=False)

    image = None
    if length:
        if length != width * height * 4:
            print(f"WARNING: channel 1 length={length} does not match width*height*4="
                  f"{width * height * 4} ({width}x{height}); reshape may be wrong.")
        data_one = recv_exact(data_sock, length)
        image = numpy.frombuffer(data_one, dtype=">i4").reshape((height, width))

    image2 = None
    if cur_length:
        if cur_length != cur_width * cur_height * 4:
            print(f"WARNING: channel 2 length={cur_length} does not match cur_width*cur_height*4="
                  f"{cur_width * cur_height * 4} ({cur_width}x{cur_height}); reshape may be wrong.")
        data_two = recv_exact(data_sock, cur_length)
        image2 = numpy.frombuffer(data_two, dtype=">i4").reshape((cur_height, cur_width))

    return {
        "marker_valid": True,
        "msg_id": msg_id,
        "index": index,
        "acq_state": acq_state,
        "completed_scans": completed_scans,
        "image": image,
        "image2": image2,
    }


# ==========================================================================
# ACQUISITION LOGIC
# ==========================================================================
def apply_parameters(json_sock, parameters):
    for par, val in parameters.items():
        send_msg(json_sock, cmd_set(par, val))


def wait_for_labview_ready(json_sock, data_sock, timeout_s=2.0):
    """Poll until completedScans resets to 0, confirming the new acquisition is live.

    Without this, a stale completedScans value left over from the previous
    acquisition could be mistaken for immediate completion below.
    """
    start_time = time.time()
    while time.time() - start_time < timeout_s:
        send_msg(json_sock, cmd_get_acq_stats())
        try:
            frame = read_frame(data_sock)
        except FrameNotReady:
            frame = None

        if frame is not None and frame["completed_scans"] == 0:
            return True

        time.sleep(POLL_INTERVAL_S)
    return False


def wait_for_acquisition_complete(json_sock, data_sock, num_scans, timeout_s=ACQ_TIMEOUT_S):
    """Poll GET_ACQ_STATS until LabVIEW reports standby with all scans completed.

    Fast acquisitions can finish between two polls without ever being observed in
    a running/moving state, so completion is keyed off completedScans >= num_scans
    (with acqState back at standby) rather than a running-then-standby transition.
    """
    wait_for_labview_ready(json_sock, data_sock)

    start_time = time.time()
    while True:
        send_msg(json_sock, cmd_get_acq_stats())
        try:
            frame = read_frame(data_sock)
        except FrameNotReady:
            frame = None

        if frame is not None and frame["acq_state"] == 0 and frame["completed_scans"] >= num_scans:
            return

        if time.time() - start_time > timeout_s:
            raise TimeoutError("Timed out waiting for acquisition to complete")

        time.sleep(POLL_INTERVAL_S)


def get_final_image(json_sock, data_sock, timeout_s=ACQ_TIMEOUT_S):
    """Return the channel 2 image from the GET_IMAGE reply (channel 1 is unused)."""
    start_time = time.time()
    while True:
        send_msg(json_sock, cmd_get_image())
        try:
            frame = read_frame(data_sock)
        except FrameNotReady:
            frame = None

        if frame is not None and frame["image2"] is not None:
            return frame["image2"]

        if time.time() - start_time > timeout_s:
            raise TimeoutError("Timed out waiting for GET_IMAGE to return pixel data")

        time.sleep(POLL_INTERVAL_S)


def run_acquisitions(json_sock, data_sock, num_iterations):
    num_scans = max(int(PARAMETERS["numScans"]), 1)
    images = []
    print(f"{time.strftime('%Y-%m-%d %H:%M:%S')} -- Starting {PARAMETERS['acqMode']} acquisition with {num_iterations} iterations.")
    for i in range(num_iterations):
        send_msg(json_sock, cmd_start())
        wait_for_acquisition_complete(json_sock, data_sock, num_scans)

        image = get_final_image(json_sock, data_sock)
        images.append(image)

        total_count = image.sum()
        print(f"Iteration {i + 1}/{num_iterations}: image {image.shape} acquired, total count={total_count}.")
    return images


def find_duplicate_images(images):
    """Group iteration indices (0-based) that share identical pixel data."""
    groups = {}
    for i, image in enumerate(images):
        key = image.tobytes()
        groups.setdefault(key, []).append(i)
    return [indices for indices in groups.values() if len(indices) > 1]


def find_same_count_different_images(images):
    """Group iteration indices whose total counts match but pixel data differs."""
    by_count = {}
    for i, image in enumerate(images):
        by_count.setdefault(int(image.sum()), []).append(i)

    groups = []
    for indices in by_count.values():
        if len(indices) > 1 and len({images[i].tobytes() for i in indices}) > 1:
            groups.append(indices)
    return groups


# ==========================================================================
# FLOOD TEST — find LabVIEW's real GET_ACQ_STATS/GET_IMAGE response-rate limit
# ==========================================================================
def _send_and_correlate(json_sock, data_sock, command, this_id, max_backlog_reads):
    """Send one JSON command, then drain the data port until the frame whose
    msgId matches this_id turns up (or max_backlog_reads is exhausted).

    Returns (json_id_ok, depth, corrupt_count, matched_frame_or_None). depth
    counts every data-port frame read for this request, including the match;
    corrupt_count is how many of those had an invalid/all-zero marker.
    """
    reply = send_msg(json_sock, command)
    json_id_ok = json.loads(reply).get("id") == this_id

    depth = 0
    corrupt = 0
    matched_frame = None
    while depth < max_backlog_reads:
        try:
            frame = read_frame(data_sock, tolerate_bad_marker=True)
        except FrameNotReady:
            break
        depth += 1
        if not frame["marker_valid"]:
            corrupt += 1
            continue
        if frame["msg_id"] == this_id:
            matched_frame = frame
            break
    return json_id_ok, depth, corrupt, matched_frame


def _print_flood_report(label, sent, elapsed, json_mismatches, matched, unmatched, corrupt, latencies, backlog_depths):
    print(f"\n{label}: {sent} requests sent in {elapsed:.2f}s ({sent / elapsed:.1f} req/s).")
    print(f"  JSON id mismatches (control-channel out-of-order replies): {json_mismatches}")
    print(f"  Data-port frames matched: {matched}, unmatched/timeout: {unmatched}, corrupt: {corrupt}")
    if backlog_depths:
        avg_depth = sum(backlog_depths) / len(backlog_depths)
        print(f"  Backlog depth (stale/corrupt frames skipped per request): avg={avg_depth:.2f}, max={max(backlog_depths)}")
    if latencies:
        latencies = sorted(latencies)
        print(f"  Round-trip latency: min={latencies[0]*1000:.1f}ms, "
              f"median={latencies[len(latencies)//2]*1000:.1f}ms, "
              f"max={latencies[-1]*1000:.1f}ms")
    if json_mismatches or unmatched or corrupt:
        print(f"  -> LabVIEW fell behind on {label} at this rate.")


def flood_test_get_acq_stats(json_sock, data_sock, duration_s=5.0, max_backlog_reads=200, include_image=False):
    """Send GET_ACQ_STATS back-to-back with no artificial delay for duration_s
    seconds, correlating each reply's JSON id and data-port msgId against what
    was sent. This talks to LabVIEW directly (no EPICS driver/pacing/retry
    logic involved), so the results reflect LabVIEW's own response-rate limit,
    not any client-side handling of it.

    Must be called while a real acquisition is RUNNING on LabVIEW (see
    main()'s --flood-test path) -- the original backlog/all-zero-response
    problem this is meant to reproduce only showed up while LabVIEW was busy
    scanning, not while idle; flooding an idle LabVIEW just measures its
    trivial-case response rate, which is not representative.

    With include_image=True, every GET_ACQ_STATS is immediately followed by a
    GET_IMAGE (full header + pixel bodies), mirroring the driver's real
    per-frame workload -- pure GET_ACQ_STATS flooding was found not to
    reproduce the original backlog symptom, so this checks whether the much
    larger GET_IMAGE transfer is the actual bottleneck instead.
    """
    stats_sent = stats_json_mismatches = stats_matched = stats_unmatched = stats_corrupt = 0
    stats_latencies, stats_backlog_depths = [], []
    state_counts = {0: 0, 1: 0, 2: 0}  # 0=standby, 1=running, 2=moving

    img_sent = img_json_mismatches = img_matched = img_unmatched = img_corrupt = 0
    img_latencies, img_backlog_depths = [], []

    start = time.time()
    next_id = 1
    while time.time() - start < duration_s:
        this_id = next_id
        next_id += 1
        send_time = time.time()
        try:
            json_ok, depth, corrupt, frame = _send_and_correlate(
                json_sock, data_sock, cmd_get_acq_stats(this_id), this_id, max_backlog_reads)
        except ServerDisconnected as exc:
            print(f"Aborting flood test: {exc}")
            break
        stats_sent += 1
        stats_corrupt += corrupt
        if not json_ok:
            stats_json_mismatches += 1
        if frame is not None:
            stats_matched += 1
            stats_latencies.append(time.time() - send_time)
            stats_backlog_depths.append(depth - 1)
            state_counts[frame["acq_state"]] = state_counts.get(frame["acq_state"], 0) + 1
        else:
            stats_unmatched += 1

        if include_image:
            this_img_id = next_id
            next_id += 1
            img_send_time = time.time()
            try:
                json_ok, depth, corrupt, frame = _send_and_correlate(
                    json_sock, data_sock, cmd_get_image(this_img_id), this_img_id, max_backlog_reads)
            except ServerDisconnected as exc:
                print(f"Aborting flood test: {exc}")
                break
            img_sent += 1
            img_corrupt += corrupt
            if not json_ok:
                img_json_mismatches += 1
            if frame is not None:
                img_matched += 1
                img_latencies.append(time.time() - img_send_time)
                img_backlog_depths.append(depth - 1)
            else:
                img_unmatched += 1

    elapsed = time.time() - start
    _print_flood_report("GET_ACQ_STATS", stats_sent, elapsed, stats_json_mismatches,
                        stats_matched, stats_unmatched, stats_corrupt, stats_latencies, stats_backlog_depths)
    print(f"  acqState seen: standby={state_counts.get(0, 0)}, running={state_counts.get(1, 0)}, "
          f"moving={state_counts.get(2, 0)}")
    if state_counts.get(0, 0) > state_counts.get(1, 0) + state_counts.get(2, 0):
        print("  WARNING: most frames were acqState=STANDBY -- LabVIEW was mostly idle during "
              "this test, so these results are not representative of its in-acquisition limit.")

    if include_image:
        _print_flood_report("GET_IMAGE", img_sent, elapsed, img_json_mismatches,
                            img_matched, img_unmatched, img_corrupt, img_latencies, img_backlog_depths)

    if not (stats_json_mismatches or stats_unmatched or stats_corrupt
            or (include_image and (img_json_mismatches or img_unmatched or img_corrupt))):
        print("\n  -> No backlog/corruption seen at this request rate; try a shorter duration_s, "
              "or pass --with-image if you haven't already (GET_IMAGE's larger transfer is a more "
              "likely bottleneck than GET_ACQ_STATS alone).")


# ==========================================================================
# SIZE TEST — does GET_IMAGE latency scale with image size, or is it fixed?
# ==========================================================================
def size_test_get_image(json_sock, data_sock, bin_values=(1, 2, 4, 8), samples_per_size=15):
    """For each binning factor, reconfigure LabVIEW (softBinX/softBinY), start a
    fresh acquisition, and measure GET_IMAGE round-trip latency over
    samples_per_size back-to-back requests.

    A smaller bin value means a larger transferred image. Comparing latency
    across sizes tells us whether GET_IMAGE's ~67ms floor (see flood test) is
    transfer-size-dependent (would shrink with a smaller image) or a fixed
    LabVIEW-side processing cost (would stay flat regardless of size).
    """
    results = []
    for bin_val in bin_values:
        print(f"\n--- Testing binning {bin_val}x{bin_val} ---")
        try:
            send_msg(json_sock, cmd_stop())
        except (ServerDisconnected, OSError):
            pass

        size_params = dict(PARAMETERS, numScans=5000, softBinX=bin_val, softBinY=bin_val)
        apply_parameters(json_sock, size_params)
        time.sleep(STARTUP_DELAY_S)
        send_msg(json_sock, cmd_start())
        wait_for_labview_ready(json_sock, data_sock)

        latencies = []
        width = height = byte_len = None
        next_id = 1
        for _ in range(samples_per_size):
            this_id = next_id
            next_id += 1
            send_time = time.time()
            try:
                _, _, _, frame = _send_and_correlate(
                    json_sock, data_sock, cmd_get_image(this_id), this_id, max_backlog_reads=200)
            except ServerDisconnected as exc:
                print(f"Aborting size test at bin={bin_val}: {exc}")
                break
            if frame is not None:
                latencies.append(time.time() - send_time)
                if frame["image2"] is not None:
                    height, width = frame["image2"].shape
                    byte_len = frame["image2"].nbytes

        if latencies:
            avg = sum(latencies) / len(latencies)
            print(f"  {len(latencies)}/{samples_per_size} samples matched, image2={width}x{height} "
                  f"({byte_len} bytes): avg={avg*1000:.1f}ms, min={min(latencies)*1000:.1f}ms, "
                  f"max={max(latencies)*1000:.1f}ms")
            results.append((bin_val, width, height, byte_len, avg))
        else:
            print(f"  No samples matched for bin={bin_val}.")

    if len(results) >= 2:
        print("\nSummary:")
        for bin_val, width, height, byte_len, avg in results:
            print(f"  bin={bin_val}: {width}x{height} ({byte_len} bytes) -> {avg*1000:.1f}ms")

        smallest = min(results, key=lambda r: r[3] or 0)
        largest = max(results, key=lambda r: r[3] or 0)
        if smallest[3] and largest[3] and smallest[3] != largest[3]:
            size_ratio = largest[3] / smallest[3]
            time_ratio = largest[4] / smallest[4]
            print(f"\n  Image size ratio (largest/smallest): {size_ratio:.1f}x")
            print(f"  Latency ratio (largest/smallest): {time_ratio:.1f}x")
            if time_ratio < size_ratio * 0.5:
                print("  -> Latency does NOT scale with image size: GET_IMAGE's cost looks like a "
                      "fixed LabVIEW-side floor, not a data-transfer/bandwidth limit.")
            else:
                print("  -> Latency scales with image size: GET_IMAGE's cost looks transfer/"
                      "bandwidth-bound, so a smaller ROI/binning would meaningfully help.")


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "--size-test":
        args = sys.argv[2:]
        samples_per_size = int(args[0]) if len(args) > 0 else 15
        bin_values = tuple(int(b) for b in args[1].split(",")) if len(args) > 1 else (1, 2, 4, 8)
        json_sock, data_sock = connect_to_server()
        try:
            size_test_get_image(json_sock, data_sock, bin_values=bin_values, samples_per_size=samples_per_size)
        finally:
            try:
                send_msg(json_sock, cmd_stop())
            except (ServerDisconnected, OSError):
                pass
            json_sock.close()
            data_sock.close()
        return

    if len(sys.argv) > 1 and sys.argv[1] == "--flood-test":
        args = sys.argv[2:]
        with_image = "--with-image" in args
        duration_args = [a for a in args if a != "--with-image"]
        duration_s = float(duration_args[0]) if duration_args else 5.0
        json_sock, data_sock = connect_to_server()
        try:
            # Use a large numScans so the acquisition is still RUNNING for the whole
            # test duration rather than completing almost immediately -- the backlog
            # this test looks for only showed up while LabVIEW was busy scanning.
            flood_params = dict(PARAMETERS, numScans=5000, frames=40)
            apply_parameters(json_sock, flood_params)
            time.sleep(STARTUP_DELAY_S)
            send_msg(json_sock, cmd_start())
            wait_for_labview_ready(json_sock, data_sock)
            flood_test_get_acq_stats(json_sock, data_sock, duration_s=duration_s, include_image=with_image)
        finally:
            try:
                send_msg(json_sock, cmd_stop())
            except (ServerDisconnected, OSError):
                pass
            json_sock.close()
            data_sock.close()
        return

    json_sock, data_sock = connect_to_server()
    images = []
    try:
        apply_parameters(json_sock, PARAMETERS)
        time.sleep(STARTUP_DELAY_S)
        images = run_acquisitions(json_sock, data_sock, NUM_ITERATIONS)
    except KeyboardInterrupt:
        print("Keyboard interrupt received, stopping acquisition...")
        try:
            send_msg(json_sock, cmd_stop())
        except (ServerDisconnected, OSError):
            pass
    finally:
        json_sock.close()
        data_sock.close()
        print("Sockets closed.")

    if images:
        stack = numpy.stack(images)
        numpy.save(OUTPUT_PATH, stack)
        print(f"Saved {stack.shape} to {OUTPUT_PATH}")

        duplicate_groups = find_duplicate_images(images)
        if duplicate_groups:
            for indices in duplicate_groups:
                iterations = ", ".join(str(i + 1) for i in indices)
                print(f"Duplicate images detected at iterations: {iterations}")
        else:
            print("No duplicate images detected.")

        same_count_groups = find_same_count_different_images(images)
        if same_count_groups:
            for indices in same_count_groups:
                iterations = ", ".join(str(i + 1) for i in indices)
                print(f"Same total count but different images at iterations: {iterations}")
        else:
            print("No images with matching counts but differing pixel data.")
    else:
        print("No images acquired, nothing saved.")


if __name__ == "__main__":
    main()
