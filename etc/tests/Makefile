CXX      = g++
CXXFLAGS = -std=c++11 -Wall -Wextra

# Opt-in ASan+UBSan build: `make clean && make SANITIZE=1 run`
ifeq ($(SANITIZE),1)
CXXFLAGS += -fsanitize=address,undefined -fno-omit-frame-pointer -g
LDFLAGS  += -fsanitize=address,undefined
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

TARGETS = $(TARGET_AC) $(TARGET_EAV) $(TARGET_JG) $(TARGET_FP) $(TARGET_IA)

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

run: $(TARGETS)
	@echo "=== test_AcquisitionCounters ==="; ./$(TARGET_AC)
	@echo "=== test_EAVariable ===";          ./$(TARGET_EAV)
	@echo "=== test_JsonGenerator ===";       ./$(TARGET_JG)
	@echo "=== test_FrameProtocol ===";       ./$(TARGET_FP)
	@echo "=== test_ImageArithmetic ===";     ./$(TARGET_IA)

clean:
	rm -f $(TARGETS)

# install builds (but does not deploy) the test executables so that
# compilation errors are caught during the normal IOC build.
# uninstall is a no-op: there is nothing to remove from the install tree.
install: all

uninstall:

.PHONY: all run clean install uninstall
