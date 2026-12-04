CXX ?= g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -Wconversion -Iinclude

ENGINE_SRCS = src/edith_voice.cpp \
              src/edith_dsp.cpp \
              src/edith_phonemes.cpp \
              src/edith_tuning_presets.cpp \
              src/edith_engine.cpp \
              src/wav_writer.cpp

TRANSITION_BIN = build/test_phase1_1_transitions
ISOLATION_BIN = build/test_isolation_sweep
VARIANTS_BIN = build/test_phase1_2d_variants

all: $(TRANSITION_BIN) $(ISOLATION_BIN) $(VARIANTS_BIN)

$(TRANSITION_BIN): $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_1_transitions.cpp -o $(TRANSITION_BIN) -lm

$(ISOLATION_BIN): $(ENGINE_SRCS) tests/test_isolation_sweep.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_isolation_sweep.cpp -o $(ISOLATION_BIN) -lm

$(VARIANTS_BIN): $(ENGINE_SRCS) tests/test_phase1_2d_variants.cpp
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(ENGINE_SRCS) tests/test_phase1_2d_variants.cpp -o $(VARIANTS_BIN) -lm

run: all
	./$(TRANSITION_BIN)
	./$(VARIANTS_BIN)
