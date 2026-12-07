// test_JsonGenerator.cpp
//
// Standalone unit tests for JsonGenerator: JSON command building,
// response parsing, and command/response round-trips.
//
// These cover the wire protocol between the driver and LabVIEW A1Soft.
// No EPICS / asyn dependencies — compile with a plain C++11 compiler.
//
// Build:  make               (see Makefile in this directory)
// Run:    ./test_JsonGenerator
//
// --- Design notes ----------------------------------------------------------
//
// parseResponse() is the most critical function: every piece of data from
// LabVIEW passes through it.  Tests are organised as:
//
//   1. Command building  (get / put / action / startAcq / stopAcq / getImg …)
//   2. Command round-trip (build → parseCommand → verify)
//   3. parseResponse with manually-crafted JSON strings
//   4. ok() → parseResponse round-trips (tests both builder and parser)
//   5. Edge / error cases (malformed JSON, NYA, acqState, DATA frame announce)
// ---------------------------------------------------------------------------

#include <cmath>
#include <iostream>
#include <string>
#include <vector>
#include "../../ADMBSAnalyserApp/JsonGenerator/JsonGenerator.h"

// ---------------------------------------------------------------------------
// Minimal test harness
// ---------------------------------------------------------------------------

static int g_tests  = 0;
static int g_passed = 0;

#define CHECK(cond) do { \
    ++g_tests; \
    if (cond) { \
        ++g_passed; \
    } else { \
        std::cerr << "FAIL  " << __FILE__ << ":" << __LINE__ \
                  << "  " #cond "\n"; \
    } \
} while (0)

static bool approxEq(double a, double b, double eps = 1e-9)
{
    return std::fabs(a - b) < eps;
}

// Returns true when str contains substr.
static bool has(const std::string &str, const std::string &substr)
{
    return str.find(substr) != std::string::npos;
}

// Free heap-allocated EAVariables produced by parseResponse / parseCommand.
static void freeReturnVars(JsonGenerator &jg)
{
    for (auto *v : jg.returnVariables) { delete v; }
    jg.returnVariables.clear();
}

static void freePutVars(JsonGenerator &jg)
{
    for (auto *v : jg.put_response_ea) { delete v; }
    jg.put_response_ea.clear();
}

// ===========================================================================
// 1. Command building
// ===========================================================================

static void test_command_index_starts_at_zero()
{
    JsonGenerator jg;
    CHECK(jg.currentCommandIndex() == 0);
}

static void test_command_index_increments_on_get()
{
    JsonGenerator jg;
    int before = jg.currentCommandIndex();
    jg.get(std::vector<std::string>{"PassEnergy"});   // vector overload: single +1
    CHECK(jg.currentCommandIndex() > before);
}

static void test_command_index_strictly_increasing()
{
    JsonGenerator jg;
    jg.get(std::vector<std::string>{"A"});
    int idx1 = jg.currentCommandIndex();
    jg.get(std::vector<std::string>{"B"});
    int idx2 = jg.currentCommandIndex();
    jg.action("START");
    int idx3 = jg.currentCommandIndex();
    CHECK(idx2 > idx1);
    CHECK(idx3 > idx2);
}

static void test_get_single_param_contains_required_keys()
{
    JsonGenerator jg;
    std::string cmd = jg.get(std::vector<std::string>{"PassEnergy"});
    CHECK(has(cmd, "\"cmd\""));
    CHECK(has(cmd, "\"GET\""));
    CHECK(has(cmd, "\"PassEnergy\""));
    CHECK(has(cmd, "\"id\""));
}

static void test_get_multiple_params_all_present()
{
    JsonGenerator jg;
    std::string cmd = jg.get(std::vector<std::string>{"PassEnergy", "NumScans", "AcqMode"});
    CHECK(has(cmd, "\"PassEnergy\""));
    CHECK(has(cmd, "\"NumScans\""));
    CHECK(has(cmd, "\"AcqMode\""));
}

