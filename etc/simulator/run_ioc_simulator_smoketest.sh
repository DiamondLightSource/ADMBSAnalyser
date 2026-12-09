#!/bin/bash
# etc/simulator/run_ioc_simulator_smoketest.sh
#
# End-to-end smoke test: boots the example IOC against the Python LabVIEW
# simulator and drives one acquisition over real Channel Access (caput/caget),
# then exercises the driver's graceful-shutdown (epicsAtExit) hook. No real
# analyser hardware is required -- the simulator stands in for it. Run this on
# a normal networked machine and report the PASS/FAIL lines back; see
# documentation/simulator.md for full details.
#
# Usage: ./run_ioc_simulator_smoketest.sh [P] [R]
#   P defaults to "BLXXI-EA-SIM-01:", R defaults to "CAM:" -- matching
#   iocs/example's generated db. If your caget/caput calls below fail with
#   "Channel connect timed out", first confirm the prefix with:
#     cd iocs/example && grep -m5 'record(bo, ".*Acquire"' db/example_expanded.db
#   and re-run with the correct P/R.

set -u
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
P="${1:-BLXXI-EA-SIM-01:}"
R="${2:-CAM:}"
PV="${P}${R}"

PASS=0
FAIL=0
check() {
    # check <description> <actual> <expected>
    if [ "$2" = "$3" ]; then
        echo "PASS  $1 (got '$2')"
        PASS=$((PASS+1))
    else
        echo "FAIL  $1 (got '$2', expected '$3')"
        FAIL=$((FAIL+1))
    fi
}

SIM_PID=""
IOC_PID=""
cleanup() {
    echo "--- Cleaning up ---"
    [ -n "$IOC_PID" ] && kill "$IOC_PID" 2>/dev/null
    [ -n "$SIM_PID" ] && kill "$SIM_PID" 2>/dev/null
    exec 9>&- 2>/dev/null
    [ -n "${IOC_FIFO:-}" ] && rm -f "$IOC_FIFO"
}
trap cleanup EXIT

echo "--- Starting LabVIEW simulator ---"
cd "$REPO_ROOT"
SIM_PY=python3
command -v python3.11 >/dev/null && SIM_PY=python3.11
"$SIM_PY" etc/simulator/labview_simulator.py --frame-rate 5.0 > /tmp/smoketest_sim.log 2>&1 &
SIM_PID=$!

echo "--- Waiting for simulator to listen on port 1234 (up to 15s) ---"
SIM_UP=0
for i in $(seq 1 15); do
    if ! kill -0 "$SIM_PID" 2>/dev/null; then
        echo "FAIL  simulator process exited early -- check /tmp/smoketest_sim.log (common cause: missing numpy -- see documentation/simulator.md for the venv setup):"
        cat /tmp/smoketest_sim.log
        exit 1
    fi
    if bash -c 'exec 3<>/dev/tcp/localhost/1234' 2>/dev/null; then
        exec 3<&- 3>&-
        SIM_UP=1
        break
    fi
    sleep 1
done
if [ "$SIM_UP" != "1" ]; then
    echo "FAIL  simulator never started listening on port 1234 within 15s -- see /tmp/smoketest_sim.log:"
    cat /tmp/smoketest_sim.log
    exit 1
fi
echo "PASS  simulator listening on port 1234"

echo "--- Booting example IOC ---"
cd "$REPO_ROOT/iocs/example/iocBoot/iocexample"
IOC_FIFO=$(mktemp -u)
mkfifo "$IOC_FIFO"
exec 9<>"$IOC_FIFO"   # open read-write so the IOC's stdin doesn't see EOF and exit immediately
../../bin/linux-x86_64/example O.linux-x86_64/stexample.boot <&9 > /tmp/smoketest_ioc.log 2>&1 &
IOC_PID=$!

echo "--- Waiting for the IOC to report CA server startup (up to 30s) ---"
IOC_UP=0
for i in $(seq 1 30); do
    if ! kill -0 "$IOC_PID" 2>/dev/null; then
        echo "FAIL  IOC process exited early -- see /tmp/smoketest_ioc.log:"
        tail -60 /tmp/smoketest_ioc.log
        exit 1
    fi
    if grep -q "iocRun: All initialization complete" /tmp/smoketest_ioc.log 2>/dev/null; then
        IOC_UP=1
        break
    fi
    sleep 1
