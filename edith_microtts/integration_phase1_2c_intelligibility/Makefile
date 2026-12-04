CXX ?= g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -Wconversion -Iinclude

ENGINE_SRCS = src/edith_voice.cpp \
              src/edith_dsp.cpp \
              src/edith_phonemes.cpp \
              src/edith_engine.cpp \
              src/wav_writer.cpp

TRANSITION_BIN = build/test_phase1_1_transitions
INTELLIG_BIN = build/test_phase1_2c_intelligibility

all: $(TRANSITION_BIN) $(INTELLIG_BIN)

$(TRANSITION_BIN): $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp -o $(TRANSITION_BIN) -lm

$(INTELLIG_BIN): $(ENGINE_SRCS) tests/test_phase1_2c_intelligibility.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_2c_intelligibility.cpp -o $(INTELLIG_BIN) -lm

run: all
	./$(TRANSITION_BIN)
	./$(INTELLIG_BIN)
