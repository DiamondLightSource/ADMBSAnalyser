// ADMBDataProcessor.cpp
//
// Data-processing member functions of ADMBAnalyser, grouped in a separate
// translation unit for readability. The class declaration remains in
// ADMBAnalyser.h; no new class is introduced here.
//
// Methods contained:
//   setEnergyScales()    - energy and lens scale setup
//   getSpectra()         - spectral data request
//   substract_images()   - image arithmetic helper (private)
//   reapplyVoltages()    - voltage reapplication helper
//   dataCallback()       - acquired image data callback
//   liveDataCallback()   - live preview data callback
//   specCallback()       - spectrum data callback
//   getImageSize()       - image dimension update
//   validateImageSize()  - image dimension validation

#include <iostream>
#include <algorithm>
#include <vector>
#include <string>
#include <epicsTime.h>
#include <epicsTypes.h>
#include "NDArray.h"
#include "ADMBAnalyser.h"


void ADMBAnalyser::setEnergyScales()
{
    DEBUG(5, "ADMBAnalyser::setEnergyScales() has been called.");

    int numSteps = getEAParam("numSteps")->getIntValue();
    if (numSteps < 1) {
        numSteps = 1;
    }

    DEBUG(1, "Setting up the Analyser energy scale.");
    memset(this->energy_scale, 0, MAX_ENERGY_SCALE);
    double escalemin = getEAParam("EScaleMin")->getDoubleValue();
    double escalemult = getEAParam("EScaleMult")->getDoubleValue();
    double *dptr = this->energy_scale;
    for (int index = 0; index < numSteps; index++) {
        *dptr = escalemin + ((double)index * escalemult);
        dptr++;
    }
    doCallbacksFloat64Array(this->energy_scale, numSteps, ADMBAnalyserEScale_, 0);

    DEBUG(1, "Setting up the Analyser lens scale.");
    memset(this->lens_scale, 0, MAX_LENS_SCALE);
    double lscalemin = getEAParam("XScaleMin")->getDoubleValue();
    double lscalemult = getEAParam("XScaleMult")->getDoubleValue();
    int numSlices = getEAParam("numSlice")->getIntValue();
    dptr = this->lens_scale;
    for (int index = 0; index < numSlices; index++) {
        *dptr = lscalemin + ((double)index * lscalemult);
        dptr++;
    }
    doCallbacksFloat64Array(this->lens_scale, numSlices, ADMBAnalyserLScale_, 0);
}


asynStatus ADMBAnalyser::getSpectra()
{
    DEBUG(5, "ADMBAnalyser::getSpectra() has been called.");

    EASpectrum Spec_EDC;
    Spec_EDC.type = EDC;
    Spec_EDC.index = 0;

    EASpectrum Spec_Y;
    Spec_Y.type = Y_DISTRIBUTION;
    Spec_Y.index = 0;

    int status;
    char cmd[EA_MAX_STRING];

    std::string jsonOut(jg->getSpectrum(Spec_EDC));
    sprintf(cmd, jsonOut.c_str());
    status = asynWriteRead(cmd, RETURN_BUFFER);

    jsonOut = jg->getSpectrum(Spec_Y);
    sprintf(cmd, jsonOut.c_str());
    status |= asynWriteRead(cmd, RETURN_BUFFER);

    return (asynStatus)status;
}


char* ADMBAnalyser::substract_images(const char* image1, const char* image2,
                                     int length, int /*dataSize*/)
/**
 * Get the difference between two image data arrays.
 * Required to overcome Labview Image32Main data being reset for the last scan in fixed mode.
 *
 * @param image1 input data array to substract background from
 * @param image2 input background data array to substract
 * @param length number of elements in the data array
 * @param dataSize size of each element in bytes (unused - always sizeof(epicsInt32))
 *
 * @returns a new data array consisting of the difference between the two input arrays
 */
{
    DEBUG(5, "ADMBAnalyser::substract_images(const char*, const char*, int, int) has been called.");

    char *result = new char[length * sizeof(epicsInt32)];

    const epicsInt32 *p1 = reinterpret_cast<const epicsInt32*>(image1);
    const epicsInt32 *p2 = reinterpret_cast<const epicsInt32*>(image2);
    epicsInt32       *pr = reinterpret_cast<epicsInt32*>(result);
    for (int i = 0; i < length; ++i)
        pr[i] = p1[i] - p2[i];

    return result;
}


