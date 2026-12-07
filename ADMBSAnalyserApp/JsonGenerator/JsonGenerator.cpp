#include "JsonGenerator.h"
#include <unistd.h> 
#include <stdio.h> 
#include <sys/socket.h> 
#include <stdlib.h> 
#include <netinet/in.h> 
#include <string.h> 
#include <typeinfo>
#include <utility>
#include <sstream> 
#include <iostream>

#include "error/en.h"
#include "filereadstream.h"
#include "schema.h"
#include "stringbuffer.h"
#include "prettywriter.h"
#include "document.h"
#include "writer.h"

#include "../src/EAVariable.h"

#define DEBUG false

// #define SCHEMA_DEF "../../detApp/JsonGenerator/schema/schema_def" //definition document
// #define JSON_SCHEMA_BUFFER 4096


// ImageBuffer::ImageBuffer() {
//     width = 0;
//     height = 0;
// }

// ImageBuffer::~ImageBuffer() {}



// int ImageBuffer::addToBuffer(int index, int width, int height, std::vector<int> &buff) {


//     return 0;
// }



JsonGenerator::JsonGenerator() {
    document = new rapidjson::Document();
    // imageBuffer = new ImageBuffer;
    frame_available = false;
    image_index = 0;
    image_msg_length = 0;
    command_index = 0;
    reply_index = 0;
    // ADParamSet.
    ADParamSet.ADMaxSizeX = 0;
    ADParamSet.ADMaxSizeY = 0;
    ADParamSet.ADSizeX = 0;
    ADParamSet.ADMinX = 0;
    ADParamSet.ADMinY = 0;
    ADParamSet.ADSizeY = 0;
    ADParamSet.ADBinX = 1;
    ADParamSet.ADBinY = 1;
}

int JsonGenerator::parse(std::string inputJson){
    if ( document->Parse(inputJson.c_str() ).HasParseError()) {
        std::cout<<"Error Parsing ("<<document->Parse(inputJson.c_str() ).GetParseError()<<"). Input="<<inputJson<<"|-END-|"<<std::endl;
        return 1;
    }
    return 0;
}


int JsonGenerator::validateJson(std::string inputJson) {
    if ( document->Parse(inputJson.c_str() ).HasParseError()) {
        std::cout<<"Error Parsing. Input="<<inputJson<<std::endl;
        return 1;
    }
    rapidjson::SchemaValidator validator(*schema);
    return 0;
}

int JsonGenerator::validateJson(rapidjson::StringBuffer inputJson) {
    std::string s(inputJson.GetString());
    return validateJson(s);
}

JsonGenerator::~JsonGenerator() {
    delete document;
    // delete imageBuffer;
}

void JsonGenerator::printJson() {
    rapidjson::StringBuffer sb;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(sb);
    document->Accept(writer);
    std::string str = sb.GetString();
    printf("%s\n", str.c_str());
}

void JsonGenerator::parseString(std::string s) {
    validateJson(s);
}

std::string JsonGenerator::get_error_string(){
    return error_string;
}

