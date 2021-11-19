//#include <boost/algorithm/string.hpp>

#include <stddef.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <iostream>
#include <algorithm> // std::transform std::copy
#include <iterator>
#include <sstream>
#include <typeinfo>
#include <unistd.h>
#include <arpa/inet.h>

#include <epicsTime.h>
#include <epicsThread.h>
#include <epicsEvent.h>
#include <epicsString.h>
#include <epicsStdio.h>
#include <epicsMutex.h>
#include <cantProceed.h>
#include <iocsh.h>

#include "ADDriver.h"
#include <epicsExport.h>
#include "rapidjson/rapidjson.h"
#include "rapidjson/document.h"

#include "ADMBAnalyser.h"
#include "EAVariable.h"

unsigned int debug_level;
static const char *driverName = "ADMBAnalyser";

#define MIN_DELAY 1e-5
#define WRITEREAD_TIMEOUT 1.5
#define CONNECTION_WAIT 0.0 // seconds to wait after connection before sending first message
#define RETRYREADCOUNT 5
#define HEARTBEATTIMER 1e6

#define MAX_ENERGY_SCALE 100000
#define MAX_LENS_SCALE 2000

#define MAX_NO_OF_STEPS 2000

static void ADMBAnalyserTaskC(void *drvPvt)
{
    ADMBAnalyser *pPvt = (ADMBAnalyser *)drvPvt;
    pPvt->ADMBAnalyserTask();
}

static void ADMBAnalyserLiveDataTaskC(void *drvPvt)
{
    ADMBAnalyser *pPvt = (ADMBAnalyser *)drvPvt;
    pPvt->ADMBAnalyserLiveDataTask();
}

ADMBAnalyser::ADMBAnalyser(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort, NDDataType_t dataType,
                         int maxBuffers, size_t maxMemory, int priority, int stackSize)
  : ADDriver(portName, 4, 100, maxBuffers, maxMemory,
               asynEnumMask | asynFloat64ArrayMask,
                asynEnumMask | asynFloat64ArrayMask, /* No interfaces beyond those set in ADDriver.cpp */
               0, 1, /* ASYN_CANBLOCK=0, ASYN_MULTIDEVICE=0, autoConnect=1 */
               priority, stackSize)
{
    srand (time(NULL));
    int status = asynSuccess;
    ADMBAnalyserParamsInstatiated_ = false;
    debug_level = 0;

    debug_priority = 3;
    createEAParams();

    // Setup flag to state this is our first connection
    firstConnect_ = true;

    portUser_  = NULL;
    portDataUser_ = NULL;
    DEBUG(1, "portName="<<portName);
    DEBUG(1, "DriverPort="<<driverPort);
    DEBUG(1, "DriverDataPort="<<driverDataPort);

    strcpy(driverPort_, driverPort);
    strcpy(driverDataPort_, driverDataPort);
    strcpy(driverLiveDataPort_, driverLiveDataPort);
    
    this->energy_scale = (double *)calloc(MAX_ENERGY_SCALE, sizeof(epicsFloat64));
    this->lens_scale = (double *)calloc(MAX_LENS_SCALE, sizeof(epicsFloat64));

    char versionString[20];
    const char *functionName = "ADMBAnalyser";
    /* Create the epicsEvents for signaling to the testulate task when acquisition starts and stops */
    startEventId_ = epicsEventCreate(epicsEventEmpty);
    if (!startEventId_) {
        printf("%s:%s epicsEventCreate failure for start event\n",
            driverName, functionName);
        return;
    }
    stopEventId_ = epicsEventCreate(epicsEventEmpty);
    if (!stopEventId_) {
        printf("%s:%s epicsEventCreate failure for stop event\n",
            driverName, functionName);
        return;
    }

    /* Set some default values for parameters */
    status =  setStringParam (ADManufacturer, "MB Scientific");
    status |= setStringParam (ADModel, "Electron Analyser");
    epicsSnprintf(versionString, sizeof(versionString), "%d.%d.%d", 
                  DRIVER_VERSION, DRIVER_REVISION, DRIVER_MODIFICATION);
    setStringParam(NDDriverVersion, versionString);
    setStringParam(ADSDKVersion, versionString);
    setStringParam(ADSerialNumber, "000");
    setStringParam(ADFirmwareVersion, "000");

    epicsInt32 colorMode = NDColorModeMono;
    setIntegerParam(NDColorMode, colorMode);


    setIntegerParam(NDDataType, 4);


    if (status) {
        printf("%s: unable to set camera parameters\n", functionName);
        return;
    }

    createParam(ADMBAnalyserConnectString,           asynParamInt32,    &ADMBAnalyserConnect_);
    createParam(ADMBAnalyserConnectedString,         asynParamInt32,    &ADMBAnalyserConnected_);
    createParam(ADMBAnalyserDataConnectedString,     asynParamInt32,    &ADMBAnalyserDataConnected_);
    createParam(ADMBAnalyserLiveDataConnectedString, asynParamInt32,    &ADMBAnalyserLiveDataConnected_);
    createParam(ADMBAnalyserPauseAcqString,          asynParamInt32,    &ADMBAnalyserPauseAcq_);
    createParam(ADMBAnalyserTotalProgressString,     asynParamInt32,    &ADMBAnalyserTotalProgress_);
    createParam(ADMBAnalyserPreProgressString,       asynParamInt32,    &ADMBAnalyserPreProgress_);
    createParam(ADMBAnalyserProgressCounterString,   asynParamInt32,    &ADMBAnalyserProgressCounter_);
    createParam(ADMBAnalyserProgressPctString,       asynParamInt32,    &ADMBAnalyserProgressPct_);
    createParam(ADMBAnalyserDetectorOffString,       asynParamInt32,    &ADMBAnalyserDetectorOff_);
    createParam(ADMBAnalyserDetOffOverrideString,    asynParamInt32,    &ADMBAnalyserDetOffOverride_);
    setIntegerParam(ADMBAnalyserConnected_,          0);
    setIntegerParam(ADMBAnalyserDataConnected_,      0);
    setIntegerParam(ADMBAnalyserLiveDataConnected_,  0);
    setIntegerParam(ADMBAnalyserPauseAcq_,           0);
    setIntegerParam(ADMBAnalyserTotalProgress_,      0);
    setIntegerParam(ADMBAnalyserPreProgress_,        0);
    setIntegerParam(ADMBAnalyserProgressCounter_,    0);
    setIntegerParam(ADMBAnalyserProgressPct_,        0);
    setIntegerParam(NDArrayCallbacks,                1);
    setIntegerParam(ADMBAnalyserDetectorOff_,        0);
    setIntegerParam(ADMBAnalyserDetOffOverride_,     0);

    createParam(ADMBAnalyserEnergyScaleString,       asynParamFloat64Array,  &ADMBAnalyserEScale_);
    createParam(ADMBAnalyserLensScaleString,         asynParamFloat64Array,  &ADMBAnalyserLScale_);
    createParam(ADMBAnalyserStepNumberString,        asynParamInt32,         &ADMBAnalyserStepNumber_);
    createParam(ADMBAnalyserScanNumberString,        asynParamInt32,         &ADMBAnalyserScanNumber_);
    createParam(ADMBAnalyserScanTimeString,          asynParamFloat64,       &ADMBAnalyserScanTime_);
    createParam(ADMBAnalyserLastScanTimeString,      asynParamFloat64,       &ADMBAnalyserLastScanTime_);
    createParam(ADMBAnalyserAcquireTimeString,       asynParamFloat64,       &ADMBAnalyserAcquireTime_);
    createParam(ADMBAnalyserCompletedScansString,    asynParamInt32,         &ADMBAnalyserCompletedScans_);
    createParam(ADMBAnalyserAbortAfterScanString,    asynParamInt32,         &ADMBAnalyserAbortAfterScan_);
    setIntegerParam(ADMBAnalyserStepNumber_,         0);
    setIntegerParam(ADMBAnalyserScanNumber_,         0);
    setIntegerParam(ADMBAnalyserScanNumber_,         0);
    setDoubleParam(ADMBAnalyserScanTime_,            0.0);
    setDoubleParam(ADMBAnalyserLastScanTime_,        0.0);
    setDoubleParam(ADMBAnalyserAcquireTime_,         0.0);
    setIntegerParam(ADMBAnalyserCompletedScans_,     0);
    setIntegerParam(ADMBAnalyserAbortAfterScan_,     0);

    // Create the epicsEvents for signalling to the SPECS Analyser task when acquisition starts
    this->startEventId_ = epicsEventCreate(epicsEventEmpty);
    if (!this->startEventId_){
      DEBUG(0, "epicsEventCreate failure for start event");
      status = asynError;
    }

    // Create the epicsEvents for signalling to the SPECS Analyser task when acquisition stops
    this->stopEventId_ = epicsEventCreate(epicsEventEmpty);
    if (!this->stopEventId_){
      DEBUG(0, "epicsEventCreate failure for stop event");
      status = asynError;
    }

    this->liveMutex_ = epicsMutexCreate();
    
    status |= makeConnection();
    /* Create the thread that updates the images */
    status = (epicsThreadCreate("ADMBAnalyserTask",
                                epicsThreadPriorityMedium,
                                RETURN_BUFFER_DATA*3,
                                //epicsThreadGetStackSize(epicsThreadStackBig)*5,
                                (EPICSTHREADFUNC)ADMBAnalyserTaskC,
                                this) == NULL);
    if (status) {
        printf("%s:%s epicsThreadCreate failure for ADMBAnalyser task\n",
            driverName, functionName);
        return;
    }

   status = (epicsThreadCreate("ADMBAnalyserLiveDataTask",
                                epicsThreadPriorityMedium,
                                RETURN_BUFFER_DATA*3,
                                //epicsThreadGetStackSize(epicsThreadStackBig)*5,
                                (EPICSTHREADFUNC)ADMBAnalyserLiveDataTaskC,
                                this) == NULL);
    if (status) {
        printf("%s:%s epicsThreadCreate failure for ADMBAnalyser Live Data task\n",
            driverName, functionName);
        return;
    }
    
    setIntegerParam(ADMBAnalyserPauseAcq_, 0);

}

ADMBAnalyser::~ADMBAnalyser() {
  delete jg;
}


asynStatus ADMBAnalyser::readStatus()
{
  int acquire = 0;
  int connected = 0;
  getIntegerParam(ADAcquire, &acquire);
  if (!acquire){
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (connected == 1){
      this->unlock();
      DEBUG(2, "Calling getAll from readStatus");
      if (!getAll()) {
        // Read status, OK
      } else {
        DEBUG(0, "Heartbeat failed, closing connection");
        this->disconnect();
      }
      this->lock();
    }
  }
  return asynSuccess;
}

/** This thread calls computeImage to compute new image data and does the callbacks to send it to higher layers.
  * It implements the logic for single, multiple or continuous acquisition. */
