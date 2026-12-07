#ifndef TEST_DETECTOR_H
#define TEST_DETECTOR_H

#include <epicsEvent.h>
#include <epicsMutex.h>
#include "ADDriver.h"

#include <map>
#include <string>
#include <memory>

// Asyn driver includes
#include "asynOctetSyncIO.h"
#include "asynCommonSyncIO.h"

#include "JsonGenerator.h"
#include "EAVariable.h"

#define EA_MAX_STRING 8192 //4096
#define RETURN_BUFFER 8192
#define RETURN_BUFFER_DATA 40000000
#define ADMB_UPDATE_RATE 0.001

#define DRIVER_VERSION      1
#define DRIVER_REVISION     193
#define DRIVER_MODIFICATION 0

#define EA_TRIGGER_INT 0
#define EA_TRIGGER_EXT 1

#define WRITEREAD_TIMEOUT   1.5
#define MAX_ENERGY_SCALE    100000
#define MAX_LENS_SCALE      2000
#define MAX_NO_OF_STEPS     2000
#define THREAD_STACK_SIZE   (4*1024*1024)  // 4 MB; increase if deep call stacks are observed

#define ADMBAnalyserConnectString           "ADMBAnalyser_CONNECT"
#define ADMBAnalyserConnectedString         "ADMBAnalyser_CONNECTED"
#define ADMBAnalyserDataConnectedString     "ADMBAnalyserData_CONNECTED"
#define ADMBAnalyserLiveDataConnectedString "ADMBAnalyserLiveData_CONNECTED"
#define ADMBAnalyserPauseAcqString          "ADMBAnalyser_PAUSE_ACQ"
#define ADMBAnalyserTotalProgressString     "ADMBAnalyser_TOT_PROG"
#define ADMBAnalyserPreProgressString       "ADMBAnalyser_PRE_PROG"
#define ADMBAnalyserProgressCounterString   "ADMBAnalyser_PROG_CNTR"
#define ADMBAnalyserProgressPctString       "ADMBAnalyser_PROG_PCT"

#define ADMBAnalyserEnergyScaleString       "ADMBAnalyser_EScale"
#define ADMBAnalyserLensScaleString         "ADMBAnalyser_LScale"

#define ADMBAnalyserStepNumberString        "ADMBAnalyser_StepNumber"
#define ADMBAnalyserScanNumberString        "ADMBAnalyser_ScanNumber"
#define ADMBAnalyserCompletedScansString    "ADMBAnalyser_CompletedScans"
#define ADMBAnalyserAbortAfterScanString    "ADMBAnalyser_AbortAfterScan"

#define ADMBAnalyserScanTimeString          "ADMBAnalyser_ScanTime"
#define ADMBAnalyserLastScanTimeString      "ADMBAnalyser_LastScanTime"
#define ADMBAnalyserAcquireTimeString       "ADMBAnalyser_TotalTime"

#define ADMBAnalyserDetectorOffString       "ADMBAnalyser_DETECTOR_OFF"
#define ADMBAnalyserDetOffOverrideString    "ADMBAnalyser_DET_OFF_OVERRIDE"

extern int debug_level;

void set_debug_level(unsigned int level);

#define DEBUG(level, message) { \
  if (debug_level >= level) { \
    char buff[32];\
    epicsTime ts = epicsTime::getCurrent();\
    ts.strftime(buff, 32, "%Y-%m-%d %H:%M:%S.%06f");\
    std::cout << buff << " " << message << std::endl; }}


class epicsShareClass ADMBAnalyser : public ADDriver {

public:
    ADMBAnalyser(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort,
        int maxBuffers, size_t maxMemory, int priority, int stackSize, int debugLevel);

	virtual                         ~ADMBAnalyser();

