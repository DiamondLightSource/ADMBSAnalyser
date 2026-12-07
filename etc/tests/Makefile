CXX      = g++
CXXFLAGS = -std=c++11 -Wall -Wextra

# Opt-in ASan+UBSan build: `make clean && make SANITIZE=1 run`
ifeq ($(SANITIZE),1)
CXXFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer -g
LDFLAGS  += -fsanitize=address,undefined
endif

# Opt-in coverage build: `make clean && make COVERAGE=1 coverage`
ifeq ($(COVERAGE),1)
CXXFLAGS += --coverage -O0 -g
LDFLAGS  += --coverage
endif

SRC_DIR  = ../../ADMBSAnalyserApp/src
JG_DIR   = ../../ADMBSAnalyserApp/JsonGenerator

# -----------------------------------------------------------------------
# test_AcquisitionCounters — pure counter arithmetic (no JSON, no EPICS)
# -----------------------------------------------------------------------
TARGET_AC   = test_AcquisitionCounters
SRCS_AC     = test_AcquisitionCounters.cpp $(SRC_DIR)/AcquisitionCounters.cpp

# -----------------------------------------------------------------------
# test_EAVariable — EAInt / EADouble / EAEnum / EAString type system
# -----------------------------------------------------------------------
TARGET_EAV  = test_EAVariable
SRCS_EAV    = test_EAVariable.cpp $(SRC_DIR)/EAVariable.cpp

# -----------------------------------------------------------------------
# test_JsonGenerator — JSON command building and response parsing
# -----------------------------------------------------------------------
TARGET_JG   = test_JsonGenerator
SRCS_JG     = test_JsonGenerator.cpp \
              $(JG_DIR)/JsonGenerator.cpp \
              $(SRC_DIR)/EAVariable.cpp

# -----------------------------------------------------------------------
# test_FrameProtocol — binary-frame parsers (no EPICS, uses MockTransport)
# -----------------------------------------------------------------------
TARGET_FP   = test_FrameProtocol
SRCS_FP     = test_FrameProtocol.cpp \
              $(SRC_DIR)/FrameProtocol.cpp

# -----------------------------------------------------------------------
# test_ImageArithmetic — subtractImages() pixel arithmetic (header-only)
# -----------------------------------------------------------------------
TARGET_IA   = test_ImageArithmetic
SRCS_IA     = test_ImageArithmetic.cpp

# -----------------------------------------------------------------------
# test_ModeRestriction — checkModeRestriction() table lookup (header-only)
# -----------------------------------------------------------------------
TARGET_MR   = test_ModeRestriction
SRCS_MR     = test_ModeRestriction.cpp

TARGETS = $(TARGET_AC) $(TARGET_EAV) $(TARGET_JG) $(TARGET_FP) $(TARGET_IA) $(TARGET_MR)

# -----------------------------------------------------------------------
# test_ConcurrentTransportPattern — locking-pattern stress test for the per-channel
# transport mutexes (controlMutex_/dataMutex_/liveMutex_, see ADMBSAnalyser.h).
# Opt-in only (`make CONCURRENCY=1 run`): unlike every other target above, this one
# needs a real EPICS base (epicsMutex) and pulls in libCom, so it is not part of the
# default dependency-light build.
# -----------------------------------------------------------------------
ifeq ($(CONCURRENCY),1)
include ../../configure/RELEASE
TARGET_CTP  = test_ConcurrentTransportPattern
SRCS_CTP    = test_ConcurrentTransportPattern.cpp
EPICS_ARCH  = linux-x86_64
TARGETS    += $(TARGET_CTP)
endif

all: $(TARGETS)

$(TARGET_AC): $(SRCS_AC)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -o $@ $(SRCS_AC) $(LDFLAGS)

$(TARGET_EAV): $(SRCS_EAV)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -I$(JG_DIR) -o $@ $(SRCS_EAV) $(LDFLAGS)

$(TARGET_JG): $(SRCS_JG)
	$(CXX) $(CXXFLAGS) -I$(JG_DIR) -I$(SRC_DIR) -o $@ $(SRCS_JG) $(LDFLAGS)

$(TARGET_FP): $(SRCS_FP)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -I. -o $@ $(SRCS_FP) $(LDFLAGS)

$(TARGET_IA): $(SRCS_IA)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -o $@ $(SRCS_IA) $(LDFLAGS)

$(TARGET_MR): $(SRCS_MR)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -o $@ $(SRCS_MR) $(LDFLAGS)

ifeq ($(CONCURRENCY),1)
$(TARGET_CTP): $(SRCS_CTP)
	$(CXX) $(CXXFLAGS) -pthread \
	    -I$(EPICS_BASE)/include -I$(EPICS_BASE)/include/os/Linux \
	    -o $@ $(SRCS_CTP) \
	    -L$(EPICS_BASE)/lib/$(EPICS_ARCH) -lCom -Wl,-rpath,$(EPICS_BASE)/lib/$(EPICS_ARCH) \
	    -pthread $(LDFLAGS)
endif

run: $(TARGETS)
	@echo "=== test_AcquisitionCounters ==="; ./$(TARGET_AC)
	@echo "=== test_EAVariable ===";          ./$(TARGET_EAV)
	@echo "=== test_JsonGenerator ===";       ./$(TARGET_JG)
	@echo "=== test_FrameProtocol ===";       ./$(TARGET_FP)
	@echo "=== test_ImageArithmetic ===";     ./$(TARGET_IA)
	@echo "=== test_ModeRestriction ===";      ./$(TARGET_MR)
ifeq ($(CONCURRENCY),1)
	@echo "=== test_ConcurrentTransportPattern ==="; ./$(TARGET_CTP)
endif

clean:
	rm -f $(TARGETS) *.gcno *.gcda *.gcov

# Opt-in coverage report: `make clean && make COVERAGE=1 coverage`. Runs the whole suite
# instrumented, then prints per-file "lines executed" for just the production sources under
# test (filters out /usr/include and rapidjson's own internal headers, which are noise here).
coverage: run
	@gcov -o . AcquisitionCounters.gcda EAVariable.gcda FrameProtocol.gcda JsonGenerator.gcda >/dev/null
	@echo "=== Coverage summary (production sources only) ==="
	@gcov -o . AcquisitionCounters.gcda EAVariable.gcda FrameProtocol.gcda JsonGenerator.gcda 2>/dev/null \
	    | grep -A1 "File '.*ADMBSAnalyserApp/src/\|File '.*JsonGenerator/JsonGenerator.cpp" \
	    | grep -v "^--$$"

# install builds (but does not deploy) the test executables so that
# compilation errors are caught during the normal IOC build.
# uninstall is a no-op: there is nothing to remove from the install tree.
install: all

uninstall:

.PHONY: all run clean coverage install uninstall