static void test_put_command_contains_set_and_value()
{
    JsonGenerator jg;
    std::vector<EAVariable*> vars;
    EAInt numScans("NumScans", 3, 1, 100);
    vars.push_back(&numScans);
    std::string cmd = jg.put(vars);
    // The SET command key is "SET" (see makePutRequest)
    CHECK(has(cmd, "\"SET\"") || has(cmd, "\"PUT\""));
    CHECK(has(cmd, "\"NumScans\""));
    CHECK(has(cmd, "3"));
}

static void test_action_start_format()
{
    JsonGenerator jg;
    std::string cmd = jg.action("START");
    CHECK(has(cmd, "\"ACTION\""));
    CHECK(has(cmd, "\"START\""));
    CHECK(has(cmd, "\"id\""));
}

static void test_action_stop_format()
{
    JsonGenerator jg;
    std::string cmd = jg.action("STOP");
    CHECK(has(cmd, "\"ACTION\""));
    CHECK(has(cmd, "\"STOP\""));
}

static void test_startAcq_uses_start_and_carries_index()
{
    JsonGenerator jg;
    std::string cmd = jg.startAcq(7);
    CHECK(has(cmd, "\"ACTION\""));
    CHECK(has(cmd, "\"START\""));
    // index 7 appears as the "id" field value
    CHECK(has(cmd, "7"));
}

static void test_stopAcq_uses_stop_and_carries_index()
{
    JsonGenerator jg;
    std::string cmd = jg.stopAcq(4);
    CHECK(has(cmd, "\"ACTION\""));
    CHECK(has(cmd, "\"STOP\""));
    CHECK(has(cmd, "4"));
}

static void test_getAcqStats_format()
{
    JsonGenerator jg;
    std::string cmd = jg.getAcqStats(2);
    CHECK(has(cmd, "\"ACTION\""));
    CHECK(has(cmd, "\"GET_ACQ_STATS\""));
}

static void test_getImg_format()
{
    JsonGenerator jg;
    std::string cmd = jg.getImg(5);
    CHECK(has(cmd, "\"ACTION\""));
    CHECK(has(cmd, "\"GET_IMAGE\""));
}

// ===========================================================================
// 2. Command round-trips (build → parseCommand → verify)
// ===========================================================================

static void test_get_command_roundtrip_single()
{
    JsonGenerator jg;
    std::string cmdStr = jg.get(std::vector<std::string>{"PassEnergy"});
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == GET);
    CHECK(jg.get_response.size() == 1);
    CHECK(jg.get_response[0] == "PassEnergy");
}

static void test_get_command_roundtrip_multiple()
{
    JsonGenerator jg;
    std::string cmdStr = jg.get(std::vector<std::string>{"PassEnergy", "NumScans"});
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == GET);
    CHECK(jg.get_response.size() == 2);
    CHECK(jg.get_response[0] == "PassEnergy");
    CHECK(jg.get_response[1] == "NumScans");
}

static void test_action_start_roundtrip()
{
    JsonGenerator jg;
    std::string cmdStr = jg.action("START");
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == START);
}

static void test_action_stop_roundtrip()
{
    JsonGenerator jg;
    std::string cmdStr = jg.action("STOP");
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == END);
}

static void test_action_get_acq_stats_roundtrip()
{
    JsonGenerator jg;
    std::string cmdStr = jg.action("GET_ACQ_STATS");
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == GET_ACQ_STATS);
}

static void test_action_get_image_roundtrip()
{
    JsonGenerator jg;
    std::string cmdStr = jg.action("GET_IMAGE");
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == GET_IMG);
}

static void test_put_command_roundtrip_int()
{
    JsonGenerator jg;
    std::vector<EAVariable*> vars;
    EAInt numScans("NumScans", 5, 1, 100);
    vars.push_back(&numScans);
    std::string cmdStr = jg.put(vars);
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == PUT);
    CHECK(jg.put_response_ea.size() == 1);
    CHECK(jg.put_response_ea[0]->name == "NumScans");
    CHECK(jg.put_response_ea[0]->getIntValue() == 5);
    freePutVars(jg);
}

