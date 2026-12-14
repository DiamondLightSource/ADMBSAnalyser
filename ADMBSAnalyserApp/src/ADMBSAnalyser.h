#ifndef TEST_DETECTOR_H
#define TEST_DETECTOR_H

#include <epicsEvent.h>
#include <epicsMutex.h>
#include "ADDriver.h"

#include <map>
#include <string>
#include <memory>
#include <vector>

// Asyn driver includes
#include "asynOctetSyncIO.h"
#include "asynCommonSyncIO.h"

#include "JsonGenerator.h"
#include "EAVariable.h"
#include "ITransport.h"

#define EA_MAX_STRING 8192 //4096
#define RETURN_BUFFER 8192
#define RETURN_BUFFER_DATA 40000000
#define ADMBS_UPDATE_RATE 0.001

#define DRIVER_VERSION      1
#define DRIVER_REVISION     193
#define DRIVER_MODIFICATION 0

#define EA_TRIGGER_INT 0
#define EA_TRIGGER_EXT 1

#define WRITEREAD_TIMEOUT   1.5
#define MAX_ENERGY_SCALE    100000  // Max elements in energy_scale[]: kinetic-energy axis, computed as EScaleMin + i*EScaleMult (eV), one entry per energy step
#define MAX_LENS_SCALE      2000    // Max elements in lens_scale[]: angular/spatial axis, computed as XScaleMin + i*XScaleMult, one entry per detector slice (numSlice)
#define MAX_NO_OF_STEPS     8192    // LabVIEW upper limit for the numSteps parameter
#define THREAD_STACK_SIZE   (4*1024*1024)  // 4 MB; increase if deep call stacks are observed
#define LABVIEW_STANDBY_TIMEOUT_MS 5000  // Maximum ms to wait for LabVIEW to reach STANDBY before a parameter SET
#define ACQ_STATS_POLL_INTERVAL 0.002  // Seconds between GET_ACQ_STATS polls; a real-hardware flood
                                       // test showed LabVIEW handles this alone at 2700+ req/s with zero 
                                       // backlog/corruption, so this is now just a small safety margin against
                                       // untested concurrent EPICS-client load, not a LabVIEW response-rate limit.
#define SWEPT_INIT_SENTINEL -1033  // Hardcoded in LabVIEW itself to signal "swept scan not yet started";
                                   // used as the initial/reset value of lastIndex in Swept mode so the
                                   // first real frame's index never accidentally matches it.

#define ADMBSAnalyserConnectString           "ADMBSAnalyser_CONNECT"
#define ADMBSAnalyserConnectedString         "ADMBSAnalyser_CONNECTED"
#define ADMBSAnalyserDataConnectedString     "ADMBSAnalyserData_CONNECTED"
#define ADMBSAnalyserLiveDataConnectedString "ADMBSAnalyserLiveData_CONNECTED"
#define ADMBSAnalyserLiveDataEnabledString    "ADMBSAnalyser_LIVEDATA_ENABLE"
#define ADMBSAnalyserTotalProgressString     "ADMBSAnalyser_TOT_PROG"
#define ADMBSAnalyserPreProgressString       "ADMBSAnalyser_PRE_PROG"
#define ADMBSAnalyserProgressCounterString   "ADMBSAnalyser_PROG_CNTR"
#define ADMBSAnalyserProgressPctString       "ADMBSAnalyser_PROG_PCT"
#define ADMBSAnalyserImageIndexString        "ADMBSAnalyser_IMG_IDX"

#define ADMBSAnalyserEnergyScaleString       "ADMBSAnalyser_EScale"
#define ADMBSAnalyserLensScaleString         "ADMBSAnalyser_LScale"

#define ADMBSAnalyserStepNumberString        "ADMBSAnalyser_StepNumber"
#define ADMBSAnalyserScanNumberString        "ADMBSAnalyser_ScanNumber"
#define ADMBSAnalyserCompletedScansString    "ADMBSAnalyser_CompletedScans"
#define ADMBSAnalyserAbortAfterScanString    "ADMBSAnalyser_AbortAfterScan"

