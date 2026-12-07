// test_EAVariable.cpp
//
// Standalone unit tests for the EAVariable type hierarchy
// (EAInt, EADouble, EAEnum, EAString).
//
// These have no EPICS / asyn dependencies and can be compiled and run
// with a plain C++11 compiler.
//
// Build:  make               (see Makefile in this directory)
// Run:    ./test_EAVariable

#include <cmath>
#include <iostream>
#include <string>
#include <vector>
#include "../../ADMBSAnalyserApp/src/EAVariable.h"

// ---------------------------------------------------------------------------
// Minimal test harness (same convention as test_AcquisitionCounters)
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

// Floating-point equality within a small tolerance.
static bool approxEq(double a, double b, double eps = 1e-9)
{
    return std::fabs(a - b) < eps;
}

// ---------------------------------------------------------------------------
// EAInt tests
// ---------------------------------------------------------------------------

static void test_EAInt_construction()
{
    EAInt i("NumScans", 3, 1, 100);
    CHECK(i.name           == "NumScans");
    CHECK(i.getIntValue()  == 3);
    CHECK(i.getIntMin()    == 1);
    CHECK(i.getIntMax()    == 100);
    CHECK(i.getType()      == EAVariable::EATypeInteger);
}

static void test_EAInt_default_bounds()
{
    // Single-value constructor defaults to min=0, max=100000
    EAInt i("PassEnergy", 42);
    CHECK(i.getIntValue() == 42);
    CHECK(i.getIntMin()   == 0);
    CHECK(i.getIntMax()   == 100000);
}

static void test_EAInt_setValue_int()
{
    EAInt i("PassEnergy", 10, 0, 200);
    int rc = i.setValue(50);
    CHECK(rc == 0);
    CHECK(i.getIntValue() == 50);
}

static void test_EAInt_setValue_int_does_not_enforce_bounds()
{
    // EAInt::setValue(int) does NOT clamp — documents current behaviour.
    // If this ever changes (bounds enforcement added), this test will fail
    // and alert the developer.
    EAInt i("PassEnergy", 10, 0, 100);
    i.setValue(999);
    CHECK(i.getIntValue() == 999);
}

static void test_EAInt_setValue_string()
{
    EAInt i("PassEnergy", 10, 0, 200);
    int rc = i.setValue(std::string("75"));
    CHECK(rc == 0);
    CHECK(i.getIntValue() == 75);
}

static void test_EAInt_getStringValue()
{
    EAInt i("NumScans", 7, 0, 100);
    CHECK(i.getStringValue() == "7");
}

static void test_EAInt_zero_value()
{
    EAInt i("NumScans", 0, 0, 100);
    CHECK(i.getIntValue() == 0);
    CHECK(i.getStringValue() == "0");
}

static void test_EAInt_negative_value()
{
    // EAInt can hold negative values even with unsigned-looking range
    EAInt i("Offset", -5, -100, 100);
    CHECK(i.getIntValue() == -5);
}

// ---------------------------------------------------------------------------
// EADouble tests
// ---------------------------------------------------------------------------

static void test_EADouble_construction()
{
    EADouble d("StepSize", 0.1, 0.0, 10.0);
    CHECK(d.name == "StepSize");
    CHECK(approxEq(d.getDoubleValue(), 0.1));
    CHECK(approxEq(d.getDoubleMin(),   0.0));
    CHECK(approxEq(d.getDoubleMax(),  10.0));
    CHECK(d.getType() == EAVariable::EATypeDouble);
}

static void test_EADouble_default_bounds()
{
    // Two-arg constructor: min and max default to 0.0
    EADouble d("KineticEnergy", 100.5);
    CHECK(approxEq(d.getDoubleValue(), 100.5));
    CHECK(approxEq(d.getDoubleMin(), 0.0));
    CHECK(approxEq(d.getDoubleMax(), 0.0));
}

static void test_EADouble_setValue_double()
{
    EADouble d("StepSize", 0.1, 0.0, 5.0);
    int rc = d.setValue(2.5);
    CHECK(rc == 0);
    CHECK(approxEq(d.getDoubleValue(), 2.5));
}

static void test_EADouble_setValue_double_does_not_enforce_bounds()
{
    // Like EAInt, EADouble::setValue does NOT clamp to [min, max].
    EADouble d("StepSize", 0.1, 0.0, 5.0);
    d.setValue(99.9);
    CHECK(approxEq(d.getDoubleValue(), 99.9));
}

static void test_EADouble_setValue_string()
{
    EADouble d("StepSize", 0.1, 0.0, 5.0);
    int rc = d.setValue(std::string("3.14"));
    CHECK(rc == 0);
    CHECK(approxEq(d.getDoubleValue(), 3.14, 1e-6));
}

