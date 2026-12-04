#ifndef EDITH_DSP_HPP
#define EDITH_DSP_HPP

#include "edith_types.hpp"
#include <cstdint>

namespace edith {

// Phase-accumulator glottal oscillator using PolyBLEP anti-aliased pulse/saw
// blended with a soft fundamental sine for a cute, slightly robotic voice.
class GlottalOscillator {
public:
    void reset();
    float process(float freq_hz, float brightness, float vibrato_phase, float vibrato_depth);
    float process_tuned(float freq_hz,
                        float brightness,
                        float vibrato_phase,
                        float vibrato_depth,
                        float saw_weight,
                        float sine_weight,
                        float tilt_base_hz,
                        float tilt_span_hz);

private:
    float phase_ = 0.0f;
    float tilt_lp_ = 0.0f;
};

// Deterministic 32-bit Xorshift PRNG for unvoiced frication and breathiness.
// Avoids heap usage and heavy standard-library RNG state on ESP32.
class NoiseGenerator {
public:
    void reset(uint32_t seed = 0xED174001u);
    float next_white();
    float next_shaped(float brightness);

private:
    uint32_t state_ = 0xED174001u;
    float prev_white_ = 0.0f;
    float lp_state_ = 0.0f;
};

// Second-order Direct Form II Transposed resonant bandpass filter.
// Uses constant-0dB-peak-gain RBJ formulation for predictable formant gains.
class FormantFilter {
public:
    void reset();
    void set_params(float center_hz, float bandwidth_hz, float sample_rate);
    float process(float x);

private:
    float b0_ = 0.0f;
    float b1_ = 0.0f;
    float b2_ = 0.0f;
    float a1_ = 0.0f;
    float a2_ = 0.0f;
    float z1_ = 0.0f;
    float z2_ = 0.0f;
};

// Click-free ADSR-like envelope tailored for finite-duration phoneme events.
// Automatically compresses Attack/Decay/Release if a phoneme is very short.
class AdsrEnvelope {
public:
    void configure(uint32_t total_samples,
                   float attack_ms,
                   float decay_ms,
                   float sustain_level,
                   float release_ms);
    void reset();
    float next();
    bool is_finished() const;

private:
    uint32_t total_samples_ = 0;
    uint32_t sample_idx_ = 0;
    uint32_t attack_samples_ = 1;
    uint32_t decay_samples_ = 1;
    uint32_t release_start_ = 0;
    uint32_t release_samples_ = 1;
    float sustain_level_ = 0.8f;
};

// Fast smooth tanh soft-clipper to tame formant resonance peaks.
float soft_limit(float x);

} // namespace edith

#endif // EDITH_DSP_HPP