#define ADMBSAnalyserScanTimeString          "ADMBSAnalyser_ScanTime"
#define ADMBSAnalyserLastScanTimeString      "ADMBSAnalyser_LastScanTime"
#define ADMBSAnalyserAcquireTimeString       "ADMBSAnalyser_TotalTime"

#define ADMBSAnalyserDetectorOffString       "ADMBSAnalyser_DETECTOR_OFF"
#define ADMBSAnalyserAcqStartDelayString     "ADMBSAnalyser_ACQ_START_DELAY"
#define ADMBSAnalyserStateString             "ADMBSAnalyser_ANALYSER_STATE"
#define ADMBSAnalyserLastBufferString        "ADMBSAnalyser_LAST_BUFFER"
// Runtime-tunable timeouts, defaulting to the same values as the
// WRITEREAD_TIMEOUT/LABVIEW_STANDBY_TIMEOUT_MS compile-time constants they replace at their
// one call site each (ADMBSProtocolHandler.cpp::asynWriteRead(), waitForLabViewStandby()'s
// default argument), so a slow/loaded LabVIEW host can be tuned without a rebuild.
#define ADMBSAnalyserControlTimeoutString    "ADMBSAnalyser_CONTROL_TIMEOUT"
#define ADMBSAnalyserStandbyTimeoutMsString   "ADMBSAnalyser_STANDBY_TIMEOUT_MS"
// Observability PVs: cheap to expose since the underlying state already exists internally
// (frame timestamps in dataCallback(), the stuck-sentinel watchdog in
// handleUnchangedIndexConditions(), and firstConnect_/ADMBSAnalyserParamsInstantiated_ in
// makeConnection()) -- these just surface it for the control-room operator/alerting.
#define ADMBSAnalyserLastFrameLatencyMsString "ADMBSAnalyser_LAST_FRAME_LATENCY_MS"
#define ADMBSAnalyserReconnectCountString     "ADMBSAnalyser_RECONNECT_COUNT"
#define ADMBSAnalyserStuckCountString         "ADMBSAnalyser_STUCK_COUNT"

extern int debug_level;

void set_debug_level(unsigned int level);

// When enabled, DEBUG_KV() (below) prefixes its message with a grep/ingest-friendly
// "key=value ..." field list; has no effect on plain DEBUG() calls. Off by default so the
// human-readable format everyone is used to doesn't change unless explicitly requested.
// Toggle at runtime via the ADMBSAnalyserSetStructuredLogging iocsh command.
extern bool structured_logging_enabled;
void set_structured_logging(bool enabled);

// Logging policy: debugLevel is 0-5, higher is
// more verbose, each level includes everything from the levels below it. Recommended default
// for production use is 2 (errors, warnings, and key lifecycle events incl. acquisition
// start/succeeded/failed summaries; excludes high-volume per-operation/per-poll detail).
//   0  ERROR/CRITICAL  operation failed / driver cannot continue safely (connection failure,
//                      malformed JSON reply, marker != 0xF0F0, SET rejected by LabVIEW, or an
//                      acquisition failing to start/complete)
//   1  WARNING         unexpected but handled condition the operator should be aware of
//                      (parameter write blocked, frame-index skip/quirk recovered, watchdog hit)
//   2  INFO            normal lifecycle event (connected/disconnected, acquisition/live-data
//                      started or stopped, scan completed, mode changed)
//   3  DEBUG           per-operation detail useful when diagnosing a specific issue (parameter
//                      name/value written, JSON command/response strings, frame dimensions)
//   4  DEBUG (verbose) high-frequency per-operation detail (per-poll status, array counters)
//   5  TRACE           function entry/exit ("X has been called"), per-iteration/per-lookup detail
#define DEBUG(level, message) { \
  if (debug_level >= level) { \
    char buff[32];\
    epicsTime ts = epicsTime::getCurrent();\
    ts.strftime(buff, 32, "%Y-%m-%d %H:%M:%S.%06f");\
    std::cout << buff << " " << message << std::endl; }}

