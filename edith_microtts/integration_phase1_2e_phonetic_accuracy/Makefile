CXX ?= g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -Wconversion -Iinclude

ENGINE_SRCS = src/edith_voice.cpp \
              src/edith_dsp.cpp \
              src/edith_phonemes.cpp \
              src/edith_engine.cpp \
              src/wav_writer.cpp

TRANSITION_BIN = build/test_phase1_1_transitions
HELLO_DIAG_BIN = build/test_hello_diag_12c
PHONETIC_BIN = build/test_phase1_2e_phonetic

all: $(TRANSITION_BIN) $(HELLO_DIAG_BIN) $(PHONETIC_BIN)

$(TRANSITION_BIN): $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp -o $(TRANSITION_BIN) -lm

$(HELLO_DIAG_BIN): $(ENGINE_SRCS) tests/test_hello_diag_12c.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_hello_diag_12c.cpp -o $(HELLO_DIAG_BIN) -lm

$(PHONETIC_BIN): $(ENGINE_SRCS) tests/test_phase1_2e_phonetic.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_2e_phonetic.cpp -o $(PHONETIC_BIN) -lm

run: $(TRANSITION_BIN) $(PHONETIC_BIN)
	./$(TRANSITION_BIN)
	./$(PHONETIC_BIN)