int JsonGenerator::parseResponse(std::string s) {
    std::vector<int>().swap(data_array);
    std::vector<double>().swap(spectrum.spectrum_array);
    bool isImage = false;
    bool isSpectrum = false;
    reply_index = 0;
    cmd = UNKNOWN_CMD;
    rpnse = UNKNOWN_RSP;
    frame_available = false;

    returnVariables.clear();
    if (!parse(s)){
        // if (DEBUG) {std::cout << "response: "<<s<<std::endl;}
        if ((*document)["id"].IsInt()) {reply_index = (*document)["id"].GetInt();}
        else if ((*document)["id"].IsString()) {reply_index = std::atoi((*document)["id"].GetString());}        
        
        std::string det_response = (*document)["response"].GetString();
        if (det_response == "OK"){
            rpnse = OK;           
            error_string = "";
        } else if (det_response == "ERROR") {
            rpnse = BAD;
            int error_id = 0;
            std::string error_msg((*document)["Error"].GetString());
            if ((*document)["id"].IsInt()) {
                error_id = (*document)["id"].GetInt();
            } else if ((*document)["id"].IsString()) {
                error_id = std::atoi((*document)["id"].GetString());
            }
            // std::string error_id = (*document)["id"].GetString();
            std::cout<<"Received ERROR ("<<error_id<<"): "<<error_msg<<std::endl;
            std::stringstream ss;
            ss << "ERROR ("<<error_id<<"): " << error_msg;
            error_string = ss.str();
            reply_index = error_id;
            if ((*document).HasMember("values")) { //Error, but returning updated values

            }
        }  

        if ((*document).HasMember("msgLength")) {
            cmd = DATA;
            const rapidjson::Value& vIndex = (*document)["index"];
            if (vIndex.IsInt()) {image_index = vIndex.GetInt();}
            else if (vIndex.IsString()) {image_index = std::atoi(vIndex.GetString());}                
            std::cout<<"Read image index = "<<image_index<<std::endl;
            const rapidjson::Value& vMsgLen = (*document)["msgLength"];
            if (vMsgLen.IsInt()) {image_msg_length = vMsgLen.GetInt();}
            else if (vMsgLen.IsString()) {image_msg_length = std::atoi(vMsgLen.GetString());}                
            std::cout<<"Read image message length = "<<image_msg_length<<std::endl;
            frame_available = true;
            // ADParamSet.ADMaxSizeX = (*document)["width"].GetInt();
            // ADParamSet.ADMaxSizeY = (*document)["height"].GetInt();
        }

        // std::cout<<__LINE__<<std::endl;
        if ((*document).HasMember("Value")) {
            cmd = ACTION;
            // std::cout<<__LINE__<<std::endl;
            const rapidjson::Value& cmd_value = (*document)["Value"];
            // std::cout<<__LINE__<<std::endl;
            std::string act_value_string = cmd_value.GetString();
            if (act_value_string == "START") {act = START;return 0;}
            else if (act_value_string == "STOP") {act = END;return 0;}
            else if (act_value_string == "GET_ACQ_STATS") {act = GET_ACQ_STATS;return 0;}
            else if (act_value_string == "GET_IMAGE") {act = GET_IMG;return 0;}
            else if (act_value_string == "MONITOR_ON") {act = MONITOR_ON;return 0;}
            else if (act_value_string == "MONITOR_OFF") {act = MONITOR_OFF;return 0;}
            else if (act_value_string == "DETECTOR_OFF") {act = DETECTOR_OFF;return 0;}
            else if (act_value_string == "STARTLD") {act = LIVE_DATA;return 0;}
            else {std::cout<<"ERROR: Received unknown command response: "<<act_value_string<<std::endl;return 1;}
        }

        if ((*document).HasMember("values")) {
            rpnse = OK;
            const rapidjson::Value& a = (*document)["values"];
            if (!a.IsArray()) { 

                if (a.IsString()) {
                    std::string act_value_string = a.GetString();
                    if (act_value_string == "START") {act = START;return 0;}
                    else if (act_value_string == "STOP") {act = END;return 0;}
                    else if (act_value_string == "GET_ACQ_STATS") {act = GET_ACQ_STATS;return 0;}
                    else if (act_value_string == "GET_IMAGE") {act = GET_IMG;return 0;}
                    else if (act_value_string == "STARTLD") {act = LIVE_DATA;return 0;}
                    else if (act_value_string == "NYA") {
                        cmd = DATA;
                        frame_available=false;
                        std::cout<<"Frame not yet available"<<std::endl;return 0;
                    }
                    else {std::cout<<"ERROR: Received unknown command response: "<<act_value_string<<std::endl;return 1;}
                }

                std::cout << "ERROR: did not understand values returned, aborting."<<std::endl;return 1;
            // std::cout<<__LINE__<<std::endl;
            // const rapidjson::Value& cmd_value = (*document)["Value"];
            // std::cout<<__LINE__<<std::endl;
            // if (!cmd_value.IsString()){std::cout << "ERROR: values not returned in array, aborting."<<std::endl;return 1;}
            // else {
            //     std::cout<<__LINE__<<std::endl;
            //     std::string act_value_string = cmd_value.GetString();
            //     if (act_value_string == "START") {act = START;return 0;}
            //     else if (act_value_string == "STOP") {act = END;return 0;}
            //     else {std::cout<<"ERROR: Received unknown command response: "<<act_value_string<<std::endl;return 1;}
            // }
            }

            for (rapidjson::Value::ConstValueIterator itr = a.Begin(); itr != a.End(); ++itr) {                
                std::string valueType, valueName;
                if (itr->IsInt()) {
                    cmd = DATA;
                    data_array.push_back(itr->GetInt());
                    isImage = true;                    
                }
                else if (itr->IsDouble()) {
                    cmd = SPECTRUM;
                    spectrum.spectrum_array.push_back(itr->GetDouble());
                    isSpectrum = true;
                }
                else if (itr->IsArray()) {
                    std::cout << "ERROR: values returned as array of array [[ ]], aborting."<<std::endl;
                    return 1;
                }
                else {
                    cmd = GET; //Or PUT... same thing to driver
                    for (rapidjson::Value::ConstMemberIterator itr2 = itr->MemberBegin();
                        itr2 != itr->MemberEnd(); ++itr2)    {
                        std::string s = itr2->name.GetString();
                        if (s == std::string("type")) {valueType = itr2->value.GetString();}   
                        if (s == std::string("name")) {valueName = itr2->value.GetString();}                                                                
                    }                
                    if (valueType == "Int") {
                        int v_value, v_min, v_max;
                        v_value = 0;
                        v_min = 0;
                        v_max = 0;
                        for (rapidjson::Value::ConstMemberIterator itr2 = itr->MemberBegin(); itr2 != itr->MemberEnd(); ++itr2)    {
                            if (itr2->name.GetString() == std::string("value")) {
                                if      (itr2->value.IsInt()) {v_value = itr2->value.GetInt();}
                                else if (itr2->value.IsString()) {v_value = std::atoi(itr2->value.GetString());}
                            }
                            if (itr2->name.GetString() == std::string("limits")){
                                const rapidjson::Value& limits = itr2->value;
                                v_min = limits[0].GetInt();
                                v_max = limits[1].GetInt();
                            }
                        }
                        EAInt *ea_i = new EAInt(valueName, v_value, v_min, v_max);
                        returnVariables.push_back(ea_i);
                    }
                    else if (valueType == "Double") {
                        double v_value, v_min, v_max;
                        v_value = 0.0;
                        v_min = 0.0;
                        v_max = 0.0;
                        for (rapidjson::Value::ConstMemberIterator itr2 = itr->MemberBegin(); itr2 != itr->MemberEnd(); ++itr2)    {
                            if (itr2->name.GetString() == std::string("value")) {
                                if      (itr2->value.IsDouble()) {v_value = itr2->value.GetDouble();}
                                else if (itr2->value.IsString()) {v_value = std::atof(itr2->value.GetString());}
                            }

                            if (itr2->name.GetString() == std::string("limits")){
                                const rapidjson::Value& limits = itr2->value;
                                v_min = limits[0].GetDouble();
                                v_max = limits[1].GetDouble();
                            }
                        }
                        EADouble *ea_d = new EADouble(valueName, v_value, v_min, v_max);
                        returnVariables.push_back(ea_d);
                    }
                    else if (valueType == "Enum") {
                        int v_value = 0;
                        std::string v_str_value;
                        std::vector<std::string> v_allowedValues;
                        for (rapidjson::Value::ConstMemberIterator itr2 = itr->MemberBegin(); itr2 != itr->MemberEnd(); ++itr2)    
                        {
                            if (itr2->name.GetString() == std::string("value")) {v_str_value = itr2->value.GetString();}
                            if (itr2->name.GetString() == std::string("allowed values")) {
                                for (rapidjson::Value::ConstValueIterator itr3 = itr2->value.Begin(); itr3 != itr2->value.End(); ++itr3) {
                                    v_allowedValues.push_back(itr3->GetString());
                                }
                            }                                                     
                        }
                        for (unsigned i=0;i<v_allowedValues.size();i++){
                            if (v_allowedValues.at(i) == v_str_value) {v_value = i;break;}
                        }             
                        EAEnum *ea_e = new EAEnum(valueName, v_value, v_allowedValues);
                        returnVariables.push_back(ea_e);  
                    }
                    else if (valueType == "String") {
                        std::string v_value;
                        for (rapidjson::Value::ConstMemberIterator itr2 = itr->MemberBegin(); itr2 != itr->MemberEnd(); ++itr2)    {
                            if (itr2->name.GetString() == std::string("value")) {v_value = itr2->value.GetString();}
                        }
                        EAString *ea_s = new EAString(valueName, v_value);
                        returnVariables.push_back(ea_s);
                    }                 
                }
            }
            if (isImage) {
                image_index = (*document)["index"].GetInt();
                ADParamSet.ADMaxSizeX = (*document)["width"].GetInt();
                ADParamSet.ADMaxSizeY = (*document)["height"].GetInt();
            }
            if (isSpectrum) {
                std::cout<<"It's a spectrum..."<<std::endl;
                std::string spec_type = (*document)["type"].GetString();
                if (spec_type == "EDC") {spectrum.type = EDC;}
                else if (spec_type == "Y_DISTRIBUTION") {spectrum.type = Y_DISTRIBUTION;}
                else {spectrum.type = UNKNOWN_SPC;}
                spectrum.index = (*document)["index"].GetInt();
            }
        }

        if ((*document).HasMember("acqState")) {
            cmd = ACTION;
            int stateIndex = 0;
            if ((*document)["acqState"].IsInt()) {
                stateIndex = (*document)["acqState"].GetInt();
                if (stateIndex) {act = START;}
                else {act = END;}
            }
            else {act = UNKNOWN_ACT;}
        }

        // else {std::cout<<"Received unknown response ("<<det_response<<")"<<std::endl;return 1;}
    }
    else {reply_index = 0;return 1;} //reset reply_index on bad json
    return 0;

}