// Same as DEBUG(), but when structured_logging_enabled is set, additionally prefixes the
// message with "kv " so the line can be grepped/ingested by key=value, e.g.:
//   DEBUG_KV(2, "evt=connect port=data status=ok latency_ms=" << (int)latencyMs,
//            "Data Connection Success, using port " << driverDataPort_);
// kv is only evaluated (and only appears in the output) when both debug_level and
// structured_logging_enabled allow it, so it must be side-effect-free.
#define DEBUG_KV(level, kv, message) { \
  if (debug_level >= level) { \
    char buff[32];\
    epicsTime ts = epicsTime::getCurrent();\
    ts.strftime(buff, 32, "%Y-%m-%d %H:%M:%S.%06f");\
    std::cout << buff << " "; \
    if (structured_logging_enabled) { std::cout << kv << " "; } \
    std::cout << message << std::endl; }}

// Minimal RAII guard for an epicsMutexId: locks on construction, unlocks on
// destruction, so an early return inside the guarded scope can never skip the
// unlock. Non-copyable.
class EpicsMutexGuard {
public:
    explicit EpicsMutexGuard(epicsMutexId m) : mutex_(m) { epicsMutexMustLock(mutex_); }
    ~EpicsMutexGuard() { epicsMutexUnlock(mutex_); }
private:
    epicsMutexId mutex_;
    EpicsMutexGuard(const EpicsMutexGuard&);
    EpicsMutexGuard& operator=(const EpicsMutexGuard&);
};

// RAII guard for the asynPortDriver lock (this->lock()/this->unlock()): locks on
// construction, unlocks on destruction. Use for the "acquire once near the top of a
// function, release on every exit path" pattern (e.g. liveDataCallback()) so an early
// return from the guarded scope can never leave the port lock held.
class DriverLockGuard {
public:
    explicit DriverLockGuard(asynPortDriver *drv) : drv_(drv) { drv_->lock(); }
    ~DriverLockGuard() { drv_->unlock(); }
private:
    asynPortDriver *drv_;
    DriverLockGuard(const DriverLockGuard&);
    DriverLockGuard& operator=(const DriverLockGuard&);
};

// Inverse of DriverLockGuard, for the more common pattern in this driver: the port lock is
// already held on entry and must be *temporarily released* around one blocking call so
// other EPICS clients aren't stalled, then reliably reacquired before the guarded scope
// ends -- including on an early return, so a future change can never leave the lock
// dropped when the caller still expects it held (the asyn callback convention, and several
// functions in this driver, both require the lock to be held again by the time the
// function returns).
class DriverUnlockGuard {
public:
    explicit DriverUnlockGuard(asynPortDriver *drv) : drv_(drv) { drv_->unlock(); }
    ~DriverUnlockGuard() { drv_->lock(); }
private:
    asynPortDriver *drv_;
    DriverUnlockGuard(const DriverUnlockGuard&);
    DriverUnlockGuard& operator=(const DriverUnlockGuard&);
};


// Groups the acquisition-loop state threaded through processNewIndex() and
// handleImageDataReading() in ADMBSAcquisitionController.cpp, replacing what were previously
// ~10 individual reference parameters on each. receivedIndex is deliberately NOT a member
// here: processNewIndex() receives it by value from ADMBSAnalyserTask() and only its own
// local copy is passed on (by reference) to handleImageDataReading() -- folding it into this
// shared, by-reference struct would let handleImageDataReading()'s internal correction of it
// leak back to the caller, which is not the current behaviour.
struct AcquisitionFrameState {
    int lastIndex;
    int currentIndex;
    int nextIndex;
    int currentScanNumber;
    int previousScanNumber;
    int currentScanStepNumber;
    int currentPreImage;
    int totPreImages;
    int imageAcqCounter;
    int acquire;
};


class epicsShareClass ADMBSAnalyser : public ADDriver {

public:
    ADMBSAnalyser(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort,
        int maxBuffers, size_t maxMemory, int priority, int stackSize, int debugLevel);

	virtual                         ~ADMBSAnalyser();