asynStatus ADMBAnalyser::reapplyVoltages(const char* contextMsg)
/**
 * Send an energy parameter (delta KE) to LabVIEW to reapply detector voltages.
 *
 * For Fixed/Dither mode: sends CentreKE + small delta, then CentreKE.
 * For Swept mode:        sends StartKE  + small delta, then StartKE.
 *
 * @param contextMsg debug message prefix describing the call context
 * @returns asynStatus from the WriteRead commands
 */
{
    int status = asynSuccess;
    std::string mode = getEAParam("acqMode")->getStringValue();

    if (mode == "Fixed" || mode == "Dither") {
        double centre_ke = 0.0;
        getDoubleParam(CentreKE, &centre_ke);
        double delta = centre_ke * 0.0001;

        setEAParam(CentreKE, centre_ke + delta);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(CentreKE));
        std::string jsonOut(jg->put(v));
        DEBUG(0, "Sending CentreKE + delta " << contextMsg << ": " << jsonOut);
        status = asynWriteRead(jsonOut.c_str(), EA_MAX_STRING);

        v.clear();
        setEAParam(CentreKE, centre_ke);
        v.push_back(getEAParam(CentreKE));
        std::string jsonOut2(jg->put(v));
        DEBUG(0, "Sending CentreKE " << contextMsg << ": " << jsonOut2);
        status |= asynWriteRead(jsonOut2.c_str(), EA_MAX_STRING);
    }
    else if (mode == "Swept") {
        double start_ke = 0.0;
        getDoubleParam(StartKE, &start_ke);
        double delta = start_ke * 0.0001;

        setEAParam(StartKE, start_ke + delta);
        std::vector<EAVariable*> v;
        v.push_back(getEAParam(StartKE));
        std::string jsonOut(jg->put(v));
        DEBUG(0, "Sending StartKE + delta " << contextMsg << ": " << jsonOut);
        status = asynWriteRead(jsonOut.c_str(), EA_MAX_STRING);

        v.clear();
        setEAParam(StartKE, start_ke);
        v.push_back(getEAParam(StartKE));
        std::string jsonOut2(jg->put(v));
        DEBUG(0, "Sending StartKE " << contextMsg << ": " << jsonOut2);
        status |= asynWriteRead(jsonOut2.c_str(), EA_MAX_STRING);
    }

    if (!status)
        detectorIsOn_ = true;  // reapplyVoltages brings detector voltages back up

    return (asynStatus)status;
}