void ADMBAnalyser::ADMBAnalyserTask()
{

  epicsTimeStamp timeStamp;
  epicsTimeGetCurrent(&timeStamp);
  int status = asynSuccess;
  int acquire, pauseAcquire, currentIndex, receivedIndex;
  int imageCounter = 0;
  int numImagesCounter = 0;
  int imageMode, numImages;
  int numSteps = 0;
  int numScans = 0;
  int totSteps = 0;
  int totPreImages = 0;
  int currentPreImage = 0;
  int currentScanNumber = 0;
  int previousScanNumber = 0;
  int currentScanStepNumber = 0;
  int abortAfterScan = 0;
  int abortScanNumber = 0;
  std::string mode = "";

  while (firstConnect_){
    status = epicsEventWaitWithTimeout(stopEventId_, 1);
  }

  currentIndex = 0;
  this->lock();

  while (1){
    getIntegerParam(ADAcquire, &acquire);
    getIntegerParam(ADMBAnalyserPauseAcq_, &pauseAcquire);
    // If we are not acquiring or encountered a problem then wait for a semaphore that is given when acquisition is started
    if (!acquire){
      // Reset the paused state in case the previous acquisition had been paused
      setIntegerParam(ADMBAnalyserPauseAcq_, 0);
      jg->reset_image_index();
      setEAParam("actScans", 0);
      currentIndex = 1;
      receivedIndex = 0;
      totPreImages = 0;
      currentPreImage = 0;
      previousScanNumber = 0;

      if(!status){
        setStringParam(ADStatusMessage, "Waiting for the acquire command");
        setIntegerParam(ADAcquire, 0);
        int adstatus;
        getIntegerParam(ADStatus, &adstatus);
        if (adstatus != ADStatusAborted && adstatus != ADStatusError)
          setIntegerParam(ADStatus, ADStatusIdle);
      }
      setIntegerParam(ADNumExposuresCounter, 0);
      setIntegerParam(ADNumImagesCounter, 0);

      this->unlock();
      callParamCallbacks();
      DEBUG(1, "Waiting for acquire");
      status = epicsEventWait(this->startEventId_);
//      printf("STARTING\n");
//      epicsTimeGetCurrent(&ts);
//      epicsTimeShow(&ts, 1);

      // Record the start time of a scan
      epicsTimeGetCurrent(&scanStart_);
      epicsTimeGetCurrent(&acquireStart_);

      abortScanNumber = -1;

      // Flush the data channel
      DEBUG(0, "Flushing stale data from socket");
      this->flushData();

      setIntegerParam(ADMBAnalyserProgressPct_, 0);
      setIntegerParam(ADMBAnalyserPreProgress_, 0);
      setIntegerParam(ADMBAnalyserStepNumber_, 0);
      setIntegerParam(ADMBAnalyserScanNumber_, 0);
      setIntegerParam(ADMBAnalyserCompletedScans_, 0);
      setIntegerParam(ADMBAnalyserAbortAfterScan_, 0);

      DEBUG(0, "Sending start to LabVIEW application");
      this->lock();
      getIntegerParam(ADImageMode, &imageMode);

      if (!startAcquisition()) {
        setIntegerParam(ADAcquire, 1);
        setIntegerParam(ADStatus, ADStatusAcquire);
      }
      else {
        setIntegerParam(ADAcquire, 0);
        setIntegerParam(ADStatus, ADStatusError);
        setStringParam(ADStatusMessage, "ERROR: Could not start acquisition");
      }
      DEBUG(0, "Start acquisition complete, entering data loop");

//      setIntegerParam(NDArrayCounter, 0);
      setIntegerParam(ADNumImagesCounter, 0);
      imageCounter = 0;
      callParamCallbacks();

      mode = getEAParam("acqMode")->getStringValue();
      numSteps = getEAParam("numSteps")->getIntValue();
      if (numSteps < 1) {
        numSteps = 1;
        setEAParam("numSteps",numSteps);
        callParamCallbacks();
      }
      numScans = getEAParam("numScans")->getIntValue();

      if (mode == "Fixed"  || mode == "Dither"){
        totSteps = numScans;
      } else {
        totSteps = numScans * numSteps;
      }
      //setEAParam("totSteps", totSteps);
      setIntegerParam(ADMBAnalyserTotalProgress_, totSteps);
      setIntegerParam(TotSteps, totSteps);

      memset(this->energy_scale, 0, MAX_ENERGY_SCALE);
      double escalemin = getEAParam("EScaleMin")->getDoubleValue();
      double escalemult = getEAParam("EScaleMult")->getDoubleValue();
      double *dptr = this->energy_scale;
      for (int index = 0; index < numSteps; index++){
        *dptr = escalemin + ((double)index * escalemult);
        dptr++;
      }
      doCallbacksFloat64Array(this->energy_scale, numSteps, ADMBAnalyserEScale_, 0);

      memset(this->lens_scale, 0, MAX_LENS_SCALE);
      double lscalemin = getEAParam("XScaleMin")->getDoubleValue();
      double lscalemult = getEAParam("XScaleMult")->getDoubleValue();
      int numSlices = getEAParam("numSlice")->getIntValue();
      dptr = this->lens_scale;
      for (int index = 0; index < numSlices; index++){
        *dptr = lscalemin + ((double)index * lscalemult);
        dptr++;
      }
      doCallbacksFloat64Array(this->lens_scale, numSlices, ADMBAnalyserLScale_, 0);

//      getIntegerParam(NDArrayCounter, &imageCounter);
      getIntegerParam(ADNumImages, &numImages);
    }
    else {   

      if (!pauseAcquire && ADMBAnalyserParamsInstatiated_) {
        setStringParam(ADStatusMessage, "Acquiring data...");
          //Swept mode only?...
        // int totSteps = getEAParam("totSteps")->getIntValue();
        // if (totSteps < 1) {totSteps = 200;setEAParam("totSteps",totSteps);callParamCallbacks();}
      int actScans = (imageCounter/numSteps)+1;
      setEAParam("actScans", actScans);
      setIntegerParam(ActScans, getEAParam("actScans")->getIntValue());

        if (mode == "Swept"){
          if ((receivedIndex >= totSteps) && (numScans != 0)) {
            getIntegerParam(ADNumImagesCounter, &numImagesCounter);
            numImagesCounter++;
            setIntegerParam(ADNumImagesCounter, numImagesCounter);

            // See if acquisition is done
            if ((imageMode == ADImageSingle) ||
              ((imageMode == ADImageMultiple) &&
              (numImagesCounter >= numImages))) {
              setIntegerParam(ADAcquire, 0);
              setIntegerParam(ADStatus, ADStatusIdle);
              acquire = 0;
              detectorAutoOff();
            } else {
              // Inform the labview software to start acquiring again
              currentIndex = 1;
              receivedIndex = 0;
              currentPreImage = 0;
//              stopAcquisition();
              startAcquisition();
            }
          }
        } else {
          if ((imageCounter > (totSteps)) && (numScans != 0)) {
            getIntegerParam(ADNumImagesCounter, &numImagesCounter);
            numImagesCounter++;
            setIntegerParam(ADNumImagesCounter, numImagesCounter);
            // See if acquisition is done
            if ((imageMode == ADImageSingle) ||
              ((imageMode == ADImageMultiple) &&
              (numImagesCounter >= numImages))) {
              setIntegerParam(ADAcquire, 0);
              setIntegerParam(ADStatus, ADStatusIdle);
              acquire = 0;
              detectorAutoOff();
            } else {
              // Inform the labview software to start acquiring again
              currentIndex = 1;
              receivedIndex = 0;
              currentPreImage = 0;
              startAcquisition();
            }
          }
        }
        // else {stopAcq = false;}
        callParamCallbacks();
        
        if (acquire) {
//          printf("START WAITING FOR IMAGE\n");
//          epicsTimeGetCurrent(&ts);
//          epicsTimeShow(&ts, 1);

          // Indexing is different for the different modes
          // If we are fixed or dither the first frame is index 1
          // If we are in swept mode the first valid index is 0
          // In swept mode negative index values are invalid images
          if (mode == "Swept"){
            status = asynDataWriteRead(currentIndex-1, &receivedIndex); 
          } else {
            status = asynDataWriteRead(currentIndex, &receivedIndex); 
            // Record the current time of a scan
            epicsTimeGetCurrent(&scanCurrent_);
            // Work out the difference and record it
            double diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
            setDoubleParam(ADMBAnalyserScanTime_, diff);
            setDoubleParam(ADMBAnalyserLastScanTime_, diff);
            diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
            setDoubleParam(ADMBAnalyserAcquireTime_, diff);
            // Record the new start time of a scan (for fixed/dither)
            epicsTimeGetCurrent(&scanStart_);
          }


          if (!status){
            // Indexing is different for the different modes
            // If we are fixed or dither the first frame is index 1
            // If we are in swept mode the first valid index is 0
            // In swept mode negative index values are invalid images
            if (mode == "Swept"){
              // Check if we are receiving negative frames
              if (receivedIndex < 0){
                if (previousScanNumber != currentScanNumber){
                  // Record the current time of a scan
                  epicsTimeGetCurrent(&scanCurrent_);
                  // Work out the difference and record it
                  double diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
                  setDoubleParam(ADMBAnalyserScanTime_, diff);
                  setDoubleParam(ADMBAnalyserLastScanTime_, diff);
                  previousScanNumber = currentScanNumber;
                  diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
                  setDoubleParam(ADMBAnalyserAcquireTime_, diff);
                  // Record the start time of a scan (for fixed/dither)
                  epicsTimeGetCurrent(&scanStart_);

                }
                if (totPreImages == 0){
                  totPreImages = -receivedIndex;
                }
                currentPreImage = totPreImages + receivedIndex + 1;
                setIntegerParam(ADMBAnalyserPreProgress_, (currentPreImage * 100 / totPreImages));
              }
              receivedIndex++;
              if (receivedIndex > 0){
                currentScanNumber = 1;
                currentScanStepNumber = receivedIndex;
                while (currentScanStepNumber > numSteps){
                  currentScanStepNumber -= numSteps;
                  currentScanNumber += 1;
                }
                setIntegerParam(ADMBAnalyserStepNumber_, currentScanStepNumber);
                setIntegerParam(ADMBAnalyserScanNumber_, currentScanNumber);

                if (totSteps > 0) {
                  setIntegerParam(ADMBAnalyserProgressPct_, (receivedIndex * 100 / totSteps));
                }
                setIntegerParam(ADMBAnalyserProgressCounter_, receivedIndex);
              }
              currentIndex = receivedIndex + 1;
            } else {
              // Only increase the image request index if we has correctly read out the image
              if (receivedIndex != 0){
                currentIndex = receivedIndex + 1;
              } else {
                currentIndex++;
              }

              if (totSteps > 0) {
                if (currentIndex >= 0){
                  setIntegerParam(ADMBAnalyserProgressPct_, (currentIndex * 100 / totSteps));
                }
              } else {
                setIntegerParam(ADMBAnalyserProgressPct_, 0);
              }
              if (currentIndex >= 0){
                imageCounter = currentIndex;
              }
              if (imageCounter == 0){
                setIntegerParam(ADMBAnalyserProgressCounter_, 0);
                setIntegerParam(ADMBAnalyserStepNumber_, 1);
                setIntegerParam(ADMBAnalyserScanNumber_, imageCounter);
//                printf("FIXED Image counter: %d\n", imageCounter);
              } else {
                setIntegerParam(ADMBAnalyserProgressCounter_, imageCounter-1);
//                printf("FIXED Image counter: %d\n", imageCounter-1);
                setIntegerParam(ADMBAnalyserStepNumber_, 1);
                setIntegerParam(ADMBAnalyserScanNumber_, imageCounter-1);
              }
            }
            // Increase image counter
            callParamCallbacks();
            jg->refresh();
          }
          else {
            // Failure to retrieve image
            // Break out of the acquisition
            setIntegerParam(ADAcquire, 0);
            acquire = 0;
            DEBUG(0, "Failed to retrieve the image, breaking out of acquisition");
            //debug_level = 5;
          }

          // If abort after scan set then stop here
          getIntegerParam(ADMBAnalyserAbortAfterScan_, &abortAfterScan);
          if (mode == "Swept"){
            if (abortAfterScan != 0){
              int completedScans;
              getIntegerParam(ADMBAnalyserCompletedScans_, &completedScans);
              if (abortScanNumber == -1){
                abortScanNumber = completedScans + 1;
                DEBUG(1, "Setting abort current scan number to :" << abortScanNumber);
              } else {
                DEBUG(1, "Current scan number :" << completedScans);
                if (abortScanNumber == completedScans){
                  DEBUG(0, "Aborting after scan - turn on override and set acquire off");
                  setIntegerParam(ADMBAnalyserDetOffOverride_, 0);
                  setIntegerParam(ADAcquire, 0);
                }
              }
            }
          } else {
            if (abortAfterScan != 0){
              DEBUG(0, "Aborting after scan - turn on override and set acquire off");
              setIntegerParam(ADMBAnalyserDetOffOverride_, 0);
              setIntegerParam(ADAcquire, 0);
            }
          }
          getIntegerParam(ADAcquire, &acquire);
          if (!acquire) {
            DEBUG(0, "Acquisition loop - stopAcquisition() called");
            stopAcquisition();
            detectorAutoOff();
            // Send notification to waiting thread
            epicsEventSignal(this->stopEventId_);
          }
        }
      }
      callParamCallbacks();
    }
  }
}

void ADMBAnalyser::setEnergyScales()
{
      int numSteps = getEAParam("numSteps")->getIntValue();
      if (numSteps < 1) {
        numSteps = 1;
      }

      memset(this->energy_scale, 0, MAX_ENERGY_SCALE);
      double escalemin = getEAParam("EScaleMin")->getDoubleValue();
      double escalemult = getEAParam("EScaleMult")->getDoubleValue();
      double *dptr = this->energy_scale;
      for (int index = 0; index < numSteps; index++){
        *dptr = escalemin + ((double)index * escalemult);
        dptr++;
      }
      doCallbacksFloat64Array(this->energy_scale, numSteps, ADMBAnalyserEScale_, 0);

      memset(this->lens_scale, 0, MAX_LENS_SCALE);
      double lscalemin = getEAParam("XScaleMin")->getDoubleValue();
      double lscalemult = getEAParam("XScaleMult")->getDoubleValue();
      int numSlices = getEAParam("numSlice")->getIntValue();
      dptr = this->lens_scale;
      for (int index = 0; index < numSlices; index++){
        *dptr = lscalemin + ((double)index * lscalemult);
        dptr++;
      }
      doCallbacksFloat64Array(this->lens_scale, numSlices, ADMBAnalyserLScale_, 0);
}

void ADMBAnalyser::ADMBAnalyserLiveDataTask()
{
  int status = asynSuccess;
  int connected = 0;
  DEBUG(1, "ADMBAnalyserLiveDataTask");
  while(1) {
    getIntegerParam(ADMBAnalyserConnected_, &connected);
    if (connected){
      status = asynLiveDataRead();
      if (!status){
        DEBUG(2, "Live image read success");
      }
      else {
        DEBUG(2, "Live Data read fail");
        epicsThreadSleep(0.1);
      }
    } else {
      epicsThreadSleep(0.1);
    }
  }
}

asynStatus ADMBAnalyser::getSpectra() {
    asynStatus status = asynSuccess;
    EASpectrum Spec_EDC;
    Spec_EDC.type = EDC;
    Spec_EDC.index = 0;

    EASpectrum Spec_Y;
    Spec_Y.type = Y_DISTRIBUTION;
    Spec_Y.index = 0;

    char cmd[EA_MAX_STRING];

    std::string jsonOut(jg->getSpectrum(Spec_EDC));
    sprintf(cmd, jsonOut.c_str() );

    status = asynWriteRead(cmd, RETURN_BUFFER);
    // status = asynWriteRead(jg->getSpectrum(Y_DISTRIBUTION));
    jsonOut = jg->getSpectrum(Spec_Y);
    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, RETURN_BUFFER);
    return status;
}