    asynStatus                      readEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements, size_t *nIn);
	asynStatus                      writeInt32(asynUser *pasynUser, epicsInt32 value);
	asynStatus                      writeFloat64(asynUser *pasynUser, epicsFloat64 value);
    asynStatus                      writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual);
    void                            ADMBSAnalyserTask();
    void                            ADMBSAnalyserLiveDataTask();
    void                            shutdown();
    void                            setEnergyScales();
    asynStatus                      setMBSValue(int param, double value);
    asynStatus                      makeConnection();
    asynStatus                      disconnect();
    asynStatus                      connect();
    asynStatus                      connectData();
    asynStatus                      connectLiveData();
    asynStatus                      asynPortConnect(const char *port, int addr, asynUser **ppasynUser, const char *inputEos, const char *outputEos);
    asynStatus                      asynPortDisconnect(asynUser *pasynUser);
    asynStatus                      flushData();
    asynStatus                      flushLiveData();
    asynStatus                      readStatus();
    // timeoutMs < 0 (the default) reads ADMBSAnalyserStandbyTimeoutMs_ (runtime-tunable,
    // defaults to LABVIEW_STANDBY_TIMEOUT_MS); pass an explicit value to override per-call.
    asynStatus                      waitForLabViewStandby(int timeoutMs = -1);
    asynStatus                      asynDataStatsWriteRead(int *receivedStatus, int *receivedIndex, int *receivedActScan);
    asynStatus                      asynDataWriteRead(int requestedIndex, int *receivedIndex);
    asynStatus                      asynLiveDataRead();
    asynStatus                      asynWriteRead(const char *command, int bufferSize = EA_MAX_STRING);
    asynStatus                      tryWriteReadCommand(JsonGenerator &jg, char replyArray[EA_MAX_STRING]);
    asynStatus                      doJsonCommand(JsonGenerator &jg);

