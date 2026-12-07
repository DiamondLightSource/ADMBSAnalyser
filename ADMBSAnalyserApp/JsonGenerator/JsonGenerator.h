#ifndef JSON_GENERATOR_H
#define JSON_GENERATOR_H

#include <string>
#include <vector>
// #include <pair>

// #include "error/en.h"
// #include "filereadstream.h"
#include "rapidjson.h"
#include "document.h"
// #include "prettywriter.h" // for stringify JSON
// #include "stringbuffer.h"
#include "schema.h"

#include "../src/EAVariable.h"

#include <map>

enum command {UNKNOWN_CMD, ACTION, GET, PUT, DATA, SPECTRUM};
enum response {UNKNOWN_RSP, OK, BAD};
enum spectrumType {UNKNOWN_SPC, EDC, Y_DISTRIBUTION};
enum actionType {UNKNOWN_ACT, START, END, GET_ACQ_STATS, GET_IMG, DETECTOR_OFF, MONITOR_ON, MONITOR_OFF, LIVE_DATA};

struct EASpectrum {
    std::vector<double> spectrum_array;
    spectrumType type;
    int index;
};

struct ADParams {
    int ADBinX;
    int ADBinY;
    int ADMinX;
    int ADMinY;
    int ADSizeX;
    int ADSizeY;
    int ADMaxSizeX;
    int ADMaxSizeY;
    int NDArraySizeX;
    int NDArraySizeY;
    int ADArraySize;
};


class JsonGenerator {
public:
    JsonGenerator();
    ~JsonGenerator();
    void printJson();
    std::string getJson();
    void parseString(std::string s);
    int parseResponse(std::string s);
    int parseCommand(std::string s);
    void printResponse();
    void printCommand();
    void flushStringList();
    void addToStringList(std::string name, bool isString);
    std::vector< EAVariable* > getReturnVariables();
    std::string ok(std::vector<EAVariable*> modifiedVars);
    std::string ok(std::vector<EAVariable*> modifiedVars, int index);
    std::string ok(std::vector<double> dataArray);
    std::string ok(std::vector<double> dataArray, int index, spectrumType type);
    std::string ok(std::vector<int> dataArray);
    std::string ok(std::vector<int> dataArray, int xBins, int yBins, int index);
    std::string ok(actionType action, int index);
    std::string bad(int err);
    std::string bad(int err, int index);
    std::string bad(actionType action, int index);
    std::string action(std::string value);
    std::string get(std::vector<std::string> values);
    std::string get(std::string valueName);
    std::string get(std::vector< EAVariable* > values);
    std::string getSpectrum(EASpectrum &spec);
    // std::string get_all();
    std::string data(int index);
    // std::string put(std::vector< std::pair< std::string, std::string > > values);
    std::string put(std::vector< EAVariable* > values);
    std::string startAcq(int index);
    std::string stopAcq(int index);
    std::string getAcqStats(int index);
    std::string getImg(int index);
    std::string monitorOn(int index);
    std::string monitorOff(int index);
    std::string detectorOff(int index);
    std::string startLiveData(int index);
    std::string action_response;
    std::vector<std::string> get_response;
    // std::vector< EAVariable* > get_response_ea;
    std::vector<int> data_array;
    int data_response;
    int current_image_index();
    int get_image_msg_length();
    int currentCommandIndex();
    int currentReplyIndex();
    void reset_image_index();
    void UpdateADParamSet();

    bool isFrameAvailable();

    void refresh();

    std::string get_error_string();

    std::vector< std::pair< std::string, std::string > > put_response;
    std::vector< EAVariable* > put_response_ea;
    std::vector< EAVariable* > returnVariables;
    
    command cmd;
    response rpnse;
    actionType act;
    ADParams ADParamSet;
    EASpectrum spectrum;


    // int getValues(std::vector<std::pair<std::string, std::string> >); //values from GET request: <name, value>

private:
    // int i,j;
    int validateJson(std::string s);
    int validateJson(rapidjson::StringBuffer s);
    std::string json;
    rapidjson::Document *document;
    rapidjson::SchemaDocument *schema;
    // rapidjson::SchemaDocument* validateSchema();
    int parse(std::string inputJson);
    int image_index;
    int image_msg_length;
    int command_index;
    int reply_index;
    bool frame_available;
    // std::string getValueAsString(rapidjson::Value v);

    std::string error_string;

    std::string makeActionRequest(std::string value);
    std::string makeGetRequest(std::vector<std::string> values);
    std::string makeGetRequest(std::vector<EAVariable*> values);
    std::string makeDataRequest(int index);
    // std::string makePutRequest(std::vector< std::pair< std::string, std::string > > values);
    std::string makePutRequest(std::vector<EAVariable*> values);
    // std::string makeActionRequest(std::vector<std::string> values);
    // int validateSchema();
    std::map< std::string, bool> EAVarStringList;

    // ImageBuffer *imageBuffer;
    
    std::vector<std::string> log;

protected:

};

#endif