//asynStatus ADMBAnalyser::dataCallback(const std::vector<int> pDataIn)
//{
//    DEBUG(3, "dataCallback(const std::vector<int>)...");
//    asynStatus status = asynSuccess;
//    NDArray *pImage;
//    int ndims = 2;
//    size_t dims[ndims]; //dimentions width, height, depth etc
//    int arrayCallbacks;
//    int imageCounter;
//    // int numImagesCounter;
//    epicsTimeStamp timeStamp;
//    
//
//    int xStart = getEAParam("startX")->getIntValue();
//    int xEnd   = getEAParam("endX")->getIntValue();
//    int yStart = getEAParam("startY")->getIntValue();
//    int yEnd   = getEAParam("endY")->getIntValue();
//    // dims[0] = (size_t)(paramMap[getParamIndex("NoSteps")]->getIntValue()); //MAX_DIMS*nmodules_;  //length of array - nslices or nSteps
//    dims[0] = xEnd - xStart;
//    dims[1] = yEnd - yStart;
//
//
//    // Get the current time
//    epicsTimeGetCurrent(&timeStamp);
//    getIntegerParam(NDArrayCounter, &imageCounter);
//
//    // Allocate a new image buffer
//    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*sizeof(epicsInt32), NULL);
//    // getIntegerParam(SDReadout, &readoutMode);
//
//    DEBUG(4, "Input vector length = "<< pDataIn.size());
//    DEBUG(5, "Input vector first element = "<< pDataIn.at(0));
//
//    memcpy(pImage->pData, &(*pDataIn.begin()), dims[0]*dims[1]*sizeof(epicsInt32));
//
//    pImage->dataType = NDInt32;
//    pImage->ndims = ndims;
//    pImage->dims[0].size = dims[0];
//    pImage->dims[0].offset = 0;
//    pImage->dims[0].binning = 1;
//    pImage->dims[1].size = dims[1];
//    pImage->dims[1].offset = 0;
//    pImage->dims[1].binning = 1;
//
//    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);
//
//    // Set the uniqueId and time stamp
//    // pImage->uniqueId = imageCounter;  // will need to pass imageCounter into this method, or just do getIntegerParam here (don't increment in this method)
//    pImage->uniqueId = imageCounter;
//    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;
//
//    // Get any attributes that have been defined for this driver
//    this->getAttributes(pImage->pAttributeList); // read from an XML file
//
//    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
//    if (arrayCallbacks) {
//        /* Call the NDArray callback */
//        /* Must release the lock here, or we can get into a deadlock, because we can
//         * block on the plugin lock, and the plugin can be calling us */
//        unlock();
//        doCallbacksGenericPointer(pImage, NDArrayData, 0);
//        lock();
//    }
//
//    /* We save the most recent good image buffer so it can be used in the
//     * readADImage function.  Now release it. */
//    if (this->pArrays[0]) this->pArrays[0]->release();
//    this->pArrays[0] = pImage;
//
//
//    /* Update any changed parameters */
//    callParamCallbacks();
//
//    // get spectra
//
//    return status;
//}

asynStatus ADMBAnalyser::dataCallback(char *pDataIn, int width, int height, int index)
{
    DEBUG(3, "dataCallback(char *pDataIn, int width, int height)...");
    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 2;
    size_t dims[ndims]; //dimentions width, height, depth etc
    int arrayCallbacks;
    int imageCounter;
    int dataSize = sizeof(epicsInt32);
    // int numImagesCounter;
    epicsTimeStamp timeStamp;

    dims[0] = width;
    dims[1] = height;

    // Get the current time
    epicsTimeGetCurrent(&timeStamp);
    getIntegerParam(NDArrayCounter, &imageCounter);

    DEBUG(3, "Dimensions: " << dims[0] << "," << dims[1]);

    // Allocate a new image buffer
    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*dataSize, NULL);
    // getIntegerParam(SDReadout, &readoutMode);

    //Flip image
    char *imageBuffer = new char[width*height*dataSize];
    for (int i = 0; i < height; i++) {
      //printf("Copy from %d to %d into %d\n", (i*width*dataSize), (((i+1)*width*dataSize)-1), (((width*height)-(width*(i+1)))*dataSize));
      std::copy ( &pDataIn[i*width*dataSize], &pDataIn[((i+1)*width*dataSize)], &imageBuffer[((width*height)-(width*(i+1)))*dataSize] );
    }

    memcpy(pImage->pData, imageBuffer, dims[0]*dims[1]*dataSize);

    pImage->dataType = NDInt32;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->dims[1].size = dims[1];
    pImage->dims[1].offset = 0;
    pImage->dims[1].binning = 1;

    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);

    // Set the uniqueId and time stamp
    // pImage->uniqueId = imageCounter;  // will need to pass imageCounter into this method, or just do getIntegerParam here (don't increment in this method)
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    // Get any attributes that have been defined for this driver
    this->getAttributes(pImage->pAttributeList); // read from an XML file

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        /* Call the NDArray callback */
        /* Must release the lock here, or we can get into a deadlock, because we can
         * block on the plugin lock, and the plugin can be calling us */
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, index);
        lock();
    }

    /* We save the most recent good image buffer so it can be used in the
     * readADImage function.  Now release it. */
    if (this->pArrays[index]) this->pArrays[index]->release();
    this->pArrays[index] = pImage;


    /* Update any changed parameters */
    callParamCallbacks();

    delete imageBuffer;

    return status;
}

asynStatus ADMBAnalyser::liveDataCallback(char *pDataIn, int width, int height)
{
    DEBUG(3, "liveDataCallback(char *pDataIn, int width, int height)...");
    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 2;
    size_t dims[ndims]; //dimentions width, height, depth etc
    int arrayCallbacks;
    int imageCounter = 0;
    int dataSize = sizeof(epicsInt32);
    // int numImagesCounter;
    epicsTimeStamp timeStamp;

    this->lock();

    dims[0] = width;
    dims[1] = height;

    // Get the current time
    epicsTimeGetCurrent(&timeStamp);
    // getIntegerParam(NDArrayCounter, &imageCounter);

    // Allocate a new image buffer
    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*dataSize, NULL);
    // getIntegerParam(SDReadout, &readoutMode);

    //Flip image
    char *imageBuffer = new char[width*height*dataSize];
    for (int i = 0; i < height; i++) {
      std::copy ( &pDataIn[i*width*dataSize], &pDataIn[((i+1)*width-1)*dataSize], &imageBuffer[((width*height)-(width*(i+1)))*dataSize] );
    }

    memcpy(pImage->pData, imageBuffer, dims[0]*dims[1]*dataSize);

    pImage->dataType = NDInt32;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->dims[1].size = dims[1];
    pImage->dims[1].offset = 0;
    pImage->dims[1].binning = 1;

    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);

    // Set the uniqueId and time stamp
    // pImage->uniqueId = imageCounter;  // will need to pass imageCounter into this method, or just do getIntegerParam here (don't increment in this method)
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    // Get any attributes that have been defined for this driver
    this->getAttributes(pImage->pAttributeList); // read from an XML file

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        /* Call the NDArray callback */
        /* Must release the lock here, or we can get into a deadlock, because we can
         * block on the plugin lock, and the plugin can be calling us */
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, 1);
        lock();
    }

    /* We save the most recent good image buffer so it can be used in the
     * readADImage function.  Now release it. */
    if (this->pArrays[0]) this->pArrays[0]->release();
    this->pArrays[0] = pImage;


    /* Update any changed parameters */
    callParamCallbacks();

    delete imageBuffer;
    this->unlock();
    return status;
}

asynStatus ADMBAnalyser::getImageSize()
{
  DEBUG(4, "Updating image dimensions");
  int xStart = getEAParam("startX")->getIntValue();
  int xEnd   = getEAParam("endX")->getIntValue();
  int yStart = getEAParam("startY")->getIntValue();
  int yEnd   = getEAParam("endY")->getIntValue();
  int xBin   = getEAParam("softBinX")->getIntValue(); 
  int yBin   = getEAParam("softBinY")->getIntValue(); 
  int xWidth = xEnd - xStart + 1;
  int yWidth = yEnd - yStart + 1;
  DEBUG(4, "Read startX: " << xStart);
  DEBUG(4, "Read endX: " << xEnd);
  DEBUG(4, "Read startY: " << yStart);
  DEBUG(4, "Read endY: " << xEnd);
  DEBUG(4, "Read softBinX: " << xBin);
  DEBUG(4, "Read softBinY: " << yBin);
  DEBUG(4, "Read xWidth: " << xWidth);
  DEBUG(4, "Read yWidth: " << yWidth);

  if (xBin == 0) {xBin = 1;}
  if (yBin == 0) {yBin = 1;}

  jg->ADParamSet.ADMinX = xStart;
  jg->ADParamSet.ADMinY = yStart;
  jg->ADParamSet.ADSizeX = xWidth;
  jg->ADParamSet.ADSizeY = yWidth;
  jg->ADParamSet.ADBinX = xBin;
  jg->ADParamSet.ADBinY = yBin;
  // Sensor size is the maximum sensor size, ignore the minimum limits
  jg->ADParamSet.ADMaxSizeX = getEAParam("endX")->getIntMax(); // - getEAParam("startX")->getIntMin();
  jg->ADParamSet.ADMaxSizeY = getEAParam("endY")->getIntMax(); // - getEAParam("startY")->getIntMin();
  jg->ADParamSet.NDArraySizeX = xWidth;// / xBin;
  jg->ADParamSet.NDArraySizeY = yWidth;// / yBin;

  setIntegerParam(ADMinX, jg->ADParamSet.ADMinX);
  setIntegerParam(ADMinY, jg->ADParamSet.ADMinY);
  setIntegerParam(ADBinX, jg->ADParamSet.ADBinX);
  setIntegerParam(ADBinY, jg->ADParamSet.ADBinY);
  setIntegerParam(ADSizeX, jg->ADParamSet.ADSizeX);
  setIntegerParam(ADSizeY, jg->ADParamSet.ADSizeY);
  setIntegerParam(ADMaxSizeX, jg->ADParamSet.ADMaxSizeX);
  setIntegerParam(ADMaxSizeY, jg->ADParamSet.ADMaxSizeY);
  setIntegerParam(NDArraySizeX, jg->ADParamSet.NDArraySizeX);
  setIntegerParam(NDArraySizeY, jg->ADParamSet.NDArraySizeY);
  setIntegerParam(NDArraySize , jg->ADParamSet.ADMaxSizeX*jg->ADParamSet.ADMaxSizeY*sizeof(epicsInt32));
  return asynSuccess;
}


asynStatus ADMBAnalyser::specCallback(EASpectrum spec)
{
    DEBUG(1, "specCallback...");
    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 1;
    size_t dims[ndims]; //dimentions width, height, depth etc
    int arrayCallbacks;
    int imageCounter;
    // int numImagesCounter;
    epicsTimeStamp timeStamp;
    

    // Get the current time
    epicsTimeGetCurrent(&timeStamp);
    getIntegerParam(NDArrayCounter, &imageCounter);

    const std::vector<double> spectrum_array = spec.spectrum_array;
    dims[0] = spectrum_array.size();


    // Allocate a new image buffer
    pImage = this->pNDArrayPool->alloc(ndims, dims, NDFloat64, dims[0]*sizeof(epicsFloat64), NULL);
    // getIntegerParam(SDReadout, &readoutMode);

    memcpy(pImage->pData, &(*spectrum_array.begin()), dims[0]*sizeof(epicsFloat64));

    pImage->dataType = NDFloat64;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;

    // pImage->pAttributeList->add("ColorMode", "Color Mode", NDAttrInt32, &colorMode);

    // Set the uniqueId and time stamp
    // pImage->uniqueId = imageCounter;  // will need to pass imageCounter into this method, or just do getIntegerParam here (don't increment in this method)
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    // Get any attributes that have been defined for this driver
    this->getAttributes(pImage->pAttributeList); // read from an XML file

    int i = 1;
    if (spec.type == EDC) {i=1;}
    else if (spec.type == Y_DISTRIBUTION) {i = 2;}

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        /* Call the NDArray callback */
        /* Must release the lock here, or we can get into a deadlock, because we can
         * block on the plugin lock, and the plugin can be calling us */
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, i);
        lock();
    }

    

    /* We save the most recent good image buffer so it can be used in the
     * readADImage function.  Now release it. */
    if (this->pArrays[i]) this->pArrays[i]->release();
    this->pArrays[i] = pImage;

    /* Update any changed parameters */
    callParamCallbacks();

    return status;
}



asynStatus ADMBAnalyser::makeConnection()
{
  char cmd[EA_MAX_STRING];
  int status = asynSuccess;
  status = connect();
  status |= connectData();
  status |= connectLiveData();

  if (status == asynSuccess){

    if (firstConnect_){
      jg = new JsonGenerator();
      DEBUG(0, "JsonGenerator instantiated");

      jg->UpdateADParamSet();
      DEBUG(0, "JsonGenerator updateADParamSet called");

      stopAcquisition();
      detectorOff();

      std::vector<EAVariable*> v;
      // To set the number of dither steps we need to change mode to
      // dither mode first
      setEAParam(AcqMode, "Dither");
      v.clear();
      v.push_back(getEAParam(AcqMode));
      std::string jsonOutDM(jg->put(v));
      sprintf(cmd, jsonOutDM.c_str() );
//      status = asynWriteRead(cmd, EA_MAX_STRING);
//      epicsThreadSleep(1.0);

      // Attempt to set dither steps to 18
      setEAParam(DithSteps, 18);
      v.clear();
      v.push_back(getEAParam(DithSteps));
      std::string jsonOutDS(jg->put(v));
      sprintf(cmd, jsonOutDS.c_str() );
      status = asynWriteRead(cmd, EA_MAX_STRING);
//      epicsThreadSleep(1.0);

      // Put the mode back to fixed
      setEAParam(AcqMode, "Fixed");
      v.clear();
      v.push_back(getEAParam(AcqMode));
      std::string jsonOutFM(jg->put(v));
      sprintf(cmd, jsonOutFM.c_str() );
//      status = asynWriteRead(cmd, EA_MAX_STRING);
//      epicsThreadSleep(1.0);

      // Attempt to set default CentreKE to 200
      setEAParam(CentreKE, 200.0);
      v.clear();
      v.push_back(getEAParam(CentreKE));
      std::string jsonOutKE(jg->put(v));
      sprintf(cmd, jsonOutKE.c_str() );
      status = asynWriteRead(cmd, EA_MAX_STRING);

      firstConnect_ = false;
    }
    if (!ADMBAnalyserParamsInstatiated_){
      DEBUG(0, "First connection - Initialise parameters");
      if (!getAll()) {
        DEBUG(0, "Created "<<paramMap.size()<<" Electron Analyser parameters.");
        ADMBAnalyserParamsInstatiated_ = true;
        printParams();
        getImageSize();
        validateImageSize();
      } else {
        DEBUG(0, "Connection Failure");
        setIntegerParam(ADStatus, ADStatusError);
        setStringParam(ADStatusMessage, "Failed to reconnect to LabVIEW");
        setIntegerParam(ADMBAnalyserConnected_, 0);
      }
    } else {
      setIntegerParam(ADStatus, ADStatusIdle);
      setStringParam(ADStatusMessage, "");
    }
  } else {
    setIntegerParam(ADStatus, ADStatusError);
    setStringParam(ADStatusMessage, "Failed to reconnect to LabVIEW");
  }
  callParamCallbacks();
  return (asynStatus)status;
}