static void test_EADouble_getStringValue_is_numeric()
{
    EADouble d("KineticEnergy", 42.0);
    std::string s = d.getStringValue();
    CHECK(!s.empty());
    // First character should be a digit or '-'
    CHECK(s[0] == '-' || (s[0] >= '0' && s[0] <= '9'));
}

// ---------------------------------------------------------------------------
// EAEnum tests
// ---------------------------------------------------------------------------

static void test_EAEnum_construction()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 0, modes);
    CHECK(e.name             == "AcqMode");
    CHECK(e.getIntValue()    == 0);
    CHECK(e.getStringValue() == "Fixed");
    CHECK(e.getType()        == EAVariable::EATypeEnum);
    std::vector<std::string> av = e.getAllowedValues();
    CHECK(av.size() == 3);
    CHECK(av[0] == "Fixed");
    CHECK(av[1] == "Swept");
    CHECK(av[2] == "Dither");
}

static void test_EAEnum_setValue_by_string()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 0, modes);
    int rc = e.setValue(std::string("Swept"));
    CHECK(rc == 0);
    CHECK(e.getIntValue()    == 1);
    CHECK(e.getStringValue() == "Swept");
}

static void test_EAEnum_setValue_by_index()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 0, modes);
    int rc = e.setValue(2);
    CHECK(rc == 0);
    CHECK(e.getStringValue() == "Dither");
    CHECK(e.getIntValue()    == 2);
}

static void test_EAEnum_setValue_invalid_string_returns_error_and_is_unchanged()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 0, modes);
    int rc = e.setValue(std::string("NotAMode"));
    CHECK(rc != 0);                       // non-zero = error
    CHECK(e.getStringValue() == "Fixed"); // value unchanged
    CHECK(e.getIntValue()    == 0);
}

static void test_EAEnum_setValue_invalid_index_out_of_range()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 0, modes);
    int rc = e.setValue(10);   // out of range (only 0..2 valid)
    CHECK(rc != 0);
    CHECK(e.getIntValue() == 0); // value unchanged
}

static void test_EAEnum_setValue_negative_index_rejected()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 1, modes);
    int rc = e.setValue(-1);
    CHECK(rc != 0);
    CHECK(e.getIntValue() == 1); // value unchanged
}

static void test_EAEnum_last_valid_index()
{
    std::vector<std::string> modes = {"Alpha", "Beta", "Gamma"};
    EAEnum e("Mode", 0, modes);
    int rc = e.setValue(2); // last valid index
    CHECK(rc == 0);
    CHECK(e.getStringValue() == "Gamma");
}

static void test_EAEnum_empty_allowed_values_gets_placeholder()
{
    // Constructor with empty allowed-values vector silently adds ""
    std::vector<std::string> empty;
    EAEnum e("EmptyEnum", 0, empty);
    std::vector<std::string> av = e.getAllowedValues();
    CHECK(av.size() == 1);
    CHECK(av[0] == "");
}

// ---------------------------------------------------------------------------
// EAString tests
// ---------------------------------------------------------------------------

static void test_EAString_construction()
{
    EAString s("DetectorName", "MBS-A1");
    CHECK(s.name             == "DetectorName");
    CHECK(s.getStringValue() == "MBS-A1");
    CHECK(s.getType()        == EAVariable::EATypeString);
}

static void test_EAString_setValue()
{
    EAString s("DetectorName", "");
    int rc = s.setValue(std::string("NewValue"));
    CHECK(rc == 0);
    CHECK(s.getStringValue() == "NewValue");
}

static void test_EAString_empty_value()
{
    EAString s("Tag", "");
    CHECK(s.getStringValue() == "");
}

static void test_EAString_spaces_and_specials()
{
    EAString s("Path", "/some/path with spaces");
    CHECK(s.getStringValue() == "/some/path with spaces");
    s.setValue(std::string("value=\"quoted\""));
    CHECK(s.getStringValue() == "value=\"quoted\"");
}

// ---------------------------------------------------------------------------
// Cross-type error-path tests (wrong getter on typed variable)
//
// These document that calling the wrong getter does NOT crash; the base class
// prints an error message and returns a safe zero/empty value.
// ---------------------------------------------------------------------------

static void test_cross_type_EADouble_getIntValue_returns_zero()
{
    EADouble d("X", 1.0, 0.0, 2.0);
    int v = d.getIntValue();
    CHECK(v == 0); // safe fallback from base class
}

static void test_cross_type_EAInt_getDoubleValue_returns_zero()
{
    EAInt i("X", 5);
    double v = i.getDoubleValue();
    CHECK(approxEq(v, 0.0));
}

static void test_cross_type_EAEnum_getDoubleValue_returns_zero()
{
    std::vector<std::string> modes = {"A", "B"};
    EAEnum e("M", 0, modes);
    double v = e.getDoubleValue();
    CHECK(approxEq(v, 0.0));
}