asynStatus ADMBAnalyser::dataCallback(char *pDataIn, int width, int height, int index)
{
    DEBUG(3, "ADMBAnalyser::dataCallback(char*, int, int, int) has been called.");

    DEBUG(1, "Image Data Callback...");
    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 2;
    size_t dims[ndims];
    int arrayCallbacks;
    int arrayCounter;
    int dataSize = sizeof(epicsInt32);
    epicsTimeStamp timeStamp;

    dims[0] = width;
    dims[1] = height;
    DEBUG(4, "Callback array dimensions: " << dims[0] << "," << dims[1]);

    // Validate dimensions before attempting to allocate and process image data
    if (width <= 0 || height <= 0) {
        DEBUG(1, "ERROR: Invalid image dimensions - width=" << width << ", height=" << height 
                 << ". Skipping frame processing to prevent allocation errors.");
        return asynError;
    }

    epicsTimeGetCurrent(&timeStamp);
    getIntegerParam(NDArrayCounter, &arrayCounter);
    DEBUG(4, "Array counter value before data callback:" << arrayCounter);

    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*dataSize, NULL);

    // Flip image vertically directly into pImage->pData
    char *dest = static_cast<char*>(pImage->pData);
    for (int i = 0; i < height; i++) {
        std::copy(&pDataIn[i*width*dataSize],
                  &pDataIn[(i+1)*width*dataSize],
                  &dest[((height - 1 - i) * width) * dataSize]);
    }

    // Temporary fix: Image32Main is reset to 0 for the last fixed-mode scan (Labview design)
    if ((last_scan_) && (t_Image == t_ImageBuff)) {
        DEBUG(3, "Calculating Image32Main data for the last acquisition scan.");

        int length = width * height;
        char *pImageDelta = substract_images((char*)(pImage->pData),
                                             (char*)(this->pArrays[2]->pData),
                                             length, dataSize);
        DEBUG(4, "Overwriting last Image32Main data with corrected value.");
        memcpy(this->pArrays[2]->pData, pImageDelta, dims[0]*dims[1]*dataSize);
        delete[] pImageDelta;

        getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
        if (arrayCallbacks) {
            DEBUG(4, "NDArray callback for the corrected Image32Main data.");
            unlock();
            doCallbacksGenericPointer(this->pArrays[2], NDArrayData, 2);
            lock();
        }
    }

    pImage->dataType = NDInt32;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->dims[1].size = dims[1];
    pImage->dims[1].offset = 0;
    pImage->dims[1].binning = 1;
    pImage->uniqueId = arrayCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    this->getAttributes(pImage->pAttributeList);

    if (!((last_scan_) && (t_Image == t_ImageMain32))) {
        DEBUG(4, "NDArray data callback.");
        getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
        if (arrayCallbacks) {
            unlock();
            doCallbacksGenericPointer(pImage, NDArrayData, index);
            lock();
        }
    } else {
        DEBUG(4, "Labview bug -- Received data will be null.");
        DEBUG(4, "Don't push it to callbacks, just save generic image info to pArrays");
    }

    if (this->pArrays[index]) this->pArrays[index]->release();
    this->pArrays[index] = pImage;

    callParamCallbacks();

    if ((last_scan_) && (t_Image == t_ImageBuff)) {
        if (debug_level >= 4) {
            NDArrayInfo_t arrayInfo;
            this->pArrays[index]->getInfo(&arrayInfo);
            DEBUG(4, "Old image buffer data:");
            DEBUG(4, "\tlength=" << arrayInfo.nElements << ", nbytes=" << arrayInfo.totalBytes
                      << ", size=" << arrayInfo.xSize << "x" << arrayInfo.ySize);
            this->pArrays[2]->getInfo(&arrayInfo);
            DEBUG(4, "New Image32Main data:");
            DEBUG(4, "\tlength=" << arrayInfo.nElements << ", nbytes=" << arrayInfo.totalBytes
                      << ", size=" << arrayInfo.xSize << "x" << arrayInfo.ySize);
        }
    }

    return status;
}


asynStatus ADMBAnalyser::liveDataCallback(char *pDataIn, int width, int height, int index)
{
    DEBUG(3, "ADMBAnalyser::liveDataCallback(char*, int, int, int) has been called.");

    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 2;
    size_t dims[ndims];
    int arrayCallbacks;
    int imageCounter = 0;
    int dataSize = sizeof(epicsInt32);
    epicsTimeStamp timeStamp;

    this->lock();

    dims[0] = width;
    dims[1] = height;

    // Validate dimensions before attempting to allocate and process image data
    if (width <= 0 || height <= 0) {
        DEBUG(1, "ERROR: Invalid image dimensions in liveDataCallback - width=" << width 
                 << ", height=" << height << ". Skipping frame processing to prevent allocation errors.");
        this->unlock();
        return asynError;
    }

    epicsTimeGetCurrent(&timeStamp);

    pImage = this->pNDArrayPool->alloc(ndims, dims, NDInt32, dims[0]*dims[1]*dataSize, NULL);

    // Flip image vertically directly into pImage->pData
    char *dest = static_cast<char*>(pImage->pData);
    for (int i = 0; i < height; i++) {
        std::copy(&pDataIn[i*width*dataSize],
                  &pDataIn[(i+1)*width*dataSize],
                  &dest[((height - 1 - i) * width) * dataSize]);
    }

    pImage->dataType = NDInt32;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->dims[1].size = dims[1];
    pImage->dims[1].offset = 0;
    pImage->dims[1].binning = 1;
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    this->getAttributes(pImage->pAttributeList);

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        DEBUG(4, "NDArray live data callback.");
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, index);
        lock();
    }

    if (this->pArrays[index]) this->pArrays[index]->release();
    this->pArrays[index] = pImage;

    callParamCallbacks();

    this->unlock();

    return status;
}