    asynStatus                      readEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements, size_t *nIn);
	asynStatus                      writeInt32(asynUser *pasynUser, epicsInt32 value);
	asynStatus                      writeFloat64(asynUser *pasynUser, epicsFloat64 value);
    asynStatus                      writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual);
    void                            ADMBAnalyserTask();
    void                            ADMBAnalyserLiveDataTask();
    void                            setEnergyScales();
    asynStatus                      setMBSValue(int param, double value);
    asynStatus                      hardcodeDefaults();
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
    template <class T1> int setEAParam(int index, T1 v)
    {
        int rv = 1;
        auto it = paramMap.find(index);
        if (it != paramMap.end()) {
            std::string name = (*paramMap[index]).name;
            DEBUG(1, "Setting EA Param, name = " << name << ", index = " << index << ", value = " << v);
            rv = paramMap[index]->setValue(v);
        }
        else { DEBUG(1, "Param, index " << index << " not in parameter map."); }
        return rv;
    }
    template <class T1> int setEAParam(std::string index, T1 v)
    {
        int rv = 0;
        int idx = getParamIndex(index);
        auto it = paramMap.find(idx);
        if ((it != paramMap.end()) && (idx != -1)) {
            std::string name = (*paramMap[idx]).name;
            DEBUG(1, "Setting EAParam " << index << ", name = " << name << ", index = " << idx << ", value = " << v);
            rv = paramMap[idx]->setValue(v);
        }
        else { DEBUG(1, "Param '" << index << "' not in parameter map."); }
        return rv;
    }

    asynUser                        *portUser_;
    asynUser                        *portDataUser_;
    asynUser                        *portLiveDataUser_;
    char                            driverPort_[EA_MAX_STRING];
    char                            driverDataPort_[EA_MAX_STRING];
    char                            driverLiveDataPort_[EA_MAX_STRING];
    epicsEventId                    startEventId_;
    epicsEventId                    stopEventId_;
    epicsMutexId                    liveMutex_;
    bool                            firstConnect_;
    JsonGenerator                   *jg;

    epicsTimeStamp                  acquireStart_;
    epicsTimeStamp                  scanStart_;
    epicsTimeStamp                  scanCurrent_;

    std::map<int, std::unique_ptr<EAVariable>>  paramMap;
    std::map<std::string, int>      paramNameMap;
    int                             getParamIndex(std::string paramName);
    void                            printParams();
    void                            createEAParams();
    void                            createEAParam(int &i, std::unique_ptr<EAVariable> v);
    void                            pushParams();
    asynStatus                      pushParam(EAVariable *ea);

    std::string                     makePutRandoms();
    std::string                     makeGetRandoms();
    asynStatus                      dataCallback(char *pData, int width, int height, int index); //byteStream
    asynStatus                      liveDataCallback(char *pData, int width, int height, int index=1); //byteStream
    asynStatus                      specCallback(EASpectrum spec);
    asynStatus                      updateParameters();
    asynStatus                      getSpectra();
    asynStatus                      startAcquisition();
    asynStatus                      stopAcquisition();
    asynStatus                      getAcquisitionStats();
    asynStatus                      getAcquisitionImage();
    asynStatus                      detectorAutoOff();
    asynStatus                      detectorOff();
    asynStatus                      getImageSize();
    asynStatus                      validateImageSize();

    // Helper methods for ADMBAnalyserTask() state machine
    void                            handleAcquisitionWaitingState(int &acquire, int &pauseAcquire, 
                                                                  int &currentIndex, int &receivedIndex,
                                                                  int &currentPreImage, int &totPreImages,
                                                                  int &previousScanNumber, int &currentScanNumber,
                                                                  int &currentScanStepNumber, int &imageCounter,
                                                                  int &imageAcqCounter, int &numImages,
                                                                  int &numSteps, int &numScans, int &totSteps,
                                                                  int &arrayCounter);
    void                            handleMultiImageSequence(int &acquire, int &imageCounter, int &numImages, int &imageMode,
                                                             int &numScans, int &previousScanNumber, int &currentScanNumber,
                                                             int &currentIndex, int &lastIndex, int &receivedIndex,
                                                             int &currentPreImage, int &imageAcqCounter, std::string &mode);
    asynStatus                      processReceivedImageIndex(int receivedIndex, int &currentIndex, int &nextIndex, int &lastIndex,
                                                              int &currentScanNumber, int &currentPreImage, int &totPreImages,
                                                              int numSteps, std::string &mode, int &acquisitionState);
    asynStatus                      readAndProcessImage(int currentIndex, int &receivedIndex, int &imageAcqCounter,
                                                        int &previousScanNumber, int &currentScanNumber, int &currentScanStepNumber,
                                                        int numSteps, int numScans, int totSteps, int &numImages, int imageMode,
                                                        std::string &mode);
    void                            updateAcquisitionProgressCounters(int imageAcqCounter, int totSteps, int &currentScanNumber,
                                                                       int numScans, int numSteps, int currentIndex, int nextIndex,
                                                                       int &currentScanStepNumber, int &previousScanNumber);

    // Additional helper methods for error handling, abort logic, and protocol operations
    asynStatus                      handleAcquisitionStatsError(int connectionStatus);
    void                            handleAbortAfterScan(int &abortAfterScan, int &abortScanNumber, int &acquire,
                                                        std::string &mode, int completedScans, int numScans);
    asynStatus                      readAcquisitionStats(int &acquisitionState, int &receivedIndex, int &receivedActScan);
    asynStatus                      handleImageDataReading(int currentIndex, int &receivedIndex, int imageMode,
                                                          int numSteps, int numScans, int totSteps, std::string &mode,
                                                          int &currentScanNumber, int &previousScanNumber, int &currentScanStepNumber,
                                                          int &imageAcqCounter);
    void                            handleAcquisitionEndSequence(int &acquire);

    double                          *energy_scale;
    double                          *lens_scale;

    // Required as temporary fix to Image32Main = 0 for last scan in fixed mode
    enum ImageDataType {
        t_ImageBuff = 0,        // Accumulated image
        t_ImageMain32 = 1,      // Single acquisition image
    };
    ImageDataType                   t_Image;
    bool                            last_scan_;
    char*                           substract_images(const char* image1, const char* image2, int length, int dataSize);
    asynStatus                      reapplyVoltages(const char* contextMsg);