void JsonGenerator::printResponse() {
    if ((*document).IsObject()){
        std::cout<<"Received following objects from detector:"<<std::endl;
        const rapidjson::Value& a = (*document)["values"];
        assert(a.IsArray());
        for (rapidjson::SizeType i = 0; i < a.Size(); i++) {
                // std::cout<<a[i]["name"].GetString()<<", which is a "<<a[i]["type"].GetString()<<" and contains "<<std::endl;
            for (rapidjson::Value::ConstMemberIterator itr = a[i].MemberBegin();
                itr != a[i].MemberEnd(); ++itr)
                {
                    std::string nm(itr->name.GetString());
                    if(nm != "name" && nm != "type")
                    printf("member %s, type %i\n",
                        itr->name.GetString(), itr->value.GetType());
                }
        }
    }
    else
    {
        std::cout<<"WARNING: JSON document is not an object."<<std::endl;
    }
}

int JsonGenerator::parseCommand(std::string s) {
    if (!parse(s)){
    // command_index
        std::string det_command = (*document)["cmd"].GetString();
        if ((*document)["id"].IsInt()) {command_index = (*document)["id"].GetInt();}
        else if ((*document)["id"].IsString()) {command_index = std::atoi((*document)["id"].GetString());}
        if (det_command == "GET"){
            cmd = GET;
            get_response.clear();
            if ((*document)["values"].IsArray()) {
                const rapidjson::Value& a = (*document)["values"];
                for (rapidjson::SizeType i = 0; i < a.Size(); i++) {
                    get_response.push_back(a[i].GetString());
                }
            }
            else if ((*document)["values"].IsString()) {
                get_response.push_back("*");
            }
        }
        else if ( (det_command == "PUT") || (det_command == "SET") ){
            cmd = PUT;
            put_response.clear();
            put_response_ea.clear();
            const rapidjson::Value& a = (*document)["values"];
            for (rapidjson::Value::ConstValueIterator itr = a.Begin(); itr != a.End(); ++itr) {
                for (rapidjson::Value::ConstMemberIterator itr2 = itr->MemberBegin();
                    itr2 != itr->MemberEnd(); ++itr2)    {
                        int rj_type = itr2->value.GetType();
                        switch (rj_type) {
                            case(5): {//String 
                                put_response.push_back(std::pair<std::string, std::string>(itr2->name.GetString(),itr2->value.GetString()));
                                // put_response_ea.push_back() !!! Can store ea_enum as ea_string
                                EAString *ea_s = new EAString(itr2->name.GetString(),itr2->value.GetString());
                                put_response_ea.push_back(ea_s);
                                break;}
                            case(6): {//Number 
                                std::stringstream ss;
                                if (itr2->value.IsInt()) {int num_value = itr2->value.GetInt(); ss << num_value;
                                    EAInt *ea_i = new EAInt(itr2->name.GetString(), itr2->value.GetInt());
                                    put_response_ea.push_back(ea_i);
                                    }
                                else {double num_value = itr2->value.GetDouble(); ss << num_value;
                                    EADouble *ea_d = new EADouble(itr2->name.GetString(), itr2->value.GetDouble());
                                    put_response_ea.push_back(ea_d);
                                    }
                                put_response.push_back(std::pair<std::string, std::string>(itr2->name.GetString(), ss.str()));
                                break; }
                            default:
                                std::cout<<"ERROR: Parsing unknown type, id="<<rj_type<<std::endl;
                                return 1;
                        }
                    }
            }
        }
        else if (det_command == "ACTION"){
            cmd = ACTION;
            // action_response = (*document)["value"].GetString();
            if ((*document)["values"].GetString() == std::string("START")) {act = START;}
            else if ((*document)["values"].GetString() == std::string("STOP")) {act = END;}
            else if ((*document)["values"].GetString() == std::string("GET_ACQ_STATS")) {act = GET_ACQ_STATS;}
            else if ((*document)["values"].GetString() == std::string("GET_IMAGE")) {act = GET_IMG;}
            else if ((*document)["values"].GetString() == std::string("STARTLD")) {act = LIVE_DATA;}
            else {act = UNKNOWN_ACT;return 1;}

        }  
        else if (det_command == "DATA"){
            cmd = DATA;
            data_response = (*document)["index"].GetInt();
            if (DEBUG) {std::cout << "data_response= "<<data_response<<std::endl;}
            // action_response = (*document)["value"].GetString();
        }   
        else if (det_command == "SPECTRA") {
            cmd = SPECTRUM;
            spectrum.index = (*document)["index"].GetInt();
            std::string spec_type = (*document)["type"].GetString();
            if (spec_type == "EDC") {spectrum.type = EDC;}
            else if (spec_type == "Y_DISTRIBUTION") {spectrum.type = Y_DISTRIBUTION;}
            else {spectrum.type = UNKNOWN_SPC;}
            
            //spectrum.spectrum = ...
        }
        else {
            std::cout<<"Received unknown command ("<<det_command<<")"<<std::endl;
            return 1;
        }
        return 0;
    }
    std::cout<<"ERROR parsing json"<<std::endl;
    cmd = UNKNOWN_CMD;
    return 1;
}