static void test_put_command_roundtrip_double()
{
    JsonGenerator jg;
    std::vector<EAVariable*> vars;
    EADouble stepSize("StepSize", 0.25, 0.0, 5.0);
    vars.push_back(&stepSize);
    std::string cmdStr = jg.put(vars);
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == PUT);
    CHECK(jg.put_response_ea.size() == 1);
    CHECK(jg.put_response_ea[0]->name == "StepSize");
    CHECK(approxEq(jg.put_response_ea[0]->getDoubleValue(), 0.25, 1e-6));
    freePutVars(jg);
}

static void test_put_command_roundtrip_string_enum_as_string()
{
    // Enum values are emitted as strings in PUT; parseCommand restores them as EAString.
    JsonGenerator jg;
    std::vector<EAVariable*> vars;
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum mode("AcqMode", 1, modes);  // "Swept"
    vars.push_back(&mode);
    std::string cmdStr = jg.put(vars);
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.cmd == PUT);
    CHECK(jg.put_response_ea.size() == 1);
    CHECK(jg.put_response_ea[0]->name == "AcqMode");
    CHECK(jg.put_response_ea[0]->getStringValue() == "Swept");
    freePutVars(jg);
}

static void test_put_command_roundtrip_multiple_vars()
{
    JsonGenerator jg;
    std::vector<EAVariable*> vars;
    EAInt    n("NumScans",  3, 1, 100);
    EADouble s("StepSize", 1.0, 0.0, 10.0);
    vars.push_back(&n);
    vars.push_back(&s);
    std::string cmdStr = jg.put(vars);
    int rc = jg.parseCommand(cmdStr);
    CHECK(rc == 0);
    CHECK(jg.put_response_ea.size() == 2);
    freePutVars(jg);
}

// ===========================================================================
// 3. parseResponse — manually-crafted JSON (tests the parser in isolation)
// ===========================================================================

// --- OK with typed variable array ---

static void test_parseResponse_ok_int_with_limits()
{
    JsonGenerator jg;
    const char *response =
        R"({"response":"OK","id":1,"values":[{"name":"NumScans","type":"Int","limits":[0,100],"value":5}]})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.rpnse == OK);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->name        == "NumScans");
    CHECK(jg.returnVariables[0]->getIntValue() == 5);
    CHECK(jg.returnVariables[0]->getIntMin()   == 0);
    CHECK(jg.returnVariables[0]->getIntMax()   == 100);
    CHECK(jg.currentReplyIndex() == 1);
    freeReturnVars(jg);
}

static void test_parseResponse_ok_double_with_limits()
{
    JsonGenerator jg;
    const char *response =
        R"({"response":"OK","id":2,"values":[{"name":"StepSize","type":"Double","limits":[0.0,5.0],"value":1.5}]})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.rpnse == OK);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->name == "StepSize");
    CHECK(approxEq(jg.returnVariables[0]->getDoubleValue(), 1.5, 1e-9));
    CHECK(approxEq(jg.returnVariables[0]->getDoubleMin(), 0.0));
    CHECK(approxEq(jg.returnVariables[0]->getDoubleMax(), 5.0));
    freeReturnVars(jg);
}

static void test_parseResponse_ok_enum()
{
    JsonGenerator jg;
    const char *response =
        R"({"response":"OK","id":1,"values":[{"name":"AcqMode","type":"Enum","allowed values":["Fixed","Swept","Dither"],"value":"Swept"}]})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.rpnse == OK);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->name            == "AcqMode");
    CHECK(jg.returnVariables[0]->getStringValue() == "Swept");
    CHECK(jg.returnVariables[0]->getIntValue()    == 1);
    std::vector<std::string> av = jg.returnVariables[0]->getAllowedValues();
    CHECK(av.size() == 3);
    CHECK(av[0] == "Fixed");
    CHECK(av[2] == "Dither");
    freeReturnVars(jg);
}

static void test_parseResponse_ok_string()
{
    JsonGenerator jg;
    const char *response =
        R"({"response":"OK","id":1,"values":[{"name":"DetName","type":"String","value":"MBS-A1"}]})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->name            == "DetName");
    CHECK(jg.returnVariables[0]->getStringValue() == "MBS-A1");
    freeReturnVars(jg);
}