protected:
    int ADMBAnalyserPauseAcq_;
    int ADMBAnalyserConnect_;
    int ADMBAnalyserConnected_;
    int ADMBAnalyserDataConnected_;
    int ADMBAnalyserLiveDataConnected_;
    bool ADMBAnalyserParamsInstantiated_;
    int ADMBAnalyserTotalProgress_;
    int ADMBAnalyserPreProgress_;
    int ADMBAnalyserProgressCounter_;
    int ADMBAnalyserProgressPct_;

    int ADMBAnalyserDetectorOff_;
    int ADMBAnalyserDetOffOverride_;

    int ADMBAnalyserEScale_;
    int ADMBAnalyserLScale_;
    int ADMBAnalyserStepNumber_;
    int ADMBAnalyserScanNumber_;
    int ADMBAnalyserCompletedScans_;
    int ADMBAnalyserAbortAfterScan_;
    int ADMBAnalyserScanTime_;
    int ADMBAnalyserLastScanTime_;
    int ADMBAnalyserAcquireTime_;

    int AcqMode;
    #define FIRST_SIM_DETECTOR_PARAM AcqMode
    int CentreKE;
    int DithSteps;
    int Fitting;
    int Frames;
    int LensMode;
    int NameString;
    int PassEnergy;
    int Presentation;
    int RegName;
    int RelativePath;
    int StepSize;
    int NumSteps;

    int ActScans;
    int AddFms;
    int DateNumber;
    int Dbl10;
    int Comment1;
    int DeflX;
    int DeflY;
    int EndKE;
    int FirstEnergy;
    int GeneratedName;
    int LocDet;
    int NumScans;
    int Spin;
    int SpinOffs;
    int StartKE;
    int StartTime;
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
    int PsuMode;
    
    int RegNum;

    int Xtab;

    int Progress;

};

#endif