void JsonGenerator::printCommand() {
    std::cout<<"Received following command:";
    if (cmd == GET) {
        std::cout << "GET:" << std::endl;
        for (std::vector<std::string>::iterator itr = get_response.begin(); itr != get_response.end(); itr++)
            {std::cout << *itr << std::endl;}
    }
    else if (cmd == PUT) {
        std::cout << "SET:" << std::endl;
        for (std::vector<EAVariable*>::iterator itr = put_response_ea.begin(); itr != put_response_ea.end(); itr++)
        {
            std::cout << (*itr)->getStringValue() << " -> " << (*itr)->name << std::endl;
        }
    }
    else if (cmd == ACTION) {
        std::cout << "ACTION - " << act << std::endl;
    }
    else if (cmd == DATA) {
        std::cout << "DATA: " <<std::endl;
    }
}

std::string JsonGenerator::getJson() {
    return json;
}


std::string JsonGenerator::action(std::string value) {
 return makeActionRequest(value);
}

std::string JsonGenerator::makeActionRequest(std::string value) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(command_index);
    writer.Key("values");
    writer.String(value.c_str());
    writer.EndObject();
    parse(s.GetString());
    // document->Parse(s);
    cmd = ACTION;
    return s.GetString();
}

std::string JsonGenerator::get(std::vector<std::string> values) {
 return makeGetRequest(values);
}