asynStatus ADMBAnalyser::getImageSize()
/**
 * Update the Json generator and areaDetector parameters with the current image size values.
 * Image sizes cannot be modified in EPICS; values must be changed through Labview A1Soft.
 */
{
    DEBUG(6, "ADMBAnalyser::getImageSize() has been called.");
    DEBUG(6, "Updating image dimensions...");

    int xStart = getEAParam("startX")->getIntValue();
    int xEnd   = getEAParam("endX")->getIntValue();
    int yStart = getEAParam("startY")->getIntValue();
    int yEnd   = getEAParam("endY")->getIntValue();
    int xBin   = getEAParam("softBinX")->getIntValue();
    int yBin   = getEAParam("softBinY")->getIntValue();
    int xWidth = xEnd - xStart + 1;
    int yWidth = yEnd - yStart + 1;

    if (xBin == 0) { xBin = 1; }
    if (yBin == 0) { yBin = 1; }

    jg->ADParamSet.ADMinX  = xStart;
    jg->ADParamSet.ADMinY  = yStart;
    jg->ADParamSet.ADSizeX = xWidth;
    jg->ADParamSet.ADSizeY = yWidth;
    jg->ADParamSet.ADBinX  = xBin;
    jg->ADParamSet.ADBinY  = yBin;

    int xMax = getEAParam("endX")->getIntMax();
    jg->ADParamSet.ADMaxSizeX = (xMax == 0) ? getEAParam("endX")->getIntValue() : xMax;
    int yMax = getEAParam("endY")->getIntMax();
    jg->ADParamSet.ADMaxSizeY = (yMax == 0) ? getEAParam("endY")->getIntValue() : yMax;

    jg->ADParamSet.NDArraySizeX = xWidth;
    jg->ADParamSet.NDArraySizeY = yWidth;

    setIntegerParam(ADMinX,       jg->ADParamSet.ADMinX);
    setIntegerParam(ADMinY,       jg->ADParamSet.ADMinY);
    setIntegerParam(ADBinX,       jg->ADParamSet.ADBinX);
    setIntegerParam(ADBinY,       jg->ADParamSet.ADBinY);
    setIntegerParam(ADSizeX,      jg->ADParamSet.ADSizeX);
    setIntegerParam(ADSizeY,      jg->ADParamSet.ADSizeY);
    setIntegerParam(ADMaxSizeX,   jg->ADParamSet.ADMaxSizeX);
    setIntegerParam(ADMaxSizeY,   jg->ADParamSet.ADMaxSizeY);
    setIntegerParam(NDArraySizeX, jg->ADParamSet.NDArraySizeX);
    setIntegerParam(NDArraySizeY, jg->ADParamSet.NDArraySizeY);
    setIntegerParam(NDArraySize,  jg->ADParamSet.ADMaxSizeX
                                  * jg->ADParamSet.ADMaxSizeY
                                  * (int)sizeof(epicsInt32));
    callParamCallbacks();

    int mx, my;
    getIntegerParam(ADMaxSizeX, &mx);
    getIntegerParam(ADMaxSizeY, &my);

    DEBUG(6, "Read startX: " << xStart);
    DEBUG(6, "Read endX: "   << xEnd);
    DEBUG(6, "Read startY: " << yStart);
    DEBUG(6, "Read endY: "   << yEnd);
    DEBUG(6, "Read softBinX: " << xBin);
    DEBUG(6, "Read softBinY: " << yBin);
    DEBUG(6, "Read xWidth: "   << xWidth);
    DEBUG(6, "Read yWidth: "   << yWidth);
    DEBUG(6, "Read maxX: " << mx);
    DEBUG(6, "Read maxY: " << my);

    return asynSuccess;
}