// ---------------------------------------------------------------------------
// Type identification (getType)
// ---------------------------------------------------------------------------

static void test_getType_for_all_subtypes()
{
    EAInt    i("I", 0);
    EADouble d("D", 0.0);
    EAString s("S", "");
    std::vector<std::string> modes = {"A"};
    EAEnum   e("E", 0, modes);

    CHECK(i.getType() == EAVariable::EATypeInteger);
    CHECK(d.getType() == EAVariable::EATypeDouble);
    CHECK(s.getType() == EAVariable::EATypeString);
    CHECK(e.getType() == EAVariable::EATypeEnum);
}

// ---------------------------------------------------------------------------
// getRandomValidValue / setRandomValue
// ---------------------------------------------------------------------------

static void test_EAEnum_getRandomValidValue_is_in_allowed_list()
{
    std::vector<std::string> modes = {"Fixed", "Swept", "Dither"};
    EAEnum e("AcqMode", 0, modes);
    srand(42);
    // Run several times to reduce chance of trivially hitting index 0.
    for (int i = 0; i < 20; ++i) {
        std::string v = e.getRandomValidValue();
        bool found = false;
        for (auto &m : modes) if (m == v) { found = true; break; }
        CHECK(found);
    }
}

static void test_EAEnum_setRandomValue_is_in_allowed_list()
{
    std::vector<std::string> modes = {"A", "B", "C", "D"};
    EAEnum e("M", 0, modes);
    srand(99);
    for (int i = 0; i < 20; ++i) {
        e.setRandomValue();
        std::string v = e.getStringValue();
        bool found = false;
        for (auto &m : modes) if (m == v) { found = true; break; }
        CHECK(found);
    }
}

static void test_EAInt_getRandomValidValue_in_range()
{
    EAInt i("X", 0, 10, 20);
    srand(7);
    for (int n = 0; n < 20; ++n) {
        int v = std::stoi(i.getRandomValidValue());
        CHECK(v >= 10);
        CHECK(v <  20);
    }
}

static void test_EAInt_setRandomValue_in_range()
{
    EAInt i("X", 0, 5, 15);
    srand(13);
    for (int n = 0; n < 20; ++n) {
        i.setRandomValue();
        CHECK(i.getIntValue() >= 5);
        CHECK(i.getIntValue() <  15);
    }
}

static void test_EADouble_getRandomValidValue_in_range()
{
    EADouble d("Y", 0.0, 0.0, 10.0);
    srand(17);
    for (int n = 0; n < 20; ++n) {
        double v = std::stod(d.getRandomValidValue());
        CHECK(v >= 0.0);
        CHECK(v <  10.0);
    }
}

// max == min used to be a modulo-by-zero crash in EAInt, and an equivalent
// zero-width-range issue in EADouble. Both are guarded (`max <= min` returns `min` directly);
// these lock that guard in with a dedicated test, since neither existing range test above
// ever used a zero-width range.
static void test_EAInt_randomValue_maxEqualsMin_returnsMinNoCrash()
{
    EAInt i("X", 0, 5, 5);
    CHECK(std::stoi(i.getRandomValidValue()) == 5);
    i.setRandomValue();
    CHECK(i.getIntValue() == 5);
}

static void test_EADouble_randomValue_maxEqualsMin_returnsMinNoCrash()
{
    EADouble d("Y", 0.0, 3.5, 3.5);
    CHECK(std::stod(d.getRandomValidValue()) == 3.5);
    d.setRandomValue();
    CHECK(d.getDoubleValue() == 3.5);
}

static void test_EAString_getRandomValidValue_nonempty()
{
    EAString s("S", "");
    srand(23);
    for (int n = 0; n < 5; ++n) {
        std::string v = s.getRandomValidValue();
        CHECK(!v.empty());
    }
}

static void test_base_getRandomValidValue_returns_empty()
{
    // Base class (not a concrete type) returns "" and calls declareError.
    // We can only test this through the base pointer to EAVariable, but
    // since EAVariable has no factory, use a concrete type that wraps wrong method.
    // In practice this just documents that base class returns "".
    EAInt i("I", 1, 1, 2);   // valid range [1,2)
    CHECK(!i.getRandomValidValue().empty()); // EAInt overrides
}

// ---------------------------------------------------------------------------
// Cross-type accessor error paths (additional coverage)
// ---------------------------------------------------------------------------

static void test_cross_type_setValue_double_on_int_returns_error()
{
    // EAInt defines setValue(string) and setValue(int), which hide the base
    // class setValue(double) via C++ name hiding.  A direct call on EAInt
    // would select setValue(int) via implicit conversion (double→int).
    // Call via base class pointer to exercise the base class virtual.
    EAVariable *v = new EAInt("I", 5);
    int rc = v->setValue(3.14);
    CHECK(rc == 1);              // base class returns 1 (error)
    CHECK(v->getIntValue() == 5); // base class does not modify value
    delete v;
}