std::string JsonGenerator::get(std::string valueName) {
    command_index++;
    std::string returnValue;
    if (valueName=="*") {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("GET");
    writer.Key("id");
    writer.Int(command_index);
    writer.Key("values");
    // writer.StartArray();
        writer.String(valueName.c_str());
    // writer.EndArray();
    writer.EndObject();
    cmd = GET;
    returnValue = s.GetString();
    }
    else {
        std::vector<std::string> valStr;
        valStr.push_back(valueName);
        returnValue = get(valStr);
    }
    return returnValue;
}

std::string JsonGenerator::makeGetRequest(std::vector<std::string> values) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    bool get_all = false;
    writer.StartObject();
    writer.Key("cmd");
    writer.String("GET");
    writer.Key("id");
    writer.Int(command_index);
    writer.Key("values");    
    if (values.size() == 1) {
        if (values.at(0) == "*") {
            writer.String("*");
            get_all = true;
        }
    }
    if (!get_all){
    writer.StartArray();
    for (unsigned i = 0; i < values.size(); i++)
        writer.String(values.at(i).c_str());
    writer.EndArray();}
    writer.EndObject();
    cmd = GET;
    return s.GetString();
}

std::string JsonGenerator::get(std::vector< EAVariable* > values) {
    return makeGetRequest(values);
}