asynStatus ADMBAnalyser::connect()
{
//  asynStatus status = asynSuccess;
  int status = 0;
  // const char *functionName = "ADMBAnalyser::connect";

  // Connect our Asyn user to the low level port that is a parameter to this constructor
  status = asynPortConnect(driverPort_, 0, &portUser_, "\r\n", "\r\n");

  // Force reconnection to the control channel to ensure the LabVIEW application
  // hasn't closed the connection due to inactivity
  asynUser *tmp;
  status = pasynCommonSyncIO->connect(driverPort_, 0, &tmp, NULL);
  pasynManager->waitConnect(tmp, 0.5);
  pasynManager->waitConnect(portUser_, 0.5);
  tmp->timeout = 0.5;
  portUser_->timeout = 0.5;
  status |= pasynCommonSyncIO->disconnectDevice(tmp);
  status |= pasynCommonSyncIO->connectDevice(tmp);
  // If we don't wait for a short while here then the LabVIEW application does
  // not see the first message
  sleep(1);

  if (status != asynSuccess){
    DEBUG(0, "Connection Failure");
    setIntegerParam(ADMBAnalyserConnected_,     0);
  } else {
    DEBUG(0, "Connection Success, using port "<<driverPort_);
    setIntegerParam(ADMBAnalyserConnected_,     1);
  } 
  return (asynStatus)status;
}

asynStatus ADMBAnalyser::connectData()
{
  int status = asynSuccess;
  status = pasynOctetSyncIO->connect(driverDataPort_, 0, &portDataUser_, NULL);
  //status = asynPortConnect(driverDataPort_, 1, &portDataUser_, "", "");
  if (!firstConnect_){
    pasynCommonSyncIO->disconnectDevice(portDataUser_);
    pasynCommonSyncIO->connectDevice(portDataUser_);
  }
  if (status != asynSuccess){
    DEBUG(0, "Data Connection Failure");
    setIntegerParam(ADMBAnalyserDataConnected_,     0);
  } else {
    DEBUG(0, "Data Connection Success, using port "<<driverDataPort_);
    setIntegerParam(ADMBAnalyserDataConnected_,     1);
  }
  return (asynStatus)status;
}

asynStatus ADMBAnalyser::connectLiveData()
{
  int status = asynSuccess;

epicsMutexMustLock(liveMutex_);

  status = pasynOctetSyncIO->connect(driverLiveDataPort_, 0, &portLiveDataUser_, NULL);
  //status = asynPortConnect(driverDataPort_, 1, &portDataUser_, "", "");
  if (!firstConnect_){
    pasynCommonSyncIO->disconnectDevice(portLiveDataUser_);
    pasynCommonSyncIO->connectDevice(portLiveDataUser_);
  }
//  }


epicsMutexUnlock(liveMutex_);

  if (status != asynSuccess){
    DEBUG(0, "Live Data Connection Failure");
    setIntegerParam(ADMBAnalyserLiveDataConnected_,     0);
  } else {
    DEBUG(0, "Live Data Connection Success, using port "<<driverLiveDataPort_);
    setIntegerParam(ADMBAnalyserLiveDataConnected_,     1);
  }


  return (asynStatus)status;
}

asynStatus ADMBAnalyser::disconnect()
{
  asynStatus status = asynSuccess;
  // const char *functionName = "ADMBAnalyser::disconnect";
  int connected = 0;
  getIntegerParam(ADMBAnalyserConnected_, &connected);
  // We can only force a disconnect if we are connected
  if (connected == 1){
    // Connect our Asyn user to the low level port that is a parameter to this constructor
    status = asynPortDisconnect(portUser_);
    if (status != asynSuccess){
      DEBUG(0, "Failed to disconnect to low level asynOctetSyncIO port" << driverPort_);
    }
    status = asynPortDisconnect(portDataUser_);
    if (status != asynSuccess){
      DEBUG(0, "Failed to disconnect to low level asynOctetSyncIO port" << driverDataPort_);
    }

    epicsMutexMustLock(liveMutex_);
    pasynCommonSyncIO->disconnectDevice(portLiveDataUser_);
    status = asynPortDisconnect(portLiveDataUser_);
    epicsMutexUnlock(liveMutex_);
    if (status != asynSuccess){
      DEBUG(0, "Failed to disconnect to low level asynOctetSyncIO port" << driverLiveDataPort_);
    }
    setIntegerParam(ADMBAnalyserConnected_,         0);
    setIntegerParam(ADMBAnalyserDataConnected_,     0);
    setIntegerParam(ADMBAnalyserLiveDataConnected_, 0);
    setIntegerParam(ADStatus, ADStatusError);
    setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
  }
  callParamCallbacks();
  return status;
}


asynStatus ADMBAnalyser::asynPortConnect(const char *port, int addr, asynUser **ppasynUser, const char *inputEos, const char *outputEos)
{
  asynStatus status = asynSuccess;
  status = pasynOctetSyncIO->connect( port, addr  , ppasynUser, NULL);
  if (status) {
    return status;
  }
  status = pasynOctetSyncIO->setInputEos(*ppasynUser, inputEos, strlen(inputEos));
  status = pasynOctetSyncIO->setOutputEos(*ppasynUser, outputEos, strlen(outputEos));
  // Record that we are connected
  if (addr == 0) {setIntegerParam(ADMBAnalyserConnected_, 1);}
  return status;
}


asynStatus ADMBAnalyser::asynPortDisconnect(asynUser *pasynUser)
{
  asynStatus status = asynSuccess;

  status = pasynOctetSyncIO->disconnect(pasynUser);
  if (status) {
    //
  }
  // Record that we are not connected
  setIntegerParam(ADMBAnalyserConnected_, 0);

  return status;
}


asynStatus ADMBAnalyser::asynWriteRead(const char *command, int returnBufferSize = EA_MAX_STRING)
{
  DEBUG(5, "asynWriteRead...");
  asynStatus status = asynSuccess;
  int eomReason;
  size_t nwrite = 0;
  size_t nread = 0;
  int connected = 0;
  char sendString[EA_MAX_STRING];
  char replyArray[returnBufferSize];

  // Get the connected status
  getIntegerParam(ADMBAnalyserConnected_, &connected);
  sprintf(sendString, "%s", command);
  pasynOctetSyncIO->flush(portUser_); 

  std::string sstr(sendString);
  if (sstr.find(std::string("{\"cmd\":\"GET\""))){
    DEBUG(0, "Writing: "<<sendString);
  }

  epicsTimeStamp ts;
  epicsTimeGetCurrent(&ts);
  status = pasynOctetSyncIO->writeRead(portUser_ ,
     sendString, strlen(sendString),
     replyArray, returnBufferSize,
     WRITEREAD_TIMEOUT * 16.0,
     &nwrite, &nread, &eomReason );
    replyArray[nread]='\0';
  epicsTimeGetCurrent(&ts);

  if (sstr.find(std::string("{\"cmd\":\"GET\""))){
    DEBUG(0, "Reply: "<<replyArray);
  }

  status = tryWriteReadCommand(*jg, replyArray);
  if (jg->rpnse != OK){
    return asynError;
  }
  return status;
}

asynStatus ADMBAnalyser::tryWriteReadCommand(JsonGenerator &jg, char replyArray[EA_MAX_STRING]) {
  if (jg.parseResponse(replyArray)) {
    DEBUG(0, "ERROR parsing json");
    return asynError;
  }
  if ( (jg.currentReplyIndex() != jg.currentCommandIndex() ) && (jg.currentReplyIndex() != 0) ) {
    DEBUG(0, "ERROR: Received out of order reply. Sent #"<<jg.currentCommandIndex()<<", received #"<<jg.currentReplyIndex());
    doJsonCommand(jg);
    return asynError;
  }
  else if (jg.currentReplyIndex() == jg.currentCommandIndex()) {
    asynStatus status = doJsonCommand(jg);
    if (!status){
      // Check for error response
      std::string err = jg.get_error_string();
      if (err != ""){
        DEBUG(0, "ERROR: " << jg.get_error_string().c_str());
        setStringParam(ADStatusMessage, jg.get_error_string().c_str());
        setIntegerParam(ADStatus, ADStatusError);
        callParamCallbacks();
        return asynError;
      }
    }
    return status;
  }
  return asynError;
}

asynStatus ADMBAnalyser::doJsonCommand(JsonGenerator &jg) {
  asynStatus status = asynSuccess;
  if (jg.cmd == SPECTRUM) {
    DEBUG(2, "Importing spectrum");
    if (jg.spectrum.spectrum_array.size() == 0) {
      DEBUG(2, "Parsed empty array, skipping callback");
    } else {specCallback(jg.spectrum);}      
  }
  else if(jg.cmd == ACTION) {
    switch (jg.act){
      case START: DEBUG(2, "ACTION: START");break;
      case END: DEBUG(2, "ACTION: END");break;
      default: DEBUG(2, "ACTION: UNKNOWN");break;
    }
  }
  else {
    if (jg.rpnse == OK) {
    DEBUG(2, "Importing " << jg.returnVariables.size() << " variables");
    updateParameters();
    }
  }
  // ADMBAnalyserParamsInstatiated_ = true;
  return status;
}

asynStatus ADMBAnalyser::flushData() 
{
  int eomReason;
  size_t nread = 1;
  char replyArray[RETURN_BUFFER_DATA] = {0};
  while (nread != 0){
    pasynOctetSyncIO->read(portDataUser_ ,replyArray, RETURN_BUFFER_DATA, 0, &nread, &eomReason);
    if (nread > 0){
      DEBUG(1, "Data channel flushed " << nread << " bytes");
      epicsThreadSleep(0.01);
    }
  }
  return asynSuccess;
}

asynStatus ADMBAnalyser::flushLiveData() 
{
  int eomReason;
  size_t nread = 1;
  char replyArray[RETURN_BUFFER_DATA] = {0};
  while (nread != 0){
    pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray, RETURN_BUFFER_DATA, 0, &nread, &eomReason);
    if (nread > 0){
      DEBUG(5, "Live image channel flushed " << nread << " bytes");
    }
  }
  return asynSuccess;
}

asynStatus ADMBAnalyser::asynDataWriteRead(int requestedIndex, int *receivedIndex) {
  asynStatus status = asynSuccess;

  int eomReason;
  size_t nread = 0;
  int connected = 0;
  char replyArray[RETURN_BUFFER_DATA] = {0};

  int acquiring = 0;
  int repliedIndex = 0;
  int completedScans = 0;
  int ndArrayCounter = 0;
  int data_msg_length = 0;
  int header_marker = 0;
  int img_width = 0;
  int img_height = 0;
  int data_msg_length_2 = 0;
  int img_width_2 = 0;
  int img_height_2 = 0;
  uint32_t header_bytes = 36; // Number of header bytes per image
  double timeout = 0.0;
  double current_timeout = 0.0;
  double total_timeout = 0.0;
  double acq_time = 0.0;

  //DEBUG(4, "Frame capture ["<<requestedIndex<<"] start time : "<<init_ts);

  // Get the connected status
  getIntegerParam(ADMBAnalyserDataConnected_, &connected);

  // Only proceed if we are connected
  if (connected == 1){

    this->unlock();
    getDoubleParam(ADAcquireTime, &acq_time);
    std::string mode = getEAParam("acqMode")->getStringValue();

    if (mode == "Dither"){
      // Min acq time of 0.5s
      if (acq_time < 0.5){
        acq_time = 0.5;
      }
      int dith_steps = getEAParam("dithSteps")->getIntValue();
      acq_time = acq_time * double(dith_steps);
      DEBUG(1, "Dither acq time : " << acq_time);
    }
    // Allow for a read timeout of several times the frame exposure to account for an
    // acquisition starting.  Also set the minimum to around 1.5s.
    total_timeout = WRITEREAD_TIMEOUT + (3.0 * acq_time);
    current_timeout = 0.0;
    // Set the individual message timeout to 100ms and then loop around until we have
    // read the bytes or the total timeout has been reached
    timeout = 0.1;
    // Set the acquiring flag to 1 (we are currently acquiring)
    acquiring = 1;
    // Read the first 36 btyes of the message
    while (current_timeout < total_timeout && nread < header_bytes && acquiring){
      pasynOctetSyncIO->read(portDataUser_ ,replyArray, header_bytes, timeout, &nread, &eomReason);
      // Check the acquiring flag
      if (nread == 0){
        current_timeout += timeout;
        getIntegerParam(ADAcquire, &acquiring);
      }
      // Record the current time of a scan
      epicsTimeGetCurrent(&scanCurrent_);
      // Work out the difference and record it
      double diff = epicsTimeDiffInSeconds(&scanCurrent_, &scanStart_);
      setDoubleParam(ADMBAnalyserScanTime_, diff);
      diff = epicsTimeDiffInSeconds(&scanCurrent_, &acquireStart_);
      setDoubleParam(ADMBAnalyserAcquireTime_, diff);
    }

    if (nread == header_bytes){

      int *iptr = (int *)replyArray;
      header_marker = ntohl(*iptr);
      DEBUG(4, "First 4 bytes : " << header_marker);
      iptr++;
      repliedIndex = ntohl(*iptr);
      DEBUG(4, "Index : " << repliedIndex);
      if (requestedIndex != repliedIndex){
        if (repliedIndex >= 0 && requestedIndex > 0){
          DEBUG(0, "WARNING: Expected frame index : " << requestedIndex << " but received index : " << repliedIndex);
        }
      }
      iptr++;
      completedScans = ntohl(*iptr);
      DEBUG(4, "ActScans : " << completedScans);
      iptr++;
      img_width = ntohl(*iptr);
      DEBUG(4, "ImageBuff width: " << img_width);
      iptr++;
      img_height = ntohl(*iptr);
      DEBUG(4, "ImageBuff height: " << img_height);
      iptr++;
      data_msg_length = ntohl(*iptr);
      DEBUG(4, "ImageBuff length: " << ntohl(*iptr));

      iptr++;
      img_width_2 = ntohl(*iptr);
      DEBUG(4, "Image32Main width: " << img_width_2);
      iptr++;
      img_height_2 = ntohl(*iptr);
      DEBUG(4, "Image32Main height: " << img_height_2);
      iptr++;
      data_msg_length_2 = ntohl(*iptr);
      DEBUG(4, "Image32Main length: " << data_msg_length_2);

      if (header_marker == 0xF0F0){
        // Now read the rest of the message      
        pasynOctetSyncIO->read(portDataUser_ ,replyArray, data_msg_length, WRITEREAD_TIMEOUT, &nread, &eomReason);
    
        this->lock();
        DEBUG(4, "ImageBuff bytes read: " << nread);

        // We only need to push the frame if it is valid, we do not want to push swept mode
        // frames that are not part of the acquisition
        if (repliedIndex >= 0){
          dataCallback(replyArray, img_width, img_height, 0);
          // Record here that we have pushed out a frame
          getIntegerParam(NDArrayCounter, &ndArrayCounter);
          ndArrayCounter++;
          setIntegerParam(NDArrayCounter, ndArrayCounter);
          // Also record the current completed scans value
          setIntegerParam(ADMBAnalyserCompletedScans_, completedScans);

        }

	this->unlock();
        // Now read the rest of the message      
        pasynOctetSyncIO->read(portDataUser_ ,replyArray, data_msg_length_2, WRITEREAD_TIMEOUT, &nread, &eomReason);
    
        this->lock();
        DEBUG(4, "Image32Main bytes read: " << nread);

        // We only need to push the frame if it is valid, we do not want to push swept mode
        // frames that are not part of the acquisition
        if (repliedIndex >= 0){
          dataCallback(replyArray, img_width_2, img_height_2, 2);
        }

      } else {
        DEBUG(0, "Corruption in data messages, incorrect header marker (should be 0xF0F0): "<<header_marker);
        this->flushData();
        status = asynError;
        this->lock();
      }
    } else {
      this->lock();
      if (!acquiring){
        DEBUG(0, "Acquisition aborted");
      } else {
        DEBUG(0, "Unable to read full image header (32 bytes), only read: " << nread << " bytes");
      }
      status = asynError;
    }
  } else {
    DEBUG(3, "No frame currently available");
    status = asynError;
  }

  *receivedIndex = repliedIndex;
  return status;
}

