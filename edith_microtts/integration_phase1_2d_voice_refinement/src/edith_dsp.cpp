#include "edith_dsp.hpp"
#include <cmath>

namespace edith {

namespace {
constexpr float PI_F = 3.14159265358979323846f;
constexpr float TWO_PI_F = 6.28318530717958647692f;

float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// PolyBLEP residual for anti-aliasing phase discontinuities at 22.05 kHz
float poly_blep(float t, float dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}
} // namespace

// --- GlottalOscillator ---

void GlottalOscillator::reset() {
    phase_ = 0.0f;
    tilt_lp_ = 0.0f;
}

float GlottalOscillator::process(float freq_hz,
                                 float brightness,
                                 float vibrato_phase,
                                 float vibrato_depth) {
    return process_tuned(freq_hz, brightness, vibrato_phase, vibrato_depth,
                         0.80f, 0.20f, 1100.0f, 2600.0f);
}

float GlottalOscillator::process_tuned(float freq_hz,
                                       float brightness,
                                       float vibrato_phase,
                                       float vibrato_depth,
                                       float saw_weight,
                                       float sine_weight,
                                       float tilt_base_hz,
                                       float tilt_span_hz) {
    const float vib = 1.0f + vibrato_depth * std::sin(vibrato_phase);
    const float f = clampf(freq_hz * vib, 50.0f, 1200.0f);
    const float dt = f / static_cast<float>(SAMPLE_RATE);

    phase_ += dt;
    if (phase_ >= 1.0f) {
        phase_ -= 1.0f;
    }

    // Anti-aliased sawtooth excitation; negate to obtain falling sawtooth
    // (+(2/pi) * sum sin(2*pi*k*phase)/k) so fundamental adds constructively
    // with +sin(2*pi*phase) instead of cancelling H1.
    float saw = 2.0f * phase_ - 1.0f;
    saw -= poly_blep(phase_, dt);
    const float falling_saw = -saw;

    // Warm fundamental sine + falling sawtooth harmonic series (H1 > H2 > H3)
    const float fundamental = std::sin(TWO_PI_F * phase_);
    const float raw_glottal = (saw_weight * falling_saw) + (sine_weight * fundamental);

    // 1-pole spectral tilt filter so voice sounds soft/cute rather than buzzy
    const float tilt_cutoff = tilt_base_hz + clampf(brightness, 0.0f, 1.0f) * tilt_span_hz;
    const float alpha = 1.0f - std::exp(-TWO_PI_F * tilt_cutoff / static_cast<float>(SAMPLE_RATE));
    tilt_lp_ += alpha * (raw_glottal - tilt_lp_);

    return tilt_lp_;
}

// --- NoiseGenerator ---

void NoiseGenerator::reset(uint32_t seed) {
    state_ = (seed == 0u) ? 0xED174001u : seed;
    prev_white_ = 0.0f;
    lp_state_ = 0.0f;
}

float NoiseGenerator::next_white() {
    uint32_t x = state_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state_ = x;
    // Map upper 24 bits to [-1.0f, 1.0f]
    const int32_t signed_val = static_cast<int32_t>(x >> 8) - 8388608;
    return static_cast<float>(signed_val) * (1.0f / 8388608.0f);
}

float NoiseGenerator::next_shaped(float brightness) {
    const float w = next_white();
    // Simple 1st-order differentiation for crisp airiness blended with white
    const float hp = 0.5f * (w - prev_white_);
    prev_white_ = w;
    const float b = clampf(brightness, 0.0f, 1.0f);
    const float mixed = (1.0f - b) * w + b * hp;
    // Gentle smoothing to prevent harsh metallic aliasing above 9 kHz
    lp_state_ += 0.65f * (mixed - lp_state_);
    return lp_state_;
}

// --- FormantFilter ---

void FormantFilter::reset() {
    z1_ = 0.0f;
    z2_ = 0.0f;
}

void FormantFilter::set_params(float center_hz, float bandwidth_hz, float sample_rate) {
    const float nyquist_limit = sample_rate * 0.43f;
    const float fc = clampf(center_hz, 80.0f, nyquist_limit);
    const float bw = clampf(bandwidth_hz, 25.0f, 4500.0f);

    const float w0 = TWO_PI_F * fc / sample_rate;
    const float q = clampf(fc / bw, 0.5f, 40.0f);
    const float sin_w0 = std::sin(w0);
    const float cos_w0 = std::cos(w0);
    const float alpha = sin_w0 / (2.0f * q);

    // Constant 0 dB peak gain bandpass biquad (RBJ Audio EQ Cookbook)
    const float inv_a0 = 1.0f / (1.0f + alpha);
    b0_ = alpha * inv_a0;
    b1_ = 0.0f;
    b2_ = -alpha * inv_a0;
    a1_ = (-2.0f * cos_w0) * inv_a0;
    a2_ = (1.0f - alpha) * inv_a0;
}

float FormantFilter::process(float x) {
    const float y = b0_ * x + z1_;
    z1_ = b1_ * x - a1_ * y + z2_;
    z2_ = b2_ * x - a2_ * y;
    return y;
}

// --- AdsrEnvelope ---

void AdsrEnvelope::configure(uint32_t total_samples,
                             float attack_ms,
                             float decay_ms,
                             float sustain_level,
                             float release_ms) {
    total_samples_ = (total_samples == 0u) ? 1u : total_samples;
    sustain_level_ = clampf(sustain_level, 0.0f, 1.0f);

    const float ms_to_samp = static_cast<float>(SAMPLE_RATE) / 1000.0f;
    uint32_t a = static_cast<uint32_t>(clampf(attack_ms, 2.0f, 250.0f) * ms_to_samp);
    uint32_t d = static_cast<uint32_t>(clampf(decay_ms, 2.0f, 250.0f) * ms_to_samp);
    uint32_t r = static_cast<uint32_t>(clampf(release_ms, 4.0f, 300.0f) * ms_to_samp);

    // Ensure Attack + Decay + Release fit gracefully inside short phonemes
    const uint32_t adr_sum = a + d + r;
    if (adr_sum > total_samples_) {
        const float scale = static_cast<float>(total_samples_) / static_cast<float>(adr_sum);
        a = static_cast<uint32_t>(static_cast<float>(a) * scale);
        d = static_cast<uint32_t>(static_cast<float>(d) * scale);
        r = total_samples_ - a - d;
    }

    attack_samples_ = (a == 0u) ? 1u : a;
    decay_samples_ = (d == 0u) ? 1u : d;
    release_samples_ = (r == 0u) ? 1u : r;
    release_start_ = (total_samples_ > release_samples_) ? (total_samples_ - release_samples_) : 0u;
    sample_idx_ = 0;
}

void AdsrEnvelope::reset() {
    sample_idx_ = 0;
}

float AdsrEnvelope::next() {
    if (sample_idx_ >= total_samples_) {
        return 0.0f;
    }

    float env = sustain_level_;
    if (sample_idx_ < attack_samples_) {
        // Smooth raised-cosine attack for click-free onset
        const float t = static_cast<float>(sample_idx_) / static_cast<float>(attack_samples_);
        env = 0.5f * (1.0f - std::cos(PI_F * t));
    } else if (sample_idx_ < attack_samples_ + decay_samples_) {
        const float t = static_cast<float>(sample_idx_ - attack_samples_) /
                        static_cast<float>(decay_samples_);
        env = 1.0f + (sustain_level_ - 1.0f) * t;
    } else if (sample_idx_ >= release_start_) {
        const float t = static_cast<float>(sample_idx_ - release_start_) /
                        static_cast<float>(release_samples_);
        const float clamped_t = clampf(t, 0.0f, 1.0f);
        // Smooth cosine release to zero
        env = sustain_level_ * 0.5f * (1.0f + std::cos(PI_F * clamped_t));
    }

    ++sample_idx_;
    return env;
}

bool AdsrEnvelope::is_finished() const {
    return sample_idx_ >= total_samples_;
}

float soft_limit(float x) {
    return std::tanh(x);
}

} // namespace edith