static void test_parseResponse_ok_multiple_mixed_vars()
{
    JsonGenerator jg;
    // Two variables in one response
    const char *response =
        R"({"response":"OK","id":1,"values":[)"
        R"({"name":"NumScans","type":"Int","limits":[1,50],"value":3},)"
        R"({"name":"StepSize","type":"Double","limits":[0.0,10.0],"value":0.5})"
        R"(]})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 2);
    CHECK(jg.returnVariables[0]->name          == "NumScans");
    CHECK(jg.returnVariables[0]->getIntValue() == 3);
    CHECK(jg.returnVariables[1]->name          == "StepSize");
    CHECK(approxEq(jg.returnVariables[1]->getDoubleValue(), 0.5, 1e-9));
    freeReturnVars(jg);
}

static void test_parseResponse_ok_int_value_as_string_in_json()
{
    // LabVIEW occasionally sends integer values as JSON strings.
    JsonGenerator jg;
    const char *response =
        R"({"response":"OK","id":1,"values":[{"name":"NumScans","type":"Int","limits":[0,100],"value":"7"}]})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->getIntValue() == 7);
    freeReturnVars(jg);
}

// --- OK with action string in "values" ---

static void test_parseResponse_action_start()
{
    // In the lowercase-"values" string branch of parseResponse, only 'act'
    // is set — 'cmd' remains UNKNOWN_CMD (set by the array branch, not here).
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":1,"index":1,"values":"START"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.act == START);
}

static void test_parseResponse_action_stop()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":2,"index":2,"values":"STOP"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.act == END);
}

static void test_parseResponse_action_get_acq_stats()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":3,"values":"GET_ACQ_STATS"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.act == GET_ACQ_STATS);
}

static void test_parseResponse_action_get_image()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":4,"values":"GET_IMAGE"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.act == GET_IMG);
}

static void test_parseResponse_action_monitor_on_via_capital_V_key()
{
    // parseResponse handles MONITOR_ON only via the "Value" (capital V) key,
    // which is the format used by direct LabVIEW hardware responses.
    // (The lowercase "values" string path does NOT include MONITOR_ON, so
    //  sending {"values":"MONITOR_ON"} returns an error — that gap is
    //  documented in the next test.)
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":5,"Value":"MONITOR_ON"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == MONITOR_ON);
}

static void test_parseResponse_action_monitor_on_lowercase_values_not_handled()
{
    // KNOWN GAP: "MONITOR_ON" is absent from the lowercase-"values" string
    // dispatch list in parseResponse.  If LabVIEW ever sends this form, the
    // driver gets an error.  This test will fail if the gap is fixed,
    // prompting the developer to update it to CHECK(rc == 0).
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":5,"values":"MONITOR_ON"})";
    int rc = jg.parseResponse(response);
    CHECK(rc != 0);
}

static void test_parseResponse_action_startld()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":6,"values":"STARTLD"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.act == LIVE_DATA);
}

// --- NYA (frame not yet available) ---

static void test_parseResponse_nya_clears_frame_available()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":1,"values":"NYA"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.cmd           == DATA);
    CHECK(jg.isFrameAvailable() == false);
}

// --- acqState (acquisition running / stopped) ---

static void test_parseResponse_acqState_1_means_running()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":1,"acqState":1})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == START);
}

static void test_parseResponse_acqState_0_means_stopped()
{
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":1,"acqState":0})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.cmd == ACTION);
    CHECK(jg.act == END);
}

// --- Image frame announcement (msgLength) ---

static void test_parseResponse_msgLength_sets_frame_available()
{
    JsonGenerator jg;
    // LabVIEW responds to GET_IMAGE with a header announcing the binary payload
    const char *response =
        R"({"response":"OK","id":5,"msgLength":4096,"index":3})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.cmd                == DATA);
    CHECK(jg.isFrameAvailable()  == true);
    CHECK(jg.current_image_index() == 3);
    CHECK(jg.get_image_msg_length() == 4096);
}

static void test_parseResponse_msgLength_zero_stays_available()
{
    // msgLength=0 is a zero-byte payload — frame_available is still set.
    // (The caller is responsible for not reading zero bytes.)
    JsonGenerator jg;
    const char *response = R"({"response":"OK","id":1,"msgLength":0,"index":0})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);
    CHECK(jg.isFrameAvailable() == true);
    CHECK(jg.get_image_msg_length() == 0);
}