private:
    EAVariable*                     getEAParam(std::string name);
    EAVariable*                     getEAParam(int index);
    asynStatus                      getAll();
    // Shared helpers for the string-backed enum parameters (AcqMode/LensMode/PassEnergy/
    // SlitNo), used by writeInt32() and readEnum() so the varIndex->list-param mapping and
    // the comma-list parsing each have exactly one implementation.
    int                             enumListParamIndex(int varIndex);
    static std::vector<std::string> splitCommaList(const std::string &str);
    // Single source of truth for "parameter X cannot be set in mode Y" rules, used by both
    // writeInt32() and writeFloat64() instead of each having its own near-identical
    // mode == "..." / varIndex == ... chain. Returns true (and fills errorMessage with the
    // exact ADStatusMessage text used before this was a table) if varIndex is restricted in
    // the current mode, false otherwise.
    bool                            paramRestrictedInMode(int varIndex, const std::string &mode, std::string &errorMessage);
    // Rejects a write whose value falls outside the stored EAInt bounds for varIndex,
    // filling errorMessage for the caller to put in ADStatusMessage. Only called for
    // parameters where a LabVIEW-confirmed bound is actually known - see
    // ADMBSParameterManager.cpp::createEAParams() for the per-parameter rationale.
    bool                            checkIntRange(int varIndex, int value, std::string &errorMessage);
    template <class T1> int setEAParam(int index, T1 v)
    {
        int rv = 1;
        auto it = paramMap.find(index);
        if (it != paramMap.end()) {
            std::string name = (*paramMap[index]).name;
            DEBUG(3, "Setting EA Param, name = " << name << ", index = " << index << ", value = " << v);
            rv = paramMap[index]->setValue(v);
        }
        else { DEBUG(3, "Param, index " << index << " not in parameter map."); }
        return rv;
    }
    template <class T1> int setEAParam(std::string index, T1 v)
    {
        int rv = 0;
        int idx = getParamIndex(index);
        auto it = paramMap.find(idx);
        if ((it != paramMap.end()) && (idx != -1)) {
            std::string name = (*paramMap[idx]).name;
            DEBUG(3, "Setting EAParam " << index << ", name = " << name << ", index = " << idx << ", value = " << v);
            rv = paramMap[idx]->setValue(v);
        }
        else { DEBUG(3, "Param '" << index << "' not in parameter map."); }
        return rv;
    }

    asynUser                        *portUser_;
    asynUser                        *portDataUser_;
    asynUser                        *portLiveDataUser_;
    // Transport abstractions used by ADMBSProtocolHandler.cpp.
    // Production instances (AsynTransport) are created in ADMBSConnectionManager.cpp
    // after each port is connected; tests may inject mock implementations.
    //
    // Locking rule: controlTransport_/dataTransport_/liveDataTransport_ may be replaced
    // (on reconnect) or deleted (on disconnect) at any time from the EPICS-callback
    // thread, while the acquisition thread and/or the live-data thread may be mid-call
    // on the old pointer. Every function that dereferences one of these pointers --
    // including the connect*()/disconnect() functions that replace/delete them -- must
    // hold the matching mutex (controlMutex_, dataMutex_, liveMutex_) for as long as the
    // pointer might be used, including across blocking I/O. These are independent of the
    // asyn port lock (this->lock()/unlock(), which guards EPICS parameter state and is
    // deliberately released during blocking I/O) and are not recursive: never acquire one
    // while already holding the same one on the same thread. flushData()/flushLiveData()
    // acquire their own channel mutex internally, so do not call them while already
    // holding dataMutex_/liveMutex_.
    //
    // Lock-order rule (deadlock avoidance): connect()/connectData()/connectLiveData()/
    // disconnect()/asynWriteRead() may be entered with the asyn port lock already held
    // (EPICS parameter-write convention) and then take the channel mutex nested inside
    // it, without ever releasing the port lock first -- i.e. port lock is always
    // outermost there. The three frame-reader functions (asynDataStatsWriteRead,
    // asynDataWriteRead, asynLiveDataRead) instead fully release the port lock *before*
    // taking the channel mutex and only reacquire it *after* releasing the channel
    // mutex, so this thread never holds both at once in those functions. Consequently
    // this thread never holds the port lock, waits on a channel mutex, re-acquires the
    // port lock while still holding that channel mutex -- the pattern that would create
    // a circular wait against the writer paths above. Do not reintroduce a nested
    // this->unlock()/this->lock() pair inside a channel-mutex guard; keep the guard
    // fully outside the port-lock-released region instead (see asynDataWriteRead for the
    // pattern to follow).
    ITransport                      *controlTransport_;
    ITransport                      *dataTransport_;
    ITransport                      *liveDataTransport_;
    char                            driverPort_[EA_MAX_STRING];
    char                            driverDataPort_[EA_MAX_STRING];
    char                            driverLiveDataPort_[EA_MAX_STRING];
    epicsEventId                    startEventId_;
    epicsEventId                    stopEventId_;
    epicsMutexId                    controlMutex_;
    epicsMutexId                    dataMutex_;
    epicsMutexId                    liveMutex_;
    bool                            firstConnect_;
    bool                            detectorIsOn_;
    // Set by shutdown() (registered as an epicsAtExit hook in the constructor) so
    // ADMBSAnalyserTask()/ADMBSAnalyserLiveDataTask() can notice and return instead of
    // running until the process is killed. Best-effort: epicsAtExit hooks run just
    // before process termination, so there is no guarantee either thread is scheduled
    // again before exit() completes -- see shutdown()'s comment for what this does and
    // does not guarantee.
    volatile bool                   shutdownRequested_;
    // Backing state for the observability PVs (ADMBSAnalyserLastFrameLatencyMs_/
    // ReconnectCount_/StuckCount_ below): haveLastFrameTimeStamp_ guards against computing a
    // latency from an uninitialised lastFrameTimeStamp_ on the very first frame of a run.
    epicsTimeStamp                  lastFrameTimeStamp_;
    bool                            haveLastFrameTimeStamp_;
    int                             reconnectCount_;
    int                             stuckSentinelTriggerCount_;
    // NOTE: jg's own internal command/reply index counters are built (jg->get()/put())
    // at ~20 call sites across several files before the result is handed to
    // asynWriteRead(), which is the only function that locks controlMutex_ around jg
    // use. A command built concurrently on two threads could interleave with another
    // thread's in-flight round trip. This is a known, deliberately out-of-scope gap for
    // now: unlike the transport-pointer races above, the realistic failure mode is a
    // benign "out of order reply" (already handled) rather than a crash, and closing it
    // properly needs a larger refactor (e.g. routing every call site through one
    // lock-build-send-parse helper) rather than a quick, higher-risk patch.
    std::unique_ptr<JsonGenerator>  jg;

    // id of the last GET_ACQ_STATS/GET_IMAGE command sent, used to verify the
    // corresponding StatsFrame/DataFrame's msgId before trusting it as fresh data.
    int                             lastAcqStatsMsgId_;
    int                             lastImgMsgId_;

    // Whether tryWriteReadCommand() has processed at least one reply yet. A reply
    // id of 0 is a legitimate value (e.g. after a LabVIEW-side restart resets its
    // own id counter), so it must not double as a "no reply seen yet" sentinel.
    bool                            firstReplySeen_;

    // Time of the last acknowledged START (initial or Multiple-mode restart); bounds the
    // stale start-up frame guard (isStaleStartupFrame()). haveStartAckTime_ is false until
    // a START has been acknowledged.
    epicsTimeStamp                  startAckTime_;
    bool                            haveStartAckTime_;
    epicsTimeStamp                  acquireStart_;
    epicsTimeStamp                  scanStart_;
    epicsTimeStamp                  scanCurrent_;

    std::map<int, std::unique_ptr<EAVariable>>  paramMap;
    std::map<std::string, int>      paramNameMap;
    // Driver-side [min, max] for each EAInt as created in createEAParams(). updateParameters()
    // replaces the EAInt with one built from LabVIEW's GET reply, which carries no usable
    // limits on real hardware ([0, 0]); checkIntRange() falls back to these in that case.
    std::map<int, std::pair<int, int>> defaultIntLimits_;
    int                             getParamIndex(std::string paramName);
    void                            printParams();
    void                            createEAParams();
    void                            createEAParam(int &i, std::unique_ptr<EAVariable> v);
    void                            createEAParam(int &i, std::unique_ptr<EAVariable> v, asynParamType forceType);
    void                            pushParams();
    asynStatus                      pushParam(EAVariable *ea);

    std::string                     makePutRandoms();
    std::string                     makeGetRandoms();
    asynStatus                      dataCallback(char *pData, int width, int height, int index); //byteStream
    asynStatus                      liveDataCallback(char *pData, int width, int height, int index=1); //byteStream
    asynStatus                      updateParameters();
    asynStatus                      startAcquisition();
    asynStatus                      stopAcquisition();
    asynStatus                      getAcquisitionStats();
    asynStatus                      getAcquisitionImage();
    asynStatus                      getLastBuffer();
    asynStatus                      detectorOff();
    asynStatus                      startLiveData();
    asynStatus                      getImageSize();
    asynStatus                      validateImageSize();

    // Helper methods for ADMBSAnalyserTask() state machine
    bool                            handleMultiImageSequence(int &acquire, int &imageCounter, int &numImages, int &imageMode,
                                                             int &numScans, int &previousScanNumber, int &currentScanNumber,
                                                             int &currentIndex, int &lastIndex, int &receivedIndex,
                                                             int &currentPreImage, int &imageAcqCounter, std::string &mode);
    asynStatus                      processReceivedImageIndex(int receivedIndex, int &currentIndex, int &nextIndex, int &lastIndex,
                                                              int &currentScanNumber, int &currentPreImage, int &totPreImages,
                                                              int numSteps, std::string &mode, int &acquisitionState);

    // Additional helper methods for error handling, abort logic, and protocol operations
    asynStatus                      handleAcquisitionStatsError(int connectionStatus, const std::string &mode);
    void                            handleAbortAfterScan(int &abortAfterScan, int &abortScanNumber, int &acquire,
                                                        std::string &mode, int completedScans, int numScans);
    asynStatus                      readAcquisitionStats(int &acquisitionState, int &receivedIndex, int &receivedActScan);
    asynStatus                      handleImageDataReading(AcquisitionFrameState &frameState, int &receivedIndex,
                                                          int numSteps, int numScans, int totSteps, std::string &mode);
    void                            handleAcquisitionEndSequence(int &acquire);

    // Methods extracted from ADMBSAnalyserTask() to reduce function length
    void                            initAcquisitionParameters(std::string &mode, int &numSteps, int &numScans,
                                                              int &totSteps, int &currentIndex, int &lastIndex,
                                                              int &currentScanStepNumber, int imageAcqCounter,
                                                              int imageCounter, int currentScanNumber,
                                                              int &totPreImages);
    void                            handleUnchangedIndexConditions(int receivedIndex, int totSteps,
                                                                   int acquisitionState, int receivedActScan,
                                                                   int numScans, std::string &mode,
                                                                   int &previousScanNumber, int currentScanNumber,
                                                                   int &stuckSentinelCount, int &acquire);
    bool                            processNewIndex(AcquisitionFrameState &frameState, int receivedIndex, int totSteps,
                                                   int acquisitionState, int receivedActScan, int numScans,
                                                   std::string &mode, int numSteps, int imageMode, int numImages);

    std::vector<double>             energy_scale;
    std::vector<double>             lens_scale;

    // A1Soft resets Image32Main to 0 for the last scan in fixed mode (LabVIEW-side bug, tracked
    // as documentation/Interface_Improvement_Suggestions.md); this workaround must stay
    // until that LabVIEW-side fix ships.
    enum ImageDataType {
        t_ImageBuff = 0,        // Accumulated image
        t_ImageMain32 = 1,      // Single acquisition image
    };
    ImageDataType                   t_Image;
    bool                            last_scan_;
    // Set once the driver has computed and pushed the first TotSteps value for this connection;
    // guards against a later idle GET * heartbeat overwriting a total now owned by the
    // acquisition state machine (see the totSteps case in ADMBSParameterManager::updateParameters()).
    bool                            totStepsSeeded_;
    std::vector<char>               substract_images(const char* image1, const char* image2, int length, int dataSize);