asynStatus ADMBAnalyser::specCallback(EASpectrum spec)
{
    DEBUG(3, "ADMBAnalyser::specCallback(EASpectrum) has been called.");
    DEBUG(1, "Spectrum callback...");

    asynStatus status = asynSuccess;
    NDArray *pImage;
    int ndims = 1;
    size_t dims[ndims];
    int arrayCallbacks;
    int imageCounter;
    epicsTimeStamp timeStamp;

    epicsTimeGetCurrent(&timeStamp);
    getIntegerParam(NDArrayCounter, &imageCounter);

    const std::vector<double> spectrum_array = spec.spectrum_array;
    dims[0] = spectrum_array.size();

    pImage = this->pNDArrayPool->alloc(ndims, dims, NDFloat64,
                                       dims[0]*sizeof(epicsFloat64), NULL);
    memcpy(pImage->pData, &(*spectrum_array.begin()), dims[0]*sizeof(epicsFloat64));

    pImage->dataType = NDFloat64;
    pImage->ndims = ndims;
    pImage->dims[0].size = dims[0];
    pImage->dims[0].offset = 0;
    pImage->dims[0].binning = 1;
    pImage->uniqueId = imageCounter;
    pImage->timeStamp = timeStamp.secPastEpoch + timeStamp.nsec / 1e9;

    this->getAttributes(pImage->pAttributeList);

    int i = 1;
    if      (spec.type == EDC)            { i = 1; }
    else if (spec.type == Y_DISTRIBUTION) { i = 2; }

    getIntegerParam(NDArrayCallbacks, &arrayCallbacks);
    if (arrayCallbacks) {
        DEBUG(4, "NDArray spectrum data callback.");
        unlock();
        doCallbacksGenericPointer(pImage, NDArrayData, i);
        lock();
    }

    if (this->pArrays[i]) this->pArrays[i]->release();
    this->pArrays[i] = pImage;

    callParamCallbacks();

    return status;
}


asynStatus ADMBAnalyser::validateImageSize()
{
    DEBUG(5, "ADMBAnalyser::validateImageSize() has been called.");

    int startX = getEAParam("startX")->getIntValue();
    int startY = getEAParam("startY")->getIntValue();
    int endX   = getEAParam("endX")->getIntValue();
    int endY   = getEAParam("endY")->getIntValue();

    if (startX >= endX) {
        DEBUG(0, "WARNING: startX >= endX - setting to min, max values");

        int minX = getEAParam("startX")->getIntMin();
        if (!pushParam(getEAParam("startX"))) {
            setEAParam("startX", minX);
            setIntegerParam(StartX, minX);
        } else {
            DEBUG(0, "WARNING: could not set startX to safe value");
        }

        int maxX = getEAParam("startX")->getIntMax();
        if (!pushParam(getEAParam("endX"))) {
            setEAParam("endX", maxX);
            setIntegerParam(EndX, maxX);
        } else {
            DEBUG(0, "WARNING: could not set endX to safe value");
        }
    }

    if (startY >= endY) {
        DEBUG(0, "WARNING: startY >= endY - setting to min, max values");

        int minY = getEAParam("startY")->getIntMin();
        if (!pushParam(getEAParam("startY"))) {
            setEAParam("startY", minY);
            setIntegerParam(StartY, minY);
        } else {
            DEBUG(0, "WARNING: could not set startY to safe value");
        }

        int maxY = getEAParam("startY")->getIntMax();
        if (!pushParam(getEAParam("endY"))) {
            setEAParam("endY", maxY);
            setIntegerParam(EndY, maxY);
        } else {
            DEBUG(0, "WARNING: could not set endY to safe value");
        }
    }

    getImageSize();
    callParamCallbacks();

    return asynSuccess;
}