// --- ERROR response ---

static void test_parseResponse_error_sets_bad_and_captures_id()
{
    JsonGenerator jg;
    const char *response =
        R"({"response":"ERROR","id":7,"Error":"Parameter not found"})";
    int rc = jg.parseResponse(response);
    CHECK(rc == 0);                         // parse itself succeeded
    CHECK(jg.rpnse == BAD);
    CHECK(jg.currentReplyIndex() == 7);
    std::string err = jg.get_error_string();
    CHECK(!err.empty());
    CHECK(err.find("ERROR") != std::string::npos);
}

static void test_parseResponse_error_clears_error_string_on_ok()
{
    JsonGenerator jg;
    // First inject an error to set the error string.
    jg.parseResponse(R"({"response":"ERROR","id":1,"Error":"Something"})");
    CHECK(!jg.get_error_string().empty());

    // A subsequent OK response should clear it.
    jg.parseResponse(
        R"({"response":"OK","id":2,"values":[{"name":"X","type":"Int","limits":[0,10],"value":1}]})"
    );
    CHECK(jg.get_error_string().empty());
    freeReturnVars(jg);
}

// --- Malformed / empty JSON ---

static void test_parseResponse_malformed_json_returns_nonzero()
{
    JsonGenerator jg;
    int rc = jg.parseResponse("this is not json {{{{");
    CHECK(rc != 0);
    CHECK(jg.currentReplyIndex() == 0); // reset on bad JSON
}

static void test_parseResponse_empty_string_returns_nonzero()
{
    JsonGenerator jg;
    int rc = jg.parseResponse("");
    CHECK(rc != 0);
}

// --- Reply index is captured ---

static void test_parseResponse_reply_index_tracked()
{
    JsonGenerator jg;
    const char *response =
        R"({"response":"OK","id":42,"values":[{"name":"X","type":"Int","limits":[0,1],"value":0}]})";
    jg.parseResponse(response);
    CHECK(jg.currentReplyIndex() == 42);
    freeReturnVars(jg);
}

// --- Successive calls reset previous state ---

static void test_parseResponse_successive_calls_clear_returnVariables()
{
    JsonGenerator jg;
    // First call returns one variable.
    jg.parseResponse(
        R"({"response":"OK","id":1,"values":[{"name":"X","type":"Int","limits":[0,1],"value":0}]})"
    );
    CHECK(jg.returnVariables.size() == 1);
    freeReturnVars(jg);

    // Second call returns two variables; list should not accumulate.
    jg.parseResponse(
        R"({"response":"OK","id":2,"values":[)"
        R"({"name":"A","type":"Int","limits":[0,1],"value":0},)"
        R"({"name":"B","type":"Int","limits":[0,1],"value":1})"
        R"(]})"
    );
    CHECK(jg.returnVariables.size() == 2);
    freeReturnVars(jg);
}

// ===========================================================================
// 4. ok() → parseResponse round-trips
// ===========================================================================

static void test_ok_roundtrip_double_value_and_bounds_preserved()
{
    JsonGenerator jg;
    // Set cmd = GET so ok() emits the full typed object format.
    jg.get(std::vector<std::string>{"KineticEnergy"});
    int cmdIdx = jg.currentCommandIndex();

    std::vector<EAVariable*> vars;
    EADouble ke("KineticEnergy", 123.45, 0.0, 1000.0);
    vars.push_back(&ke);
    std::string okJson = jg.ok(vars, cmdIdx);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.rpnse == OK);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->name == "KineticEnergy");
    CHECK(approxEq(jg.returnVariables[0]->getDoubleValue(), 123.45, 1e-6));
    CHECK(approxEq(jg.returnVariables[0]->getDoubleMin(),     0.0));
    CHECK(approxEq(jg.returnVariables[0]->getDoubleMax(),  1000.0));
    freeReturnVars(jg);
}