protected:
    int ADMBSAnalyserConnect_;
    int ADMBSAnalyserConnected_;
    int ADMBSAnalyserDataConnected_;
    int ADMBSAnalyserLiveDataConnected_;
    int ADMBSAnalyserLiveDataEnabled_;
    bool ADMBSAnalyserParamsInstantiated_;
    int ADMBSAnalyserTotalProgress_;
    int ADMBSAnalyserPreProgress_;
    int ADMBSAnalyserProgressCounter_;
    int ADMBSAnalyserProgressPct_;
    int ADMBSAnalyserImageIndex_;

    int ADMBSAnalyserDetectorOff_;
    int ADMBSAnalyserState_;
    int ADMBSAnalyserLastBuffer_;

    int ADMBSAnalyserEScale_;
    int ADMBSAnalyserLScale_;
    int ADMBSAnalyserStepNumber_;
    int ADMBSAnalyserScanNumber_;
    int ADMBSAnalyserCompletedScans_;
    int ADMBSAnalyserAbortAfterScan_;
    int ADMBSAnalyserAcqStartDelay_;
    int ADMBSAnalyserScanTime_;
    int ADMBSAnalyserLastScanTime_;
    int ADMBSAnalyserAcquireTime_;
    int ADMBSAnalyserControlTimeout_;
    int ADMBSAnalyserStandbyTimeoutMs_;
    int ADMBSAnalyserLastFrameLatencyMs_;
    int ADMBSAnalyserReconnectCount_;
    int ADMBSAnalyserStuckCount_;

    int AcqMode;
    #define FIRST_MBS_DETECTOR_PARAM AcqMode
    int AcqModeList;
    int CentreKE;
    int DithSteps;
    int Frames;
    int LensMode;
    int LMList;
    int PassEnergy;
    int PEList;
    int StepSize;
    int NumSteps;

    int ActScans;
    int DeflX;
    int DeflY;
    int EndKE;
    int FirstEnergy;
    int NumScans;
    int StartKE;
    int TotSteps;
    int Width;

    int StartX;
    int EndX;
    int StartY;
    int EndY;
    int NumSlice;
    int Discr;
    int AdcMask;
    int AdcOffset;
    int PCntType;
    int PcMask;
    int SoftBinX;
    int SoftBinY;

    int EscaleMult;
    int EscaleMax;
    int EscaleMin;
    int YScaleMult;
    int YScaleMax;
    int YScaleMin;
    int YScaleName;
    int XScaleMult;
    int XScaleMax;
    int XScaleMin;
    int XScaleName;

    int OverRange;
    int OverRArr;

    int SlitNo;
    int SlitNoList;

    int State;
    int Connection;
    int ConnectionList;
    int MonitorOn;
};

#endif