asynStatus ADMBAnalyser::asynLiveDataRead() {
  asynStatus status = asynSuccess;

  int eomReason;
  size_t nread = 0;
  int connected = 0;
  char replyArray[RETURN_BUFFER_DATA] = {0};

  epicsTimeStamp ts;
  epicsTimeGetCurrent(&ts);
  double init_ts = (ts.secPastEpoch + ts.nsec / 1e9);
  double delta_ts = (ts.secPastEpoch + ts.nsec / 1e9);
  int repliedIndex = 0;
  int data_msg_length = 0;
  int header_marker = 0;
  int img_width = 0;
  int img_height = 0;

  // Get the connected status
  this->lock();
  getIntegerParam(ADMBAnalyserLiveDataConnected_, &connected);
  this->unlock();

  // Only proceed if we are connected
  if (connected == 1){
    DEBUG(3, "Live Frame capture start time : "<<init_ts);

    // Read the first 20 btyes of the message
epicsMutexMustLock(liveMutex_);
    pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray, 20, WRITEREAD_TIMEOUT, &nread, &eomReason);
epicsMutexUnlock(liveMutex_);
    delta_ts = (ts.secPastEpoch + ts.nsec / 1e9) - init_ts;
    DEBUG(2, "Live Data message header read complete after "<<delta_ts*1000.0<<" ms");

    if (nread == 20){
      //Assuming same as data read, but no image index (?)
      int *iptr = (int *)replyArray;
      header_marker = ntohl(*iptr);
      DEBUG(4, "First 4 bytes : " << header_marker);
      iptr++;
      repliedIndex = ntohl(*iptr);
      DEBUG(4, "Index : " << repliedIndex);
      iptr++;
      img_width = ntohl(*iptr);
      DEBUG(4, "Image width : " << img_width);
      iptr++;
      img_height = ntohl(*iptr);
      DEBUG(4, "Image height : " << img_height);
      iptr++;
      data_msg_length = ntohl(*iptr);
      DEBUG(4, "Length : " << ntohl(*iptr));

      if (header_marker == 0xF0F0){
        // Now read the rest of the message      
epicsMutexMustLock(liveMutex_);
        pasynOctetSyncIO->read(portLiveDataUser_ ,replyArray, data_msg_length, 5.0*WRITEREAD_TIMEOUT, &nread, &eomReason);
epicsMutexUnlock(liveMutex_);
    
        epicsTimeGetCurrent(&ts);
        delta_ts = (ts.secPastEpoch + ts.nsec / 1e9) - init_ts;
        DEBUG(4, "Live Data message read complete after "<<delta_ts<<" seconds");
        DEBUG(4, "Live Data message read "<<nread<<" bytes");

        liveDataCallback(replyArray, img_width, img_height);
      } else {
        DEBUG(0, "Corruption in live data messages, incorrect header marker (should be 0xF0F0): "<<header_marker);
        this->lock();
        getIntegerParam(ADMBAnalyserLiveDataConnected_, &connected);
        this->unlock();
        if (connected){
          DEBUG(4, "Flushing live image");
          this->flushLiveData();
        }
        status = asynError;
      }
    } else {
      status = asynError;
    }
  } else {
    DEBUG(0, "No frame available");
    status = asynError;
  }

  return status;
}

asynStatus ADMBAnalyser::getAll() {
  char cmd[EA_MAX_STRING];
  DEBUG(2, "ADMBAnalyser::getAll() has been called")
  asynStatus status = asynSuccess;
  std::vector<std::string> allStr;
  allStr.push_back("*");
  std::string jsonOut(jg->get(allStr));

  sprintf(cmd, jsonOut.c_str() );
  status = asynWriteRead(cmd, EA_MAX_STRING);
  
  callParamCallbacks();
  return status;
}

asynStatus ADMBAnalyser::updateParameters() {
  asynStatus status = asynSuccess;
  bool updateImageSize = false;
  for (std::vector<EAVariable*>::iterator varIt=jg->returnVariables.begin(); varIt<jg->returnVariables.end(); varIt++) {  
    EAVariable *newParam = *varIt;
    int varIndex = getParamIndex(newParam->name);

    if (varIndex != -1) {
    paramMap.at(varIndex) = newParam;
    switch(newParam->getType()) {
    case EAVariable::EATypeDouble :
      setDoubleParam(varIndex, newParam->getDoubleValue());
      break;
    case EAVariable::EATypeInteger :
      setIntegerParam(varIndex, newParam->getIntValue());
      if (newParam->name == "frames"){
        double exp_time = ((double)newParam->getIntValue())/1000.0;
        setDoubleParam(ADAcquireTime, exp_time);
        callParamCallbacks();
      }
      if (newParam->name == "softBinX" ){
        setIntegerParam(ADBinX, newParam->getIntValue());
        updateImageSize = true;
      }
      else if (newParam->name == "softBinY"){
        setIntegerParam(ADBinY, newParam->getIntValue());
        updateImageSize = true;
      }
      else if (newParam->name == "startX"){
        updateImageSize = true;
      }
      else if (newParam->name == "startY"){
        updateImageSize = true;
      }
      else if (newParam->name == "endX"){
        updateImageSize = true;
      }
      else if (newParam->name == "endY"){
        updateImageSize = true;
      }

      break;
    case EAVariable::EATypeString :
      setStringParam(varIndex, newParam->getStringValue());
      break;
    case EAVariable::EATypeEnum :      
      setIntegerParam(varIndex, newParam->getIntValue());
      break;
    default:
      DEBUG(0, "WARNING: param type not recognised ("<<newParam->name<<")");
    }
  }
  else {
    DEBUG(0, "WARNING: param "<<newParam->name<<" not found, cannot import");
  }


  }

  if (updateImageSize) {getImageSize();}
  callParamCallbacks();

  return status;
}


int ADMBAnalyser::getParamIndex(std::string paramName) {
  std::map<int, EAVariable*>::iterator it = paramMap.begin();
  while (it != paramMap.end()){
    if(it->second->name == paramName) {
      return it->first;
    }
    it++;
  }
  DEBUG(0, "ERROR: Param '"<<paramName<<"' not found");
  return -1;
}