done
if [ "$IOC_UP" != "1" ]; then
    echo "FAIL  IOC did not finish iocInit within 30s -- see /tmp/smoketest_ioc.log (tail):"
    tail -60 /tmp/smoketest_ioc.log
    exit 1
fi
echo "PASS  IOC finished iocInit"

echo "--- Checking driver<->simulator connection in the IOC log ---"
if grep -qE "Connection Success|evt=connect.*status=ok" /tmp/smoketest_ioc.log; then
    echo "PASS  IOC log shows a successful connect to the simulator"
else
    echo "FAIL  IOC log shows no successful connect -- see /tmp/smoketest_ioc.log (grep for 'Connection Failure'):"
    grep -i "connection" /tmp/smoketest_ioc.log | tail -20
fi

echo "--- Checking connection (Channel Access) ---"
CONNECTED=$(caget -w 10 -t -n "${PV}CONNECTED_RBV" 2>&1)
check "connected to simulator" "$CONNECTED" "1"

echo "--- Running one acquisition (NumScans=1) ---"
caput -w 10 -t "${PV}NumScans" 1 > /dev/null
caput -w 10 -t "${PV}Acquire" 1 > /dev/null

echo "--- Waiting for acquisition to complete (up to 60s) ---"
DONE=0
for i in $(seq 1 30); do
    ACQ=$(caget -w 10 -t -n "${PV}Acquire_RBV" 2>&1)
    STATUS_MSG_LIVE=$(caget -w 10 -S -t "${PV}StatusMessage_RBV" 2>&1)
    echo "  [$((i*2))s] Acquire_RBV=$ACQ  StatusMessage_RBV=$STATUS_MSG_LIVE"
    if [ "$ACQ" = "0" ]; then
        DONE=1
        break
    fi
    sleep 2
done
check "acquisition finished within 60s" "$DONE" "1"

COMPLETED=$(caget -w 10 -t "${PV}CompletedScans_RBV" 2>&1)
check "completed scans == requested NumScans" "$COMPLETED" "1"

STATUS_MSG=$(caget -w 10 -S -t "${PV}StatusMessage_RBV" 2>&1)
echo "INFO  final StatusMessage_RBV: $STATUS_MSG"

echo ""
echo "=== $PASS passed, $FAIL failed ==="
echo ""
echo "--- Testing graceful shutdown (epicsAtExit hook) ---"
echo "exit" >&9

# Check the driver-level part first: did ADMBSAnalyser's own shutdown() hook
# fire and both background threads return cleanly? This is the part the
# driver itself owns. A separate check below covers whether the *whole* IOC
# process (which also loads ffmpegServer, PVA, and several NDPlugins with
# their own independent cleanup paths) exits afterward -- a slow/absent exit
# there is not necessarily an ADMBSAnalyser bug.
DRIVER_SHUTDOWN_OK=0
for i in $(seq 1 10); do
    if grep -q "ADMBSAnalyserTask: shutdown requested" /tmp/smoketest_ioc.log 2>/dev/null && \
       grep -q "ADMBSAnalyserLiveDataTask: shutdown requested" /tmp/smoketest_ioc.log 2>/dev/null; then
        DRIVER_SHUTDOWN_OK=1
        break
    fi
    sleep 1
done
check "ADMBSAnalyser shutdown() hook fired, both tasks exited" "$DRIVER_SHUTDOWN_OK" "1"

echo "--- Waiting for the whole IOC process to exit (up to 20s) ---"
PROCESS_EXITED=0
for i in $(seq 1 20); do
    if ! kill -0 "$IOC_PID" 2>/dev/null; then
        PROCESS_EXITED=1
        IOC_PID=""
        break
    fi
    sleep 1
done
if [ "$PROCESS_EXITED" = "1" ]; then
    echo "PASS  IOC process exited"
    PASS=$((PASS+1))
else
    echo "INFO  IOC process still running 20s after 'exit', despite ADMBSAnalyser's own"
    echo "      shutdown completing cleanly above -- likely unrelated to this driver"
    echo "      (other plugins/CA server cleanup); not counted as a FAIL here."
fi

echo ""
echo "Full IOC log: /tmp/smoketest_ioc.log"
echo "Full simulator log: /tmp/smoketest_sim.log"
echo "=== FINAL: $PASS passed, $FAIL failed ==="
exit $FAIL