static void test_ok_roundtrip_int_value_and_bounds_preserved()
{
    JsonGenerator jg;
    jg.get(std::vector<std::string>{"NumScans"});
    int cmdIdx = jg.currentCommandIndex();

    std::vector<EAVariable*> vars;
    EAInt n("NumScans", 7, 1, 20);
    vars.push_back(&n);
    std::string okJson = jg.ok(vars, cmdIdx);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->name          == "NumScans");
    CHECK(jg.returnVariables[0]->getIntValue() == 7);
    CHECK(jg.returnVariables[0]->getIntMin()   == 1);
    CHECK(jg.returnVariables[0]->getIntMax()   == 20);
    freeReturnVars(jg);
}

static void test_ok_roundtrip_enum_value_and_allowed_values_preserved()
{
    JsonGenerator jg;
    jg.get(std::vector<std::string>{"AcqMode"});
    int cmdIdx = jg.currentCommandIndex();

    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    std::vector<EAVariable*> vars;
    EAEnum mode("AcqMode", 2, modes);  // "Dither"
    vars.push_back(&mode);
    std::string okJson = jg.ok(vars, cmdIdx);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->getStringValue() == "Dither");
    CHECK(jg.returnVariables[0]->getIntValue()    == 2);
    std::vector<std::string> av = jg.returnVariables[0]->getAllowedValues();
    CHECK(av.size() == 3);
    freeReturnVars(jg);
}

static void test_ok_roundtrip_string_value_preserved()
{
    JsonGenerator jg;
    jg.get(std::vector<std::string>{"Label"});
    int cmdIdx = jg.currentCommandIndex();

    std::vector<EAVariable*> vars;
    EAString label("Label", "TestRun_42");
    vars.push_back(&label);
    std::string okJson = jg.ok(vars, cmdIdx);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 1);
    CHECK(jg.returnVariables[0]->getStringValue() == "TestRun_42");
    freeReturnVars(jg);
}

static void test_ok_roundtrip_multiple_vars_all_preserved()
{
    JsonGenerator jg;
    jg.get(std::vector<std::string>{"NumScans", "StepSize"});
    int cmdIdx = jg.currentCommandIndex();

    std::vector<EAVariable*> vars;
    EAInt    n("NumScans",  3,   1, 100);
    EADouble s("StepSize", 0.5, 0.0, 10.0);
    vars.push_back(&n);
    vars.push_back(&s);
    std::string okJson = jg.ok(vars, cmdIdx);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.returnVariables.size() == 2);
    CHECK(jg.returnVariables[0]->getIntValue() == 3);
    CHECK(jg.returnVariables[0]->getIntMin()   == 1);
    CHECK(jg.returnVariables[0]->getIntMax()   == 100);
    CHECK(approxEq(jg.returnVariables[1]->getDoubleValue(), 0.5,  1e-9));
    CHECK(approxEq(jg.returnVariables[1]->getDoubleMin(),   0.0));
    CHECK(approxEq(jg.returnVariables[1]->getDoubleMax(),  10.0));
    freeReturnVars(jg);
}

// --- Image (int array) round-trip ---

static void test_ok_int_array_roundtrip()
{
    JsonGenerator jg;
    std::vector<int> pixels = {100, 200, 300, 400};
    std::string okJson = jg.ok(pixels, 2, 2, 7);  // 2×2 image at index 7
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.cmd == DATA);
    CHECK(jg.data_array.size() == 4);
    CHECK(jg.data_array[0] == 100);
    CHECK(jg.data_array[3] == 400);
    CHECK(jg.current_image_index() == 7);
    CHECK(jg.ADParamSet.ADMaxSizeX == 2);
    CHECK(jg.ADParamSet.ADMaxSizeY == 2);
}

static void test_ok_int_array_empty_roundtrip()
{
    JsonGenerator jg;
    std::vector<int> empty;
    std::string okJson = jg.ok(empty, 0, 0, 0);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.data_array.empty());
}

// --- Spectrum (double array) round-trip ---