void ADMBAnalyser::createEAParams() {
    std::vector<std::string> vec_AcqMode;
    vec_AcqMode.push_back("Fixed");
    vec_AcqMode.push_back("Swept");
    vec_AcqMode.push_back("Dither");
    EAVariable *v_AcqMode = new EAEnum("acqMode", 0, vec_AcqMode);
    createEAParam(AcqMode, *v_AcqMode);
    EAVariable *v_CenterKE = new EADouble("centreKe", 0.0,  -10000.0, 10000.0);
    createEAParam(CentreKE, *v_CenterKE);
    EAVariable *v_DithSteps = new EAInt("dithSteps", 1);
    createEAParam(DithSteps, *v_DithSteps);
    std::vector<std::string> vec_Fitting;
    vec_Fitting.push_back("NONE");
    vec_Fitting.push_back("GAUSSIAN");
    vec_Fitting.push_back("FERMI");
    EAVariable *v_Fitting = new EAEnum("fitting", 0, vec_Fitting);
    createEAParam(Fitting, *v_Fitting);
    EAVariable *v_Frames = new EAInt("frames", 0, 0, 120);
    createEAParam(Frames, *v_Frames);
    EAVariable *v_NoSteps = new EAInt("numSteps", 0, 0, 500);
    createEAParam(NumSteps, *v_NoSteps);
    // EAVariable *v_KEIncrement = new EADouble("keIncrement", 0.0,  0.0, 10.0);
    // createEAParam(KEIncrement, *v_KEIncrement);
    std::vector<std::string> vec_LensMode;
    vec_LensMode.push_back("L4Ang0d6");
    vec_LensMode.push_back("L4Ang0d8");
    vec_LensMode.push_back("L4Ang1d6");
    vec_LensMode.push_back("L4Ang3d9");
    vec_LensMode.push_back("L4Spat5");
    EAVariable *v_LensMode = new EAEnum("lensMode", 0, vec_LensMode);
    createEAParam(LensMode, *v_LensMode);
    EAVariable *v_NameString = new EAString("nameString", "");
    createEAParam(NameString, *v_NameString);
    std::vector<std::string> vec_PassEnergy;
    vec_PassEnergy.push_back("PE001");
    vec_PassEnergy.push_back("PE002");
    vec_PassEnergy.push_back("PE005");
    vec_PassEnergy.push_back("PE010");
    vec_PassEnergy.push_back("PE020");
    vec_PassEnergy.push_back("PE030");
    vec_PassEnergy.push_back("PE050");
    vec_PassEnergy.push_back("PE100");
    vec_PassEnergy.push_back("PE200");
    EAVariable *v_PassEnergy = new EAEnum("passEnergy", 0, vec_PassEnergy);
    createEAParam(PassEnergy, *v_PassEnergy);
    std::vector<std::string> vec_Presentation;
    vec_Presentation.push_back("EDC");
    vec_Presentation.push_back("IMAGE");
    vec_Presentation.push_back("Y Distribution");
    EAVariable *v_Presentation = new EAEnum("presentation", 0, vec_Presentation);
    createEAParam(Presentation, *v_Presentation);
    EAVariable *v_RegName = new EAString("regName", "");
    createEAParam(RegName, *v_RegName);
    EAVariable *v_RegNum = new EAInt("regNum", 0, 0, 10000);
    createEAParam(RegNum, *v_RegNum);
    EAVariable *v_RelativePath = new EAString("relativePath", "");
    createEAParam(RelativePath, *v_RelativePath);
    EAVariable *v_StepSize = new EADouble("stepSize", 0.0,  0.0, 10000.0);
    createEAParam(StepSize, *v_StepSize);    

    EAVariable *v_ActScans = new EAInt("actScans", 0, 0, 10000);
    createEAParam(ActScans, *v_ActScans);
    EAVariable *v_AddFms = new EAInt("addFms", 0, 0, 10000);
    createEAParam(AddFms, *v_AddFms);
    EAVariable *v_DateNum = new EAInt("dateNumber", 0, 0, 1);
    createEAParam(DateNumber, *v_DateNum);
    EAVariable *v_Dbl10 = new EADouble("dbl10", 0.0, 0.0, 10000.0);
    createEAParam(Dbl10, *v_Dbl10);
    EAVariable *v_Comment1 = new EAString("comment1", "<Comment1>");
    createEAParam(Comment1, *v_Comment1);
    EAVariable *v_DeflX = new EADouble("deflX", 0.0, 0.0, 10000.0);
    createEAParam(DeflX, *v_DeflX);
    EAVariable *v_DeflY = new EADouble("deflY", 0.0, 0.0, 10000.0);
    createEAParam(DeflY, *v_DeflY);
    EAVariable *v_EndKE = new EADouble("endKe", 2.0, -10000.0, 10000.0);
    createEAParam(EndKE, *v_EndKE);
    EAVariable *v_FirstEnergy = new EADouble("firstEnergy", 0.0, 0.0, 10000.0);
    createEAParam(FirstEnergy, *v_FirstEnergy);
    EAVariable *v_GeneratedName = new EAString("generatedName", "<GeneratedName>");
    createEAParam(GeneratedName, *v_GeneratedName);
    EAVariable *v_LocDet = new EAInt("locDet", 0, 0, 1);
    createEAParam(LocDet, *v_LocDet);
    EAVariable *v_NumScans = new EAInt("numScans", 0, 0, 10000);
    createEAParam(NumScans, *v_NumScans);
    EAVariable *v_Spin = new EAInt("spin", 0, 0, 1);
    createEAParam(Spin, *v_Spin);
    EAVariable *v_SpinOffset = new EADouble("spinOffs", 0.0, 0.0, 10000.0);
    createEAParam(SpinOffs, *v_SpinOffset);
    EAVariable *v_StartKE = new EADouble("startKe", 0.0, -10000.0, 10000.0);
    createEAParam(StartKE, *v_StartKE);
    EAVariable *v_StartTime = new EAString("startTime", "<StartTime>");
    createEAParam(StartTime, *v_StartTime);
    EAVariable *v_TotSteps = new EAInt("totSteps", 0, 0, 100000);
    createEAParam(TotSteps, *v_TotSteps);
    EAVariable *v_Width = new EADouble("width", 0.0, 0.0, 10000.0);
    createEAParam(Width, *v_Width);

    EAVariable *v_StartX = new EAInt("startX", 0, 0, 5000);
    createEAParam(StartX, *v_StartX);
    EAVariable *v_EndX = new EAInt("endX", 512, 0, 5000);
    createEAParam(EndX, *v_EndX);
    EAVariable *v_StartY = new EAInt("startY", 0, 0, 5000);
    createEAParam(StartY, *v_StartY);
    EAVariable *v_EndY = new EAInt("endY", 512, 0, 5000);
    createEAParam(EndY, *v_EndY);
    EAVariable *v_NumSlices = new EAInt("numSlice", 0, 0, 1000);
    createEAParam(NumSlice, *v_NumSlices);
    EAVariable *v_Discr = new EAInt("discr", 0, 0, 1000);
    createEAParam(Discr, *v_Discr);
    EAVariable *v_AdcMask = new EAInt("adcMask", 0, 0, 1000);
    createEAParam(AdcMask, *v_AdcMask);
    EAVariable *v_AdcOffset = new EAInt("adcOffset", 0, 0, 1000);
    createEAParam(AdcOffset, *v_AdcOffset);
    EAVariable *v_PCntType = new EAInt("pCntType", 0, 0, 1000);
    createEAParam(PCntType, *v_PCntType);
    EAVariable *v_PcMask = new EAInt("pcMask", 0, 0, 1000);
    createEAParam(PcMask, *v_PcMask);
    EAVariable *v_SoftBinX = new EAInt("softBinX", 0, 0, 1000);
    createEAParam(SoftBinX, *v_SoftBinX);
    EAVariable *v_SoftBinY = new EAInt("softBinY", 0, 0, 1000);
    createEAParam(SoftBinY, *v_SoftBinY);

    EAVariable *v_EscaleMult = new EADouble("EScaleMult", 0.0, -10000.0, 10000.0);
    createEAParam(EscaleMult, *v_EscaleMult);
    EAVariable *v_EscaleMax = new EADouble("EScaleMax", 0.0, -10000.0, 10000.0);
    createEAParam(EscaleMax, *v_EscaleMax);
    EAVariable *v_EscaleMin = new EADouble("EScaleMin", 0.0, -10000.0, 10000.0);
    createEAParam(EscaleMin, *v_EscaleMin);
    EAVariable *v_YScaleMult = new EADouble("YScaleMult", 0.0, -10000.0, 10000.0);
    createEAParam(YScaleMult, *v_YScaleMult);
    EAVariable *v_YScaleMax = new EADouble("YScaleMax", 0.0, -10000.0, 10000.0);
    createEAParam(YScaleMax, *v_YScaleMax);
    EAVariable *v_YScaleMin = new EADouble("YScaleMin", 0.0, -10000.0, 10000.0);
    createEAParam(YScaleMin, *v_YScaleMin);
    EAVariable *v_YScaleName = new EAString("YScaleName", "");
    createEAParam(YScaleName, *v_YScaleName);
    EAVariable *v_XScaleMult = new EADouble("XScaleMult", 0.0, -10000.0, 10000.0);
    createEAParam(XScaleMult, *v_XScaleMult);
    EAVariable *v_XScaleMax = new EADouble("XScaleMax", 0.0, -10000.0, 10000.0);
    createEAParam(XScaleMax, *v_XScaleMax);
    EAVariable *v_XScaleMin = new EADouble("XScaleMin", 0.0, -10000.0, 10000.0);
    createEAParam(XScaleMin, *v_XScaleMin);
    EAVariable *v_XScaleName = new EAString("XScaleName", "");
    createEAParam(XScaleName, *v_XScaleName);

    EAVariable *v_OverRange = new EAInt("OverRange", 0, 0, 1);
    createEAParam(OverRange, *v_OverRange);
    EAVariable *v_OverRArr = new EAString("OverRArr", "");
    createEAParam(OverRArr, *v_OverRArr);
    EAVariable *v_PsuMode = new EAString("PsuMode", "");
    createEAParam(PsuMode, *v_PsuMode);

    EAVariable *v_Xtab = new EAInt("xtab", 0, 0, 1);
    createEAParam(Xtab, *v_Xtab);

    EAVariable *v_Progress = new EAInt("Progress", 0, 0, 100);
    createEAParam(Progress, *v_Progress);
}

void ADMBAnalyser::createEAParam(int &index, EAVariable &v) {
  std::string name = v.name;
  std::transform(name.begin(), name.end(),name.begin(), ::toupper);
  switch(v.getType()) {
    case EAVariable::EATypeDouble :
      createParam(name.c_str(),              asynParamFloat64,         &index);
      break;
    case EAVariable::EATypeInteger :
      createParam(name.c_str(),              asynParamInt32,           &index);
      break;
    case EAVariable::EATypeString :
      createParam(name.c_str(),              asynParamOctet,           &index);
      break;
    case EAVariable::EATypeEnum :
      createParam(name.c_str(),              asynParamInt32,           &index);
      break;
    default:
      DEBUG(0, "ERROR: param type not recognised.");
  }
  paramMap.insert( std::make_pair<int, EAVariable*> (index, &v));
  callParamCallbacks();
}

EAVariable* ADMBAnalyser::getEAParam(std::string name) {
  return paramMap[getParamIndex(name)];
}

EAVariable* ADMBAnalyser::getEAParam(int index) {
  return paramMap[index];
}

template <class T1>
int ADMBAnalyser::setEAParam(int index, T1 v) {
  int rv = 1;
  
  std::map<int,EAVariable*>::iterator it = paramMap.find(index);
  if(it != paramMap.end()) {
    DEBUG(1, "Setting EA Param, index = "<<index<<", value = "<<v);
    rv = paramMap[index]->setValue(v);
  }
  else {DEBUG(1, "Param, index "<<index<<" not in parameter map.");}
  return rv;
}

template <class T1>
int ADMBAnalyser::setEAParam(std::string index, T1 v) {
  int rv = 0;
  std::map<int,EAVariable*>::iterator it = paramMap.find(getParamIndex(index));
  if( (it != paramMap.end()) && (getParamIndex(index) != -1) ) {rv = paramMap[getParamIndex(index)]->setValue(v);}
  return rv;
}

void ADMBAnalyser::setShutter(int open) {}

