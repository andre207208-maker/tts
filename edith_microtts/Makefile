CXX ?= g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra -Wconversion -Iinclude

SRCS = src/edith_voice.cpp \
       src/edith_dsp.cpp \
       src/edith_phonemes.cpp \
       src/edith_engine.cpp \
       src/wav_writer.cpp \
       src/main_test.cpp

TARGET = edith_test

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $(TARGET) -lm

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) edith_phase1_phonemes.wav edith_phase1_emotions.wav
