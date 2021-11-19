#ifndef TEST_DETECTOR_H
#define TEST_DETECTOR_H

#include <epicsEvent.h>
#include <epicsMutex.h>
#include "ADDriver.h"

#include <map>
#include <string>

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
#define DRIVER_REVISION     0
#define DRIVER_MODIFICATION 0

#define EA_TRIGGER_INT 0
#define EA_TRIGGER_EXT 1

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

extern unsigned int debug_level;

void set_debug_level(unsigned int level){
  debug_level = level;
}

#define DEBUG(level, message) { \
  if (debug_level >= level) { \
    char buff[32];\
    epicsTime ts = epicsTime::getCurrent();\
    ts.strftime(buff, 32, "%Y-%m-%d %H:%M:%S.%06f");\
    std::cout << buff << " " << message << std::endl; }}


class epicsShareClass ADMBAnalyser : public ADDriver {

public:
	// ADMBAnalyser();
	                ADMBAnalyser(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort, NDDataType_t dataType,
                        int maxBuffers, size_t maxMemory,
                        int priority, int stackSize);

	virtual                         ~ADMBAnalyser();
	virtual void                    setShutter(int open);
    asynStatus                      readEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements, size_t *nIn);
	asynStatus                      writeInt32(asynUser *pasynUser, epicsInt32 value);
	asynStatus                      writeFloat64(asynUser *pasynUser, epicsFloat64 value);
    asynStatus                      writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual);
    void                            ADMBAnalyserTask();
    void                            setEnergyScales();
    asynStatus                      setMBSValue(int param, double value);
    void                            ADMBAnalyserLiveDataTask();
    asynStatus                      makeConnection();
    asynStatus                      disconnect();
    asynStatus                      connect();
    asynStatus                      connectData();
    asynStatus                      connectLiveData();
    // asynStatus readDeviceVisibleName();
    // asynStatus setupEPICSParameters();
    asynStatus                      asynPortConnect(const char *port, int addr, asynUser **ppasynUser, const char *inputEos, const char *outputEos);
    asynStatus                      asynPortDisconnect(asynUser *pasynUser);
    // asynStatus                      asynWriteRead(const char *command, char *response);
    // asynStatus                      asynWriteRead(const char *command);
    asynStatus                      flushData();
    asynStatus                      flushLiveData();
    asynStatus                      readStatus();
    asynStatus                      asynDataWriteRead(int requestedIndex, int *receivedIndex);
    asynStatus                      asynLiveDataRead();
    asynStatus                      asynWriteRead(const char *command, int bufferSize);
    asynStatus                      tryWriteReadCommand(JsonGenerator &jg, char replyArray[EA_MAX_STRING]);
    asynStatus                      doJsonCommand(JsonGenerator &jg);
private:
    // asynStatus      setEAParam(int index, int i);
    // asynStatus      setEAParam(int index, double d);
    // asynStatus      setEAParam(int index, std::string s); //string + enum method


    EAVariable*                     getEAParam(std::string name);
    EAVariable*                     getEAParam(int index);
    // void                            setEAParam(std::string name, std::string v);
    asynStatus                      getAll();
    template <class T1> int         setEAParam(int index, T1 v);
    template <class T1> int         setEAParam(std::string index, T1 v);
    // int                             setEAParam(int index, std::string v);
    // int                             setEAParam(int index, int v);
    // int                             setEAParam(int index, double v);

    asynUser                        *portUser_;
    asynUser                        *portDataUser_;
    asynUser                        *portLiveDataUser_;
    char                            driverPort_[EA_MAX_STRING];
    char                            driverDataPort_[EA_MAX_STRING];
    char                            driverLiveDataPort_[EA_MAX_STRING];
    // char                            driverPortSpec1_[EA_MAX_STRING];
    // char                            driverPortSpec2_[EA_MAX_STRING];
    epicsEventId                    startEventId_;
    epicsEventId                    stopEventId_;
    epicsMutexId                    liveMutex_;
    bool                            firstConnect_;
    JsonGenerator                   *jg;

    epicsTimeStamp                  acquireStart_;
    epicsTimeStamp                  scanStart_;
    epicsTimeStamp                  scanCurrent_;


    std::map<int, EAVariable*>      paramMap;
    int                             getParamIndex(std::string paramName);

    // int             action(std::string);
    void                            printParams();
    void                            createEAParams();
    // const std::string     triggerValues[];
    void                            createEAParam(int &i, EAVariable &v);
    void                            pushParams(); //send param list to json gen (to work out if string/number)
    asynStatus                      pushParam(EAVariable *ea);

    std::string                     makePutRandoms();
    std::string                     makeGetRandoms();
//    asynStatus                      dataCallback(const std::vector<int> pData);
    asynStatus                      dataCallback(char *pData, int width, int height, int index); //byteStream
    asynStatus                      liveDataCallback(char *pData, int width, int height); //byteStream
    asynStatus                      specCallback(EASpectrum spec);
    asynStatus                      updateParameters();
    asynStatus                      getSpectra();
    asynStatus                      startAcquisition();
    asynStatus                      stopAcquisition();
    asynStatus                      detectorAutoOff();
    asynStatus                      detectorOff();
    asynStatus                      getImageSize();

    asynStatus                      validateImageSize();
    asynStatus                      updateADParams();

    double                          *energy_scale;
    double                          *lens_scale;
    
    void                            debugMsg(std::string msg, int priority);
    int                             debug_priority;
    // void            setupParameters();
    // std::map<std::string, std::string> paramMap_;
    // std::map<int, std::string>         paramIndexes_;
protected:
    int ADMBAnalyserPauseAcq_;
    int ADMBAnalyserConnect_;
    int ADMBAnalyserConnected_;
    int ADMBAnalyserDataConnected_;
    int ADMBAnalyserLiveDataConnected_;
    bool ADMBAnalyserParamsInstatiated_;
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
    // int KEIncrement;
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

    // int rawInput;
};

#endif