std::string JsonGenerator::makeGetRequest(std::vector<EAVariable*> values) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("GET");
    writer.Key("id");
    writer.Int(command_index);
    writer.Key("values");
    writer.StartArray();
    for (unsigned i = 0; i < values.size(); i++){
        writer.String(values.at(i)->name.c_str());
    }
    writer.EndArray();
    writer.EndObject();
    cmd = PUT;
    return s.GetString();
}

std::string JsonGenerator::getSpectrum(EASpectrum &spec) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("SPECTRA");
    writer.Key("id");
    writer.Int(command_index);
    writer.Key("type");
    switch (spec.type)
    {
    case EDC:
        writer.String("EDC");
        break;
    case Y_DISTRIBUTION:
        writer.String("Y_DISTRIBUTION");
        break;
    default:
        writer.String("UNKNOWN");        
        break;
    }
    writer.Key("index");
    writer.Int(spec.index);
    writer.EndObject();
    cmd = SPECTRUM;

    // if (DEBUG) {std::cout << "getSpectrum: "<<s.GetString()<<std::endl;}
    return s.GetString();
}


std::string JsonGenerator::put(std::vector< EAVariable* > values) {
    return makePutRequest(values);
}

std::string JsonGenerator::makePutRequest(std::vector<EAVariable*> values) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("SET");
    writer.Key("id");
    writer.Int(command_index);
    writer.Key("values");
    writer.StartArray();
    for (unsigned i = 0; i < values.size(); i++){
        writer.StartObject();
        EAVariable *current_variable = values.at(i);
        writer.Key(current_variable->name.c_str());
        switch(current_variable->getType()){            
            case(EAVariable::EATypeDouble):
                writer.Double(current_variable->getDoubleValue());
                break;
            case(EAVariable::EATypeInteger):
                writer.Uint(current_variable->getIntValue());
                break;
            case(EAVariable::EATypeString):
                writer.String(current_variable->getStringValue().c_str());
                break;
            case(EAVariable::EATypeEnum):
                writer.String(current_variable->getStringValue().c_str());
                break;            
            default:
                std::cout<<"ERROR: unknown type in SET request"<<std::endl;
        }
        writer.EndObject();}
    writer.EndArray();
    writer.EndObject();
    cmd = PUT;
    return s.GetString();
}

std::string JsonGenerator::data(int index) {
    return makeDataRequest(index);
}

std::string JsonGenerator::makeDataRequest(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("DATA");
    writer.Key("id");
    writer.Uint(command_index);
    writer.Key("index");
    writer.Uint(index);
    writer.EndObject();
    cmd = DATA;
    // image_index++;
    return s.GetString();
}

std::string JsonGenerator::ok(std::vector<EAVariable*> modifiedVars) {
    return ok(modifiedVars, 0);
}