static void test_ok_spectrum_edc_roundtrip()
{
    JsonGenerator jg;
    std::vector<double> spec = {1.1, 2.2, 3.3};
    std::string okJson = jg.ok(spec, 3, EDC);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.cmd == SPECTRUM);
    CHECK(jg.spectrum.spectrum_array.size() == 3);
    CHECK(approxEq(jg.spectrum.spectrum_array[1], 2.2, 1e-9));
    CHECK(jg.spectrum.type  == EDC);
    CHECK(jg.spectrum.index == 3);
}

static void test_ok_spectrum_y_distribution_roundtrip()
{
    JsonGenerator jg;
    std::vector<double> spec = {5.0, 6.0};
    std::string okJson = jg.ok(spec, 1, Y_DISTRIBUTION);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.spectrum.type == Y_DISTRIBUTION);
}

// --- ok(actionType) round-trip ---

static void test_ok_action_start_roundtrip()
{
    // ok() emits lowercase "values": the string-values path sets 'act'
    // but not 'cmd', so only jg.act is checked here.
    JsonGenerator jg;
    std::string okJson = jg.ok(START, 1);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.act == START);
}

static void test_ok_action_stop_roundtrip()
{
    JsonGenerator jg;
    std::string okJson = jg.ok(END, 2);
    int rc = jg.parseResponse(okJson);
    CHECK(rc == 0);
    CHECK(jg.act == END);
}

// ===========================================================================
// 5–8. Additional tests (bad(), action builders, get variants)
// ===========================================================================

// ---------------------------------------------------------------------------
// 5. bad() overloads — error responses
// ---------------------------------------------------------------------------

static void test_bad_zero_index()
{
    JsonGenerator jg;
    std::string s = jg.bad(5);
    CHECK(has(s, "ERROR"));
    CHECK(has(s, "ERROR #5"));
    CHECK(has(s, "\"id\":0"));
}

static void test_bad_with_index()
{
    JsonGenerator jg;
    std::string s = jg.bad(7, 42);
    CHECK(has(s, "ERROR #7"));
    CHECK(has(s, "\"id\":42"));
}

static void test_bad_parses_as_error_response()
{
    JsonGenerator jg;
    std::string s = jg.bad(5, 3);
    jg.parseResponse(s.c_str());
    CHECK(jg.rpnse == BAD);
    CHECK(jg.currentReplyIndex() == 3);
    freeReturnVars(jg);
}

static void test_bad_action_delegates_to_error_100()
{
    JsonGenerator jg;
    std::string s = jg.bad(START, 9);
    CHECK(has(s, "ERROR #100"));
    CHECK(has(s, "\"id\":9"));
}

// ---------------------------------------------------------------------------
// 6. Action command builders not previously tested
// ---------------------------------------------------------------------------

static void test_monitorOn_action_builder()
{
    JsonGenerator jg;
    int idx_before = jg.currentCommandIndex();
    std::string s = jg.monitorOn(5);
    CHECK(has(s, "MONITOR_ON"));
    CHECK(has(s, "\"id\":5"));
    CHECK(has(s, "ACTION"));
    CHECK(jg.currentCommandIndex() == idx_before + 1);
}

static void test_monitorOff_action_builder()
{
    JsonGenerator jg;
    std::string s = jg.monitorOff(6);
    CHECK(has(s, "MONITOR_OFF"));
    CHECK(has(s, "\"id\":6"));
}

static void test_detectorOff_action_builder()
{
    JsonGenerator jg;
    std::string s = jg.detectorOff(7);
    CHECK(has(s, "DET_OFF"));
    CHECK(has(s, "\"id\":7"));
}

static void test_startLiveData_action_builder()
{
    JsonGenerator jg;
    std::string s = jg.startLiveData(8);
    CHECK(has(s, "STARTLD"));
    CHECK(has(s, "\"id\":8"));
}

// ---------------------------------------------------------------------------
// 7. get("*") special case — emits a string value, not an array
// ---------------------------------------------------------------------------

static void test_get_star_emits_string_value()
{
    JsonGenerator jg;
    std::string s = jg.get(std::string("*"));
    CHECK(has(s, "\"values\":\"*\""));
    CHECK(has(s, "GET"));
    // "*" path uses a single command_index increment (not double)
    CHECK(jg.currentCommandIndex() == 1);
}