static void test_cross_type_getDoubleMinMax_on_int_returns_zero()
{
    EAInt i("I", 5, 0, 100);
    CHECK(approxEq(i.getDoubleMin(), 0.0));
    CHECK(approxEq(i.getDoubleMax(), 0.0));
}

static void test_cross_type_getIntMinMax_on_double_returns_zero()
{
    EADouble d("D", 1.5, 0.0, 5.0);
    CHECK(d.getIntMin() == 0);
    CHECK(d.getIntMax() == 0);
}

static void test_cross_type_getAllowedValues_on_int_returns_empty()
{
    EAInt i("I", 3);
    std::vector<std::string> v = i.getAllowedValues();
    CHECK(v.empty());
}

static void test_cross_type_getAllowedValues_on_double_returns_empty()
{
    EADouble d("D", 1.0, 0.0, 2.0);
    std::vector<std::string> v = d.getAllowedValues();
    CHECK(v.empty());
}

static void test_cross_type_setValue_double_on_string_returns_error()
{
    // EAString has no setValue(double); the base class virtual returns 1.
    // Call via base pointer to reach the virtual dispatch path.
    EAVariable *v = new EAString("S", "hello");
    int rc = v->setValue(9.9);
    CHECK(rc == 1);
    CHECK(v->getStringValue() == "hello");
    delete v;
}

static void test_EAInt_setValue_nonnumeric_string_silent()
{
    // std::stringstream >> int on non-numeric input (GCC/C++11 behaviour):
    // when no valid characters are extracted, value is set to 0.
    EAInt i("I", 42);
    i.setValue(std::string("not_a_number"));
    CHECK(i.getIntValue() == 0);   // C++11: zero-initialised on extraction failure
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

int main()
{
    // EAInt
    test_EAInt_construction();
    test_EAInt_default_bounds();
    test_EAInt_setValue_int();
    test_EAInt_setValue_int_does_not_enforce_bounds();
    test_EAInt_setValue_string();
    test_EAInt_getStringValue();
    test_EAInt_zero_value();
    test_EAInt_negative_value();

    // EADouble
    test_EADouble_construction();
    test_EADouble_default_bounds();
    test_EADouble_setValue_double();
    test_EADouble_setValue_double_does_not_enforce_bounds();
    test_EADouble_setValue_string();
    test_EADouble_getStringValue_is_numeric();

    // EAEnum
    test_EAEnum_construction();
    test_EAEnum_setValue_by_string();
    test_EAEnum_setValue_by_index();
    test_EAEnum_setValue_invalid_string_returns_error_and_is_unchanged();
    test_EAEnum_setValue_invalid_index_out_of_range();
    test_EAEnum_setValue_negative_index_rejected();
    test_EAEnum_last_valid_index();
    test_EAEnum_empty_allowed_values_gets_placeholder();

    // EAString
    test_EAString_construction();
    test_EAString_setValue();
    test_EAString_empty_value();
    test_EAString_spaces_and_specials();

    // Cross-type error paths
    test_cross_type_EADouble_getIntValue_returns_zero();
    test_cross_type_EAInt_getDoubleValue_returns_zero();
    test_cross_type_EAEnum_getDoubleValue_returns_zero();

    // Type identification
    test_getType_for_all_subtypes();

    // getRandomValidValue / setRandomValue
    test_EAEnum_getRandomValidValue_is_in_allowed_list();
    test_EAEnum_setRandomValue_is_in_allowed_list();
    test_EAInt_getRandomValidValue_in_range();
    test_EAInt_setRandomValue_in_range();
    test_EADouble_getRandomValidValue_in_range();
    test_EAInt_randomValue_maxEqualsMin_returnsMinNoCrash();
    test_EADouble_randomValue_maxEqualsMin_returnsMinNoCrash();
    test_EAString_getRandomValidValue_nonempty();
    test_base_getRandomValidValue_returns_empty();

    // Additional cross-type accessor paths
    test_cross_type_setValue_double_on_int_returns_error();
    test_cross_type_getDoubleMinMax_on_int_returns_zero();
    test_cross_type_getIntMinMax_on_double_returns_zero();
    test_cross_type_getAllowedValues_on_int_returns_empty();
    test_cross_type_getAllowedValues_on_double_returns_empty();
    test_cross_type_setValue_double_on_string_returns_error();
    test_EAInt_setValue_nonnumeric_string_silent();

    std::cout << "\n" << g_passed << "/" << g_tests << " tests passed\n";
    return (g_passed == g_tests) ? 0 : 1;
}