std::string JsonGenerator::ok(std::vector<EAVariable*> modifiedVars, int index) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("OK");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    // bool returnFullObject = (cmd == GET) ? true :false;  //just GET, or also SET/PUT? tbd
    writer.StartArray();
    if (cmd == GET || cmd == PUT ) {
        for (unsigned i = 0; i < modifiedVars.size(); i++) {
            writer.StartObject();
            EAVariable *ea = modifiedVars.at(i);
            writer.Key("name");
            writer.String(ea->name.c_str());
            writer.Key("type");            
            // std::cout<<ea->name.c_str()<<std::endl;
            switch(ea->getType()){      
            case(EAVariable::EATypeDouble): {
                // std::cout<<"double"<<std::endl;
                writer.String("Double");
                writer.Key("limits");
                writer.StartArray();
                writer.Double(ea->getDoubleMin());
                writer.Double(ea->getDoubleMax());
                writer.EndArray();
                writer.Key("value");
                writer.Double(ea->getDoubleValue());
                break;}
            case(EAVariable::EATypeInteger):{
                // std::cout<<"int"<<std::endl;
                writer.String("Int");
                writer.Key("limits");
                writer.StartArray();
                writer.Int(ea->getIntMin());
                writer.Int(ea->getIntMax());
                writer.EndArray();
                writer.Key("value");
                writer.Int(ea->getIntValue());
                break;}
            case(EAVariable::EATypeString):{
                // std::cout<<"str"<<std::endl;
                writer.String("String");
                writer.Key("value");
                writer.String(ea->getStringValue().c_str());
                break;}
            case(EAVariable::EATypeEnum):{
                // std::cout<<"enum"<<std::endl;
                writer.String("Enum");
                writer.Key("allowed values");
                writer.StartArray();
                std::vector<std::string> av = ea->getAllowedValues();
                // unsigned enumLength = av.size();
                for (unsigned j = 0; j < av.size(); j++){
                    // std::cout<<j;
                    writer.String(ea->getAllowedValues().at(j).c_str());
                }
                writer.EndArray();
                writer.Key("value");
                writer.String(ea->getStringValue().c_str()); }
                break;            
            default:
                std::cout<<"ERROR: unknown type in OK response"<<std::endl;
            }
            writer.EndObject();
        }
    }
    else if (cmd == PUT) {  //should get caught above, is this alternative necessary?...
        for (unsigned i = 0; i < modifiedVars.size(); i++) {
            writer.StartObject();
            EAVariable *ea = modifiedVars.at(i);
            writer.Key(ea->name.c_str());
            switch(ea->getType()){      
            case(EAVariable::EATypeDouble):
                writer.Double(ea->getDoubleValue());
                break;
            case(EAVariable::EATypeInteger):
                writer.Uint(ea->getIntValue());
                break;
            case(EAVariable::EATypeString):
                writer.String(ea->getStringValue().c_str());
                break;
            case(EAVariable::EATypeEnum):
                writer.String(ea->getStringValue().c_str());
                break;            
            default:
                std::cout<<"ERROR: unknown type in OK response"<<std::endl;
            }
            writer.EndObject();
        }
    }
    else if (cmd == DATA) {

    }
    writer.EndArray();
    writer.EndObject();
    rpnse = OK;
    return s.GetString();
}

std::string JsonGenerator::ok(std::vector<double> dataArray) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("OK");
    writer.Key("id");
    writer.Int(command_index); 
    writer.Key("values");
    writer.StartArray();
    for (unsigned i = 0; i < dataArray.size(); i++) {
        writer.Double(dataArray.at(i));
    }
    writer.EndArray();
    writer.EndObject();
    rpnse = OK;
    return s.GetString();
}

std::string JsonGenerator::ok(std::vector<double> dataArray, int index, spectrumType type) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("OK");
    writer.Key("values");
    writer.StartArray();
    for (unsigned i = 0; i < dataArray.size(); i++) {
        writer.Double(dataArray.at(i));
    }
    writer.EndArray();
    writer.Key("index");
    writer.Int(index);
    writer.Key("id");
    writer.Int(command_index);    
    writer.Key("type");
    switch (type) {
        case EDC:
            writer.String("EDC");
            break;
        case Y_DISTRIBUTION:
            writer.String("Y_DISTRIBUTION");
            break;
        default:
            writer.String("UNKNOWN");
            break;
    }
    writer.EndObject();
    rpnse = OK;
    return s.GetString();
}