asynStatus ADMBAnalyser::writeInt32(asynUser *pasynUser, epicsInt32 value) {
  int varIndex = pasynUser->reason;
  asynStatus status = asynSuccess;
  int oldValue;
  char cmd[EA_MAX_STRING];
  int adstatus;
  int isAquiring;
  int connected;
  std::string mode;
  DEBUG(2, "WriteInt32 called");
  if (!ADMBAnalyserParamsInstatiated_) {
    if (varIndex == ADMBAnalyserConnect_) {
      DEBUG(0, "Attempting a reconnection...");
      status = makeConnection();
      return status;
    } else {
//      this->disconnect();
      return asynSuccess;
    }
  }
  getIntegerParam(ADAcquire, &isAquiring);

  if ((isAquiring) && (varIndex != ADAcquire) && (varIndex != ADReadStatus) && (varIndex != ADMBAnalyserAbortAfterScan_)) {
    setStringParam(ADStatusMessage, "ERROR: Parameters are read-only during acquisition");
    return asynError;
  }

  // Perform checks on the mode to see if the parameter is allowed to be changed
  mode = getEAParam("acqMode")->getStringValue();
  if (mode == "Fixed"){
    if (varIndex == NumSteps){
      setStringParam(ADStatusMessage, "ERROR: Cannot set NumSteps in fixed mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
    else if (varIndex == DithSteps){
      setStringParam(ADStatusMessage, "ERROR: Cannot set dither steps in fixed mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
  }
  if (mode == "Dither"){
    if (varIndex == NumSteps){
      setStringParam(ADStatusMessage, "ERROR: Cannot set NumSteps in dither mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
  }
  if (mode == "Swept"){
    if (varIndex == DithSteps){
      setStringParam(ADStatusMessage, "ERROR: Cannot set dither steps in swept mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
  }

  getIntegerParam(ADMBAnalyserConnected_, &connected);
  if (!connected){
    if (varIndex != ADMBAnalyserConnect_){
      setStringParam(ADStatusMessage, "Disconnected from the LabVIEW application");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    } else {
      DEBUG(0, "ADMBAnalyserConnect: " << value);
    }
  }


  getIntegerParam(ADStatus, &adstatus);
  getIntegerParam(varIndex, &oldValue);

  bool mappedToAlternateVariable = false;
  int alternateVariableID;
  int alternateVariableValue;

  if (varIndex == NumSteps){
    // This variable results in changes to start and end KE
    // which does not seem very intuitive, so record the values
    // of start and end and reapply them after setting this
    double start_ke = 0.0;
    double step_size = 0.0;
    getDoubleParam(StartKE, &start_ke);
    getDoubleParam(StepSize, &step_size);

    // We need to set the end KE to result in the correct
    // number of steps
    double end_ke = start_ke + (step_size * (double)value);

    std::vector<EAVariable*> v;
    setEAParam(EndKE, end_ke);
    v.clear();
    v.push_back(getEAParam(EndKE));
    std::string jsonOut3(jg->put(v));

    sprintf(cmd, jsonOut3.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

  } else if (varIndex == AcqMode){
    std::vector<EAVariable*> v;

    setEAParam(varIndex, value);
    v.push_back(getEAParam(varIndex));
    std::string jsonOut2(jg->put(v));
    sprintf(cmd, jsonOut2.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

    if (mode != "Swept" && getEAParam("acqMode")->getStringValue() == "Swept"){
      epicsThreadSleep(0.1);

      DEBUG(0, "Mode has been changed to swept mode, setting step size to 0.01");
      // In swept mode set the default step size to 0.01
      setEAParam(StepSize, 0.01);
      v.clear();
      v.push_back(getEAParam(StepSize));
      std::string jsonOut(jg->put(v));
      sprintf(cmd, jsonOut.c_str() );
      status = asynWriteRead(cmd, EA_MAX_STRING);
    }

  } else if (!setEAParam(varIndex, value)) {
    setIntegerParam(varIndex, value);
    if (ADMBAnalyserParamsInstatiated_) {
      std::vector<EAVariable*> v;
      v.push_back(getEAParam(varIndex));
      std::string jsonOut(jg->put(v));

      sprintf(cmd, jsonOut.c_str() );
      status = asynWriteRead(cmd, EA_MAX_STRING);

      if (!status){
        DEBUG(1, "Updating status due to integer type parameter change");
        status = readStatus();
      }
    }
    if (status) {
      setEAParam(varIndex, oldValue);
      setIntegerParam(varIndex, oldValue);
    }
  }
  else if (varIndex == ADReadStatus) {
    status = readStatus();
  }
  else if (varIndex == ADMBAnalyserPauseAcq_) {
    setIntegerParam(varIndex, value);
  }
  else if (varIndex == ADMBAnalyserAbortAfterScan_) {
    setIntegerParam(varIndex, value);
  }
  else if (varIndex == ADMBAnalyserConnect_) {
    DEBUG(0, "Attempting a reconnection to the LabVIEW application...");
    status = makeConnection();
  }
  else if (varIndex == ADMBAnalyserDetectorOff_) {
    status = detectorOff();
  }
  else if (varIndex == ADAcquire) {
    if (value && (adstatus == ADStatusIdle || adstatus == ADStatusError || adstatus == ADStatusAborted)){
      DEBUG(0, "Start acquisition has been initiated");

      // Check for mode = Auto and only then turn on the detector automatically
      int detOffOverride = 0;
      getIntegerParam(ADMBAnalyserDetOffOverride_, &detOffOverride);

      if (detOffOverride == 0){
        // First send out an energy parameter that will reapply the voltages
        mode = getEAParam("acqMode")->getStringValue();
        if (mode == "Fixed" || mode == "Dither"){
          double centre_ke = 0.0;
          getDoubleParam(CentreKE, &centre_ke);
          double delta = centre_ke * 0.0001;
          setEAParam(CentreKE, centre_ke+delta);
          std::vector<EAVariable*> v;
          v.push_back(getEAParam(CentreKE));
          std::string jsonOut(jg->put(v));
          sprintf(cmd, jsonOut.c_str() );
          DEBUG(0, "Sending CentreKE + delta prior to starting to re-apply voltages: " << cmd);
          status = asynWriteRead(cmd, EA_MAX_STRING);

          v.clear();
          setEAParam(CentreKE, centre_ke);
          v.push_back(getEAParam(CentreKE));
          std::string jsonOut2(jg->put(v));
          sprintf(cmd, jsonOut2.c_str() );
          DEBUG(0, "Sending CentreKE prior to starting to re-apply voltages: " << cmd);
          status = asynWriteRead(cmd, EA_MAX_STRING);
        }
        if (mode == "Swept"){
          double start_ke = 0.0;
          getDoubleParam(StartKE, &start_ke);
          double delta = start_ke * 0.0001;
          setEAParam(StartKE, start_ke+delta);
          std::vector<EAVariable*> v;
          v.push_back(getEAParam(StartKE));
          std::string jsonOut(jg->put(v));
          sprintf(cmd, jsonOut.c_str() );
          DEBUG(0, "Sending StartKE + delta prior to starting to re-apply voltages: " << cmd);
          status = asynWriteRead(cmd, EA_MAX_STRING);

          v.clear();
          setEAParam(StartKE, start_ke);
          v.push_back(getEAParam(StartKE));
          std::string jsonOut2(jg->put(v));
          sprintf(cmd, jsonOut2.c_str() );
          DEBUG(0, "Sending StartKE prior to starting to re-apply voltages: " << cmd);
          status = asynWriteRead(cmd, EA_MAX_STRING);
        }
      }

      // Now send an event to wake up the electronAnalyser task.
      DEBUG(0, "Energy set, signalling acquisition loop");
      epicsEventSignal(this->startEventId_);

    }
    

    if (!value && (adstatus != ADStatusIdle)){
      epicsEventTryWait(stopEventId_);
//      if (epicsEventTryWait(stopEventId_)){
//        epicsEventWaitWithTimeout(stopEventId_, 1);
//      }
      DEBUG(0, "Abort has been initiated");
      // Send an immediate detector off
      DEBUG(0, "Aborting - detectorOff called");
      status = detectorOff();
      // Reset the paused state
      setIntegerParam(ADMBAnalyserPauseAcq_, 0);
      // This is an abort so turn on the automatic safety
      DEBUG(0, "Aborting - turn on override and set acquire off");
      setIntegerParam(ADMBAnalyserDetOffOverride_, 0);
      setIntegerParam(ADAcquire, 0);
      callParamCallbacks();
//      epicsEventSignal(this->stopEventId_);
      setIntegerParam(ADStatus, ADStatusAborted);
      // We need to wait here to ensure any acquisition loop has been aborted
      // and the stop has been sent to the LabVIEW application.  This abort
      // can take some time so pause for that duration before returning from
      // this method and calling back into the EPICS records.
      this->unlock();
      epicsEventWaitWithTimeout(stopEventId_, 5);
      this->lock();
//      epicsThreadSleep(0.5);
      DEBUG(0, "Abort has completed");
    }

  }
  else if (varIndex == ADBinX) {
    mappedToAlternateVariable = true;
    alternateVariableID = getParamIndex("softBinX");
    alternateVariableValue = value;
  }
  else if (varIndex == ADBinY) {
    mappedToAlternateVariable = true;
    alternateVariableID = getParamIndex("softBinY");
    alternateVariableValue = value;
  }
  else if (varIndex == ADMinX) {
//    mappedToAlternateVariable = true;
    int size = 0;
    getIntegerParam(ADSizeX, &size);

    alternateVariableID = getParamIndex("startX");
    alternateVariableValue = value;
    setIntegerParam(varIndex, value);
    setIntegerParam(alternateVariableID, alternateVariableValue);
    setEAParam(alternateVariableID, alternateVariableValue);
    std::vector<EAVariable*> v;
    v.push_back(getEAParam(alternateVariableID));
    std::string jsonOut(jg->put(v));
    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

    alternateVariableID = getParamIndex("endX");
    alternateVariableValue = getEAParam("startX")->getIntValue() + size - 1;
    setIntegerParam(alternateVariableID, alternateVariableValue);
    setEAParam(alternateVariableID, alternateVariableValue);
    std::vector<EAVariable*> ve;
    ve.push_back(getEAParam(alternateVariableID));
    std::string jsonOut2(jg->put(ve));
    sprintf(cmd, jsonOut2.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

  }
  else if (varIndex == ADMinY) {
    mappedToAlternateVariable = true;
    alternateVariableID = getParamIndex("startY");
    alternateVariableValue = value;
  }
  else if (varIndex == ADSizeX) {
    mappedToAlternateVariable = true;
    alternateVariableID = getParamIndex("endX");
    alternateVariableValue = getEAParam("startX")->getIntValue() + value - 1;
  }
  else if (varIndex == ADSizeY) {
    mappedToAlternateVariable = true;
    alternateVariableID = getParamIndex("endY");
    alternateVariableValue = getEAParam("startY")->getIntValue() + value - 1;
  }
  else if (varIndex == ADMBAnalyserDetOffOverride_) {
    setIntegerParam(varIndex, value);
    if (value == 1){
      // First send out an energy parameter that will reapply the voltages
      mode = getEAParam("acqMode")->getStringValue();
      if (mode == "Fixed" || mode == "Dither"){
        double centre_ke = 0.0;
        getDoubleParam(CentreKE, &centre_ke);
        double delta = centre_ke * 0.0001;
        setEAParam(CentreKE, centre_ke+delta);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(CentreKE));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str() );
        DEBUG(0, "Sending CentreKE + delta as mode set to override: " << cmd);
        status = asynWriteRead(cmd, EA_MAX_STRING);

        v.clear();
        setEAParam(CentreKE, centre_ke);
        v.push_back(getEAParam(CentreKE));
        std::string jsonOut2(jg->put(v));
        sprintf(cmd, jsonOut2.c_str() );
        DEBUG(0, "Sending CentreKE prior as mode set to override: " << cmd);
        status = asynWriteRead(cmd, EA_MAX_STRING);
      }
      if (mode == "Swept"){
        double start_ke = 0.0;
        getDoubleParam(StartKE, &start_ke);
        double delta = start_ke * 0.0001;
        setEAParam(StartKE, start_ke+delta);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(StartKE));
        std::string jsonOut(jg->put(v));
        sprintf(cmd, jsonOut.c_str() );
        DEBUG(0, "Sending StartKE + delta as mode set to override: " << cmd);
        status = asynWriteRead(cmd, EA_MAX_STRING);

        v.clear();
        setEAParam(StartKE, start_ke);
        v.push_back(getEAParam(StartKE));
        std::string jsonOut2(jg->put(v));
        sprintf(cmd, jsonOut2.c_str() );
        DEBUG(0, "Sending StartKE prior as mode set to override: " << cmd);
        status = asynWriteRead(cmd, EA_MAX_STRING);
      }
    }
  }
  if (mappedToAlternateVariable) {
    setIntegerParam(varIndex, value);
    setIntegerParam(alternateVariableID, alternateVariableValue);
    setEAParam(alternateVariableID, alternateVariableValue);
    std::vector<EAVariable*> v;
    v.push_back(getEAParam(alternateVariableID));
    std::string jsonOut(jg->put(v));
    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

    if (status) {
      setEAParam(alternateVariableID, oldValue);
      setIntegerParam(alternateVariableID, oldValue);
      setIntegerParam(varIndex, oldValue);
    }

  }
  else {
    if (varIndex < FIRST_SIM_DETECTOR_PARAM) status = ADDriver::writeInt32(pasynUser, value);
  }

  if ((varIndex != ADAcquire) && (varIndex != ADReadStatus) && (varIndex != ADMBAnalyserDetectorOff_)) {
    detectorAutoOff();
  }

  //if (varIndex != ADReadStatus){
  //    DEBUG(1, "writeInt32 called for parameter: " << varIndex << " value: " << value);
  //    setStringParam(ADStatusMessage, "");
  //    setIntegerParam(ADStatus, ADStatusIdle);
  //}

  callParamCallbacks();
  DEBUG(2, "WriteInt32 completed");

  return status;
}

asynStatus ADMBAnalyser::writeFloat64(asynUser *pasynUser, epicsFloat64 value)
{
  if (!ADMBAnalyserParamsInstatiated_) {return asynSuccess;}
  int varIndex = pasynUser->reason;
  asynStatus status = asynSuccess;
  double oldValue;
  char cmd[EA_MAX_STRING];
  std::string mode;

  setStringParam(ADStatusMessage, "");
  setIntegerParam(ADStatus, ADStatusIdle);
  getDoubleParam(varIndex, &oldValue);


  DEBUG(1, "writeFloat64 called for parameter: " << varIndex << " value: " << value);
  // Perform checks on the mode to see if the parameter is allowed to be changed
  mode = getEAParam("acqMode")->getStringValue();
  if (mode == "Fixed"){
    if (varIndex == StepSize){
      setStringParam(ADStatusMessage, "ERROR: Cannot set step size in fixed mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
    else if (varIndex == StartKE){
      setStringParam(ADStatusMessage, "ERROR: Cannot set start KE in fixed mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
    else if (varIndex == EndKE){
      setStringParam(ADStatusMessage, "ERROR: Cannot set end KE in fixed mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
  }
  if (mode == "Dither"){
    if (varIndex == StepSize){
      setStringParam(ADStatusMessage, "ERROR: Cannot set step size in dither mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
    else if (varIndex == StartKE){
      setStringParam(ADStatusMessage, "ERROR: Cannot set start KE in dither mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
    else if (varIndex == EndKE){
      setStringParam(ADStatusMessage, "ERROR: Cannot set end KE in dither mode");
      setIntegerParam(ADStatus, ADStatusError);
      return asynError;
    }
  }
//  if (mode == "Swept"){
//    if (varIndex == CentreKE){
//      setStringParam(ADStatusMessage, "ERROR: Cannot set centre KE in swept mode");
//      setIntegerParam(ADStatus, ADStatusError);
//      return asynError;
//    }
//  }

  if (varIndex == ADAcquireTime){
    // Exposure time.
    // Calculate ms exposure
    int msexp = (int)(value * 1000.0);
    setEAParam("frames", msexp);
    std::vector<EAVariable*> v;
    v.push_back(getEAParam("frames"));
    std::string jsonOut(jg->put(v));
    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);     
  }

  if (varIndex == CentreKE && mode == "Swept"){
    // This variable results in changes to start and end KE
    // which does not seem very intuitive, so record the values
    // of start and end and reapply them instead of sending CentreKE
    double start_ke = 0.0;
    double end_ke = 0.0;
    double centre_ke = 0.0;
    getDoubleParam(StartKE, &start_ke);
    getDoubleParam(EndKE, &end_ke);
    getDoubleParam(CentreKE, &centre_ke);

    DEBUG(0, "Setting CentreKE to: "<<value);
    DEBUG(0, "StartKE: "<<start_ke);
    DEBUG(0, "EndKE: "<<end_ke);
    DEBUG(0, "Original CentreKE: "<<centre_ke);

    // Calculate the delta
    double delta = value - centre_ke;
    DEBUG(0, "Calculated delta: "<<delta);
    // Now apply the delta to start and end
    start_ke += delta;
    end_ke += delta;
    DEBUG(0, "New StartKE: "<<start_ke);
    DEBUG(0, "New EndKE: "<<end_ke);

    std::vector<EAVariable*> v;

    setEAParam(StartKE, start_ke);
    v.clear();
    v.push_back(getEAParam(StartKE));
    std::string jsonOut2(jg->put(v));

    sprintf(cmd, jsonOut2.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);
    epicsThreadSleep(0.1);

    setEAParam(EndKE, end_ke);
    v.clear();
    v.push_back(getEAParam(EndKE));
    std::string jsonOut3(jg->put(v));

    sprintf(cmd, jsonOut3.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

    status = readStatus();
  } else if (varIndex == StartKE){
    double start_ke = value;
    double end_ke = 0.0;
    double step_size = 1.0;
    getDoubleParam(EndKE, &end_ke);
    getDoubleParam(StepSize, &step_size);
    double no_of_steps = (end_ke - start_ke) / step_size;

    if (no_of_steps > MAX_NO_OF_STEPS){
      step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;

      // First adjust the number of steps
      this->setMBSValue(StepSize, step_size);
      epicsThreadSleep(0.1);

      // Next re-apply the end KE
      this->setMBSValue(EndKE, end_ke);
      epicsThreadSleep(0.1);
    }
    // Finally set the start KE
    status = this->setMBSValue(StartKE, start_ke);

  } else if (varIndex == EndKE){
    double start_ke = 0.0;
    double end_ke = value;
    double step_size = 1.0;
    getDoubleParam(StartKE, &start_ke);
    getDoubleParam(StepSize, &step_size);
    double no_of_steps = (end_ke - start_ke) / step_size;
    if (no_of_steps > MAX_NO_OF_STEPS){
      step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;

      // First adjust the number of steps
      this->setMBSValue(StepSize, step_size);
      epicsThreadSleep(0.1);

      // Next re-apply the start KE
      this->setMBSValue(StartKE, start_ke);
      epicsThreadSleep(0.1);
    }
    // Finally set the start KE
    status = this->setMBSValue(EndKE, end_ke);

  } else if (varIndex == StepSize){
    // This variable results in changes to start and end KE
    // which does not seem very intuitive, so record the values
    // of start and end and reapply them after setting this
    double start_ke = 0.0;
    double end_ke = 0.0;
    getDoubleParam(StartKE, &start_ke);
    getDoubleParam(EndKE, &end_ke);

    double step_size = value;
    // We need to ensure there will be no more than 2000 steps
    // Check if we need to alter the requested step size
    double no_of_steps = (end_ke - start_ke) / step_size;
    if (no_of_steps > MAX_NO_OF_STEPS){
      step_size = (end_ke - start_ke) / MAX_NO_OF_STEPS;
    }

    setEAParam(varIndex, step_size);

    std::vector<EAVariable*> v;
    v.push_back(getEAParam(varIndex));
    std::string jsonOut(jg->put(v));

    sprintf(cmd, jsonOut.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);
    epicsThreadSleep(0.1);

    setEAParam(StartKE, start_ke);
    v.clear();
    v.push_back(getEAParam(StartKE));
    std::string jsonOut2(jg->put(v));

    sprintf(cmd, jsonOut2.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);
    epicsThreadSleep(0.1);

    setEAParam(EndKE, end_ke);
    v.clear();
    v.push_back(getEAParam(EndKE));
    std::string jsonOut3(jg->put(v));

    sprintf(cmd, jsonOut3.c_str() );
    status = asynWriteRead(cmd, EA_MAX_STRING);

  } else if (!setEAParam(varIndex, value)) {
    setDoubleParam(varIndex, value);

    if (ADMBAnalyserParamsInstatiated_) {
      std::vector<EAVariable*> v;
      v.push_back(getEAParam(varIndex));
      std::string jsonOut(jg->put(v));

      sprintf(cmd, jsonOut.c_str() );
      status = asynWriteRead(cmd, EA_MAX_STRING);
    }
    if (!status){
      DEBUG(1, "Updating status due to double type parameter change");
      status = readStatus();
    }
    if (status) {
      setEAParam(varIndex, oldValue);
      setDoubleParam(varIndex, oldValue);
      status=asynSuccess;}
  }
  else {
    if (varIndex < FIRST_SIM_DETECTOR_PARAM) status = ADDriver::writeFloat64(pasynUser, value);
  }

  if (varIndex == CentreKE){
    // Update the axes scales
    getAll();
    setEnergyScales();
  }

  detectorAutoOff();

  callParamCallbacks();

  return status;
}

asynStatus ADMBAnalyser::writeOctet(asynUser *pasynUser, const char *value, size_t nChars, size_t *nActual) {
  if (!ADMBAnalyserParamsInstatiated_) {return asynSuccess;}
  int varIndex = pasynUser->reason;
  asynStatus status = asynSuccess;
  char cmd[EA_MAX_STRING];

  std::string newValue(value);
  std::string oldValue;
  getStringParam(varIndex, oldValue);

  if (!setEAParam(varIndex, newValue)) {
    status = (asynStatus)setStringParam(varIndex, (char *)value);
    // setStringParam(varIndex, newValue);
    if (ADMBAnalyserParamsInstatiated_) {
      std::vector<EAVariable*> v;
      v.push_back(getEAParam(varIndex));
      std::string jsonOut(jg->put(v));

      sprintf(cmd, jsonOut.c_str() );
      status = asynWriteRead(cmd, EA_MAX_STRING);
    }
    if (status) {setEAParam(varIndex, oldValue);
      setStringParam(varIndex, oldValue);
      status=asynSuccess;}

  }
  else {
    if (varIndex < FIRST_SIM_DETECTOR_PARAM) status = ADDriver::writeOctet(pasynUser, value, nChars, nActual);
  }

  callParamCallbacks();

  return status;
}

asynStatus writeEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements) {
  asynStatus status = asynSuccess;

  return status;
}

asynStatus ADMBAnalyser::setMBSValue(int param, double value)
{
  char cmd[EA_MAX_STRING];

  // First set the Parameter value
  setEAParam(param, value);

  // Now setup the JSON message
  std::vector<EAVariable*> v;
  v.push_back(getEAParam(param));
  std::string jsonOut(jg->put(v));

  // Send the message and return the response
  sprintf(cmd, jsonOut.c_str() );
  return asynWriteRead(cmd, EA_MAX_STRING);
}

asynStatus ADMBAnalyser::readEnum(asynUser *pasynUser, char *strings[], int values[], int severities[], size_t nElements, size_t *nIn)
{
  asynStatus status = asynSuccess;
  int varIndex = pasynUser->reason;
  if (paramMap.count(varIndex) > 0) {
    size_t count = 0;
    EAVariable *v_enum = getEAParam(varIndex);
    std::vector<std::string> allowed_values = v_enum->getAllowedValues();
    for (unsigned index=0;index<allowed_values.size();index++){
      if (strings[index]){
        free(strings[index]);
      }
      strings[index] = epicsStrDup(allowed_values[index].c_str());
      values[index] = index;
      severities[index] = 0;
      count = index+1;
    }
    *nIn = count;
  } else {
    *nIn = 0;
    status = asynError;
  }
  return status;
}




/** Configuration command, called directly or from iocsh */
extern "C" int ADMBAnalyserConfig(const char *portName, const char *driverPort, const char *driverDataPort, const char *driverLiveDataPort, int maxSizeX, int maxSizeY, int dataType,
                                 int maxBuffers, int maxMemory, int priority, int stackSize)
{
    new ADMBAnalyser(portName, driverPort, driverDataPort, driverLiveDataPort, (NDDataType_t)dataType,
                    (maxBuffers < 0) ? 0 : maxBuffers,
                    (maxMemory < 0) ? 0 : maxMemory, 
                    priority, stackSize);
    return(asynSuccess);
}

/** Code for iocsh registration */
static const iocshArg ADMBAnalyserConfigArg0 = {"Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg1 = {"Driver Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg2 = {"Driver Data Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg3 = {"Driver Live Data Port name", iocshArgString};
static const iocshArg ADMBAnalyserConfigArg4 = {"Max X size", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg5 = {"Max Y size", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg6 = {"Data type", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg7 = {"maxBuffers", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg8 = {"maxMemory", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg9 = {"priority", iocshArgInt};
static const iocshArg ADMBAnalyserConfigArg10 = {"stackSize", iocshArgInt};
static const iocshArg * const ADMBAnalyserConfigArgs[] =  {&ADMBAnalyserConfigArg0,
                                                          &ADMBAnalyserConfigArg1,
                                                          &ADMBAnalyserConfigArg2,
                                                          &ADMBAnalyserConfigArg3,
                                                          &ADMBAnalyserConfigArg4,
                                                          &ADMBAnalyserConfigArg5,
                                                          &ADMBAnalyserConfigArg6,
                                                          &ADMBAnalyserConfigArg7,
                                                          &ADMBAnalyserConfigArg8,
                                                          &ADMBAnalyserConfigArg9,
                                                          &ADMBAnalyserConfigArg10};

static const iocshFuncDef configADMBAnalyser = {"ADMBAnalyserConfig", 10, ADMBAnalyserConfigArgs};

static void configADMBAnalyserCallFunc(const iocshArgBuf *args)
{
    ADMBAnalyserConfig(args[0].sval, args[1].sval, args[2].sval, args[3].sval, args[4].ival, args[5].ival, args[6].ival,
                      args[7].ival, args[8].ival, args[9].ival, args[10].ival);
}


static void ADMBAnalyserRegister(void)
{

    iocshRegister(&configADMBAnalyser, configADMBAnalyserCallFunc);
}

extern "C" {
epicsExportRegistrar(ADMBAnalyserRegister);
}



void ADMBAnalyser::pushParams() {
  jg->flushStringList();
  for (std::map<int, EAVariable*>::iterator it = paramMap.begin(); it != paramMap.end(); ++it)  {
    bool isString = false;
    EAVariable::EAValueType_t t = it->second->getType();
    if ((t == EAVariable::EATypeString) || (t == EAVariable::EATypeEnum)) {isString = true;}
    jg->addToStringList(it->second->name, isString);
  }
  DEBUG(1, "Pushed parameters to json generator");
}

std::string ADMBAnalyser::makePutRandoms() {
  int indices[8] = {0,1,2,3,4,5,6,7};
  std::random_shuffle(indices, indices+8);
  std::map<int, EAVariable*>::iterator item = paramMap.begin();
  std::vector<EAVariable*> v;
  for (int i=0;i<4;i++){
    std::advance( item, indices[i] );
    item->second->setRandomValue();
    v.push_back(item->second);
    item = paramMap.begin();
  }
  std::string jsonOut(jg->put(v));
  return jsonOut;
}

std::string ADMBAnalyser::makeGetRandoms() {
  int indices[8] = {0,1,2,3,4,5,6,7};
  std::random_shuffle(indices, indices+8);
  std::map<int, EAVariable*>::iterator item = paramMap.begin();
  std::vector<EAVariable*> v;
  for (int i=0;i<4;i++){
    std::advance( item, indices[i] );
    // item->second->setRandomValue();
    v.push_back(item->second);
    item = paramMap.begin();
  }
  return jg->get(v);
}

void ADMBAnalyser::printParams() {
  DEBUG(0, "Current EA Parameters:");
  DEBUG(0, "Qty: "<<paramMap.size());
  DEBUG(0, "Parameters:");
  for (std::map<int, EAVariable*>::iterator it = paramMap.begin(); it != paramMap.end(); it++)  {
    DEBUG(0, (*it).first<<") "<<it->second->name<<", "<<it->second->getStringValue());
  }
}

asynStatus ADMBAnalyser::startAcquisition() {
  asynStatus status = asynSuccess;
//  epicsTimeStamp ts;

  char cmd[EA_MAX_STRING];
  std::string jsonOut(jg->startAcq(jg->currentCommandIndex()+1));
  sprintf(cmd, jsonOut.c_str() );
  DEBUG(1, "Start Acquisition Command: "<<cmd);

//  printf("SENDING START COMMAND\n");
//  epicsTimeGetCurrent(&ts);
//  epicsTimeShow(&ts, 1);

  status = asynWriteRead(cmd, EA_MAX_STRING);

//  printf("GOT START COMMAND REPLY\n");
//  epicsTimeGetCurrent(&ts);
//  epicsTimeShow(&ts, 1);

  return status;
}

asynStatus ADMBAnalyser::stopAcquisition() {
  asynStatus status = asynSuccess;
  char cmd[EA_MAX_STRING];
  DEBUG(1, "Stopping acquisition...");

  std::string jsonOut(jg->stopAcq(jg->currentCommandIndex()+1));
  sprintf(cmd, jsonOut.c_str() );
  // status = asynWriteRead(cmd, EA_MAX_STRING);

  int numScans = getEAParam("numScans")->getIntValue();
  // epicsEventSignal(this->stopEventId_);
  // setIntegerParam(ADAcquire, 0);
  setIntegerParam(ADStatus, ADStatusIdle);
  setStringParam(ADStatusMessage, "Acquisition stopped, waiting for the acquire command");
  //setIntegerParam(NDArrayCounter, 0);
  //setIntegerParam(ADNumImagesCounter, 0);
  //setEAParam("numSteps", 0);     
  //setIntegerParam(NumSteps, 0);
  setEAParam("actScans", numScans );
  setIntegerParam(ActScans, numScans);
  //setEAParam("Progress", 0);     
  //setIntegerParam(Progress, 0);    
  callParamCallbacks();
  status = asynWriteRead(cmd, EA_MAX_STRING);
  DEBUG(1, "Stop command sent to hardware");
  return status;
}

asynStatus ADMBAnalyser::detectorAutoOff() {
  asynStatus status = asynSuccess;
  int isAcquiring = 0;
  int detOffOverride = 0;

  // Check we are not acquiring
  getIntegerParam(ADAcquire, &isAcquiring);
  if (isAcquiring){
    // Do not send the auto detectorOff during an acquisition
    DEBUG(0, "Auto detectorOff not active during an acquisition");
    return status;
  }
  // Check the flag override flag is not set
  getIntegerParam(ADMBAnalyserDetOffOverride_, &detOffOverride);
  if (detOffOverride){
    // Do not send the auto detectorOff if the override is active
    DEBUG(0, "Auto detectorOff not active due to override");
    return status;
  }

  DEBUG(0, "Auto detectorOff executing");
  status = detectorOff();
  return status;
}

asynStatus ADMBAnalyser::detectorOff() {
  asynStatus status = asynSuccess;

  char cmd[EA_MAX_STRING];
  std::string jsonOut(jg->detectorOff(jg->currentCommandIndex()+1));
  sprintf(cmd, jsonOut.c_str() );
  DEBUG(1, "DetectorOff Command: "<<cmd);

  status = asynWriteRead(cmd, EA_MAX_STRING);
  return status;
}


asynStatus ADMBAnalyser::validateImageSize() {
  int startX = getEAParam("startX")->getIntValue();
  int startY = getEAParam("startY")->getIntValue();
  int endX = getEAParam("endX")->getIntValue();
  int endY = getEAParam("endY")->getIntValue();

  if (startX >= endX) {
    DEBUG(0, "WARNING: startX >= endX - setting to min, max values");
    int minX = getEAParam("startX")->getIntMin();
    int maxX = getEAParam("startX")->getIntMax();

    if (!pushParam( getEAParam("startX") ) ) {
      setEAParam("startX", minX);
      setIntegerParam(StartX, minX);
    }
    else {DEBUG(0, "WARNING: could not set startX to safe value");}

    if (!pushParam( getEAParam("endX") ) ) {
      setEAParam("endX", maxX);
      setIntegerParam(EndX, maxX);
    }
    else {DEBUG(0, "WARNING: could not set endX to safe value");}

  }
  if (startY >= endY) {
    DEBUG(0, "WARNING: startY >= endY - setting to min, max values");
    int minY = getEAParam("startY")->getIntMin();
    int maxY = getEAParam("startY")->getIntMax();

    if (!pushParam( getEAParam("startY") ) ) {
      setEAParam("startY", minY);
      setIntegerParam(StartY, minY);
    }
    else {DEBUG(0, "WARNING: could not set startY to safe value");}

    if (!pushParam( getEAParam("endY") ) ) {
      setEAParam("endY", maxY);
      setIntegerParam(EndY, maxY);
    }
    else {DEBUG(0, "WARNING: could not set endY to safe value");}

  }
  getImageSize();
  callParamCallbacks();
  return asynSuccess;
}

asynStatus ADMBAnalyser::pushParam(EAVariable *ea) {
  char cmd[EA_MAX_STRING];
  std::vector<EAVariable*> v;
  v.push_back(ea);
  std::string jsonOut(jg->put(v));
  sprintf(cmd, jsonOut.c_str() );
  return asynWriteRead(cmd, EA_MAX_STRING);
}

void ADMBAnalyser::debugMsg(std::string msg, int priority) {


}