// ---------------------------------------------------------------------------
// 8. get("name") for a non-"*" name increments command_index twice (known behaviour)
// ---------------------------------------------------------------------------

static void test_get_named_double_increments_index()
{
    JsonGenerator jg;
    CHECK(jg.currentCommandIndex() == 0);
    jg.get(std::string("centreKe"));
    // get(string) does command_index++ then delegates to get(vector<string>)
    // which calls makeGetRequest() which also does command_index++
    CHECK(jg.currentCommandIndex() == 2);
}

int main()
{
    // 1. Command building
    test_command_index_starts_at_zero();
    test_command_index_increments_on_get();
    test_command_index_strictly_increasing();
    test_get_single_param_contains_required_keys();
    test_get_multiple_params_all_present();
    test_put_command_contains_set_and_value();
    test_action_start_format();
    test_action_stop_format();
    test_startAcq_uses_start_and_carries_index();
    test_stopAcq_uses_stop_and_carries_index();
    test_getAcqStats_format();
    test_getImg_format();

    // 2. Command round-trips
    test_get_command_roundtrip_single();
    test_get_command_roundtrip_multiple();
    test_action_start_roundtrip();
    test_action_stop_roundtrip();
    test_action_get_acq_stats_roundtrip();
    test_action_get_image_roundtrip();
    test_put_command_roundtrip_int();
    test_put_command_roundtrip_double();
    test_put_command_roundtrip_string_enum_as_string();
    test_put_command_roundtrip_multiple_vars();

    // 3. parseResponse with hand-crafted JSON
    test_parseResponse_ok_int_with_limits();
    test_parseResponse_ok_double_with_limits();
    test_parseResponse_ok_enum();
    test_parseResponse_ok_string();
    test_parseResponse_ok_multiple_mixed_vars();
    test_parseResponse_ok_int_value_as_string_in_json();
    test_parseResponse_action_start();
    test_parseResponse_action_stop();
    test_parseResponse_action_get_acq_stats();
    test_parseResponse_action_get_image();
    test_parseResponse_action_monitor_on_via_capital_V_key();
    test_parseResponse_action_monitor_on_lowercase_values_not_handled();
    test_parseResponse_action_startld();
    test_parseResponse_nya_clears_frame_available();
    test_parseResponse_acqState_1_means_running();
    test_parseResponse_acqState_0_means_stopped();
    test_parseResponse_msgLength_sets_frame_available();
    test_parseResponse_msgLength_zero_stays_available();
    test_parseResponse_error_sets_bad_and_captures_id();
    test_parseResponse_error_clears_error_string_on_ok();
    test_parseResponse_malformed_json_returns_nonzero();
    test_parseResponse_empty_string_returns_nonzero();
    test_parseResponse_reply_index_tracked();
    test_parseResponse_successive_calls_clear_returnVariables();

    // 4. ok() → parseResponse round-trips
    test_ok_roundtrip_double_value_and_bounds_preserved();
    test_ok_roundtrip_int_value_and_bounds_preserved();
    test_ok_roundtrip_enum_value_and_allowed_values_preserved();
    test_ok_roundtrip_string_value_preserved();
    test_ok_roundtrip_multiple_vars_all_preserved();
    test_ok_int_array_roundtrip();
    test_ok_int_array_empty_roundtrip();
    test_ok_spectrum_edc_roundtrip();
    test_ok_spectrum_y_distribution_roundtrip();
    test_ok_action_start_roundtrip();
    test_ok_action_stop_roundtrip();

    // 5. bad() overloads
    test_bad_zero_index();
    test_bad_with_index();
    test_bad_parses_as_error_response();
    test_bad_action_delegates_to_error_100();

    // 6. Action command builders
    test_monitorOn_action_builder();
    test_monitorOff_action_builder();
    test_detectorOff_action_builder();
    test_startLiveData_action_builder();

    // 7 & 8. get("*") and get(name) index behaviour
    test_get_star_emits_string_value();
    test_get_named_double_increments_index();

    std::cout << "\n" << g_passed << "/" << g_tests << " tests passed\n";
    return (g_passed == g_tests) ? 0 : 1;
}