std::string JsonGenerator::ok(std::vector<int> dataArray) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("OK");
    writer.Key("values");
    writer.StartArray();
    for (unsigned i = 0; i < dataArray.size(); i++) {
        writer.Int(dataArray.at(i));
    }
    writer.EndArray();
    writer.EndObject();
    rpnse = OK;
    std::string returnString;
    returnString = s.GetString();
    return returnString;
}

std::string JsonGenerator::ok(std::vector<int> dataArray, int xBins, int yBins, int index) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("OK");
    writer.Key("index");
    writer.Int(index);
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.StartArray();
    if (DEBUG) {std::cout<<"pixels: "<<dataArray.size()<<std::endl;}
    for (unsigned i = 0; i < dataArray.size(); i++) {
        writer.Int(dataArray.at(i));
    }
    writer.EndArray();
    writer.Key("width");
    writer.Int(xBins);
    writer.Key("height");
    writer.Int(yBins);
    writer.EndObject();
    rpnse = OK;
    return s.GetString();
}

std::string JsonGenerator::ok(actionType action, int index) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("OK");
    writer.Key("index");
    writer.Int(index);
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    switch (action) {
        case (START):writer.String("START");break;
        case (END):writer.String("STOP");break;
        case (GET_ACQ_STATS):writer.String("GET_ACQ_STATS");break;
        case (GET_IMG):writer.String("GET_IMAGE");break;
        case (MONITOR_ON):writer.String("MONITOR_ON");break;
        case (MONITOR_OFF):writer.String("MONITOR_OFF");break;
        case (DETECTOR_OFF):writer.String("DETECTOR_OFF");break;
        case (LIVE_DATA):writer.String("STARTLD");break;
        default:writer.String("UNKNOWN_ACT");break;
    }
    writer.EndObject();
    rpnse = OK;
    return s.GetString();
}

std::string JsonGenerator::bad(int err) {
    return bad(err, 0);
}

std::string JsonGenerator::bad(int err, int index) {
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("response");
    writer.String("ERROR");
    writer.Key("id");
    writer.Int(index);
    writer.Key("Error");
    char buffer [50];
    sprintf(buffer, "ERROR #%d", err);
    writer.String(buffer);
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::bad(actionType action, int index) {
    return bad(100, index);
}

std::string JsonGenerator::startAcq(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("START");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::stopAcq(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("STOP");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::getAcqStats(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("GET_ACQ_STATS");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::getImg(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("GET_IMAGE");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::monitorOn(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("MONITOR_ON");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::monitorOff(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("MONITOR_OFF");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::detectorOff(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("DET_OFF");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

std::string JsonGenerator::startLiveData(int index) {
    command_index++;
    rapidjson::StringBuffer s;
    rapidjson::Writer<rapidjson::StringBuffer> writer(s);
    writer.StartObject();
    writer.Key("cmd");
    writer.String("ACTION");
    writer.Key("id");
    writer.Int(index);
    writer.Key("values");
    writer.String("STARTLD");
    writer.EndObject();
    rpnse = BAD;
    return s.GetString();
}

void JsonGenerator::flushStringList() {
    EAVarStringList.clear();
}

void JsonGenerator::addToStringList(std::string name, bool isString) {
    EAVarStringList.insert(std::make_pair(name, isString));
}

std::vector< EAVariable* > JsonGenerator::getReturnVariables() {
    return returnVariables;
}

int JsonGenerator::current_image_index()
{
    return image_index;
}

int JsonGenerator::get_image_msg_length()
{
    return image_msg_length;
}

int JsonGenerator::currentCommandIndex()
{
    return command_index;
}

int JsonGenerator::currentReplyIndex() {
    return reply_index;
}

void JsonGenerator::reset_image_index() {
    image_index = 0;
}

void JsonGenerator::UpdateADParamSet() {
    ADParamSet.ADSizeX = ADParamSet.ADMaxSizeX;
    ADParamSet.ADMinX = 0;
    ADParamSet.ADMinY = 0;
    ADParamSet.ADSizeY = ADParamSet.ADMaxSizeY;
    ADParamSet.ADBinX = 1;
    ADParamSet.ADBinY = 1;
}

void JsonGenerator::refresh() {
    delete(document);
    document = new rapidjson::Document();
}

bool JsonGenerator::isFrameAvailable() {
    return frame_available;
}
