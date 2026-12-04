CXX ?= g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -Wconversion -Iinclude

ENGINE_SRCS = src/edith_voice.cpp \
              src/edith_dsp.cpp \
              src/edith_phonemes.cpp \
              src/edith_engine.cpp \
              src/wav_writer.cpp

MAIN_BIN = build/edith_v4_main
TRANSITION_BIN = build/test_phase1_1_transitions
INTEGRATION_BIN = build/test_phase1_2a_v4_integration

all: $(MAIN_BIN) $(TRANSITION_BIN) $(INTEGRATION_BIN)

$(MAIN_BIN): $(ENGINE_SRCS) src/main_test.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) src/main_test.cpp -o $(MAIN_BIN) -lm

$(TRANSITION_BIN): $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp -o $(TRANSITION_BIN) -lm

$(INTEGRATION_BIN): $(ENGINE_SRCS) tests/test_phase1_2a_v4_integration.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_2a_v4_integration.cpp -o $(INTEGRATION_BIN) -lm

run: all
	./$(TRANSITION_BIN)
	./$(INTEGRATION_BIN)
