#include "edith_engine.hpp"
#include <cmath>

namespace edith {

namespace {
constexpr float PI_F = 3.14159265358979323846f;
constexpr float TWO_PI_F = 6.28318530717958647692f;

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

PhonemeTarget lerp_target(const PhonemeTarget& a, const PhonemeTarget& b, float t) {
    PhonemeTarget out = b;
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        out.f_hz[i] = lerpf(a.f_hz[i], b.f_hz[i], t);
        out.bw_hz[i] = lerpf(a.bw_hz[i], b.bw_hz[i], t);
        out.f_amp[i] = lerpf(a.f_amp[i], b.f_amp[i], t);
    }
    out.voicing = lerpf(a.voicing, b.voicing, t);
    out.aspiration = lerpf(a.aspiration, b.aspiration, t);
    out.frication = lerpf(a.frication, b.frication, t);
    out.fric_hz = lerpf(a.fric_hz, b.fric_hz, t);
    out.fric_bw_hz = lerpf(a.fric_bw_hz, b.fric_bw_hz, t);
    out.gain = lerpf(a.gain, b.gain, t);
    return out;
}

PhonemeTarget scale_target_for_voice(const PhonemeTarget& raw,
                                     const EdithVoice& v,
                                     const VoiceTuningProfile& tuning,
                                     PhonemeId id) {
    PhonemeTarget scaled = raw;
    if (raw.scale_formants) {
        for (size_t i = 0; i < NUM_FORMANTS; ++i) {
            scaled.f_hz[i] = clampf(raw.f_hz[i] * v.formant_scale, 120.0f, 8800.0f);
            float bw = raw.bw_hz[i] * tuning.bw_scale;
            if (tuning.bw_floor_hz > 0.0f && i < 2u && bw < tuning.bw_floor_hz) {
                bw = tuning.bw_floor_hz;
            }
            scaled.bw_hz[i] = bw;
        }
    }

    // Brightness shapes higher formants (F3, F4) for cute vs warm character
    const float bright_delta = (v.brightness - 0.5f) * 0.45f;
    scaled.f_amp[2] = clampf(raw.f_amp[2] * (1.0f + bright_delta) * tuning.f34_attenuation, 0.0f, 1.0f);
    scaled.f_amp[3] = clampf(raw.f_amp[3] * (1.0f + bright_delta * 1.4f) * tuning.f34_attenuation, 0.0f, 1.0f);

    if ((id == PhonemeId::ConsM || id == PhonemeId::ConsN) && tuning.nasal_f2_mul != 1.0f) {
        scaled.f_amp[1] *= tuning.nasal_f2_mul;
        scaled.f_amp[2] *= tuning.nasal_f2_mul;
    }

    // Control-rate Q-aware compensation ((fc/bw)/6)^0.25 so RBJ constant-0dB-peak
    // filters maintain natural upper-formant projection without per-sample cost.
    if (raw.scale_formants) {
        for (size_t i = 0; i < NUM_FORMANTS; ++i) {
            const float bw = (scaled.bw_hz[i] > 25.0f) ? scaled.bw_hz[i] : 25.0f;
            const float q_norm = (scaled.f_hz[i] / bw) / 6.0f;
            const float q_lift = clampf(std::sqrt(std::sqrt(q_norm)), 0.78f, 1.45f);
            scaled.f_amp[i] *= q_lift;
        }
    }
    return scaled;
}
} // namespace

EdithEngine::EdithEngine() {
    set_tuning(TUNING_VARIANT_A_REF, EmotionMode::Normal);
    reset_state();
}

void EdithEngine::set_voice(const EdithVoice& voice, EmotionMode mode) {
    tuning_ = &TUNING_VARIANT_A_REF;
    base_voice_ = voice;
    mode_ = mode;
    active_voice_ = apply_emotion_mode(voice, mode);
    cur_pitch_hz_ = active_voice_.pitch;
}

void EdithEngine::set_tuning(const VoiceTuningProfile& profile, EmotionMode mode) {
    tuning_ = &profile;
    base_voice_ = profile.voice;
    mode_ = mode;
    active_voice_ = apply_emotion_mode(profile.voice, mode);
    cur_pitch_hz_ = active_voice_.pitch;
}

const PhonemeTarget& EdithEngine::resolve_target(PhonemeId id) const {
    if (tuning_ && tuning_->phoneme_table) {
        const size_t idx = static_cast<size_t>(id);
        if (idx < static_cast<size_t>(PhonemeId::Count)) {
            return tuning_->phoneme_table[idx];
        }
        return tuning_->phoneme_table[0];
    }
    return get_phoneme_target(id);
}

const PhonemeTarget* EdithEngine::resolve_diphthong_end(PhonemeId id) const {
    if (id == PhonemeId::DiphthongOU && tuning_ && tuning_->diphthong_ou_end) {
        return tuning_->diphthong_ou_end;
    }
    return get_diphthong_end_target(id);
}

void EdithEngine::reset_state() {
    osc_.reset();
    noise_.reset(0xED174001u);
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        formants_[i].reset();
    }
    fricative_filter_.reset();
    env_.reset();
    cur_state_ = resolve_target(PhonemeId::Silence);
    has_state_ = false;
    vibrato_phase_ = 0.0f;
    cur_pitch_hz_ = active_voice_.pitch;
    prev_glottal_ = 0.0f;
}

void EdithEngine::update_filters_from_state(const PhonemeTarget& state) {
    const float fs = static_cast<float>(SAMPLE_RATE);
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        formants_[i].set_params(state.f_hz[i], state.bw_hz[i], fs);
    }
    fricative_filter_.set_params(state.fric_hz, state.fric_bw_hz, fs);
}

float EdithEngine::step_sample(const PhonemeTarget& state, float pitch_hz, float env_amp) {
    const VoiceTuningProfile& t = tuning_ ? *tuning_ : TUNING_VARIANT_A_REF;

    // Advance subtle cute vibrato LFO (~5.2 Hz) scaled by emotion_level
    vibrato_phase_ += TWO_PI_F * 5.2f / static_cast<float>(SAMPLE_RATE);
    if (vibrato_phase_ >= TWO_PI_F) {
        vibrato_phase_ -= TWO_PI_F;
    }
    const float vib_depth = 0.005f + 0.015f * clampf(active_voice_.emotion_level, 0.0f, 1.0f);

    const float glottal = osc_.process_tuned(
        pitch_hz, active_voice_.brightness, vibrato_phase_, vib_depth,
        t.glottal_saw_weight, t.glottal_sine_weight, t.tilt_base_hz, t.tilt_span_hz);
    // First-order lip radiation pre-emphasis balances glottal rolloff across F1..F3
    const float glottal_rad = glottal - t.lip_rad_r * prev_glottal_;
    prev_glottal_ = glottal;

    const float white_noise = noise_.next_white();
    const float noise_bright = clampf(active_voice_.brightness * (1.0f - t.h_noise_warmth), 0.0f, 1.0f);
    const float shaped_noise = noise_.next_shaped(noise_bright);

    // Vocal tract excitation = radiated glottal pulse + breathy aspiration noise
    const float breath_amt = clampf(state.aspiration + active_voice_.breathiness * state.voicing, 0.0f, 1.0f);
    const float tract_in = state.voicing * glottal_rad + breath_amt * 0.42f * shaped_noise;

    // Parallel formant resonator bank (F1..F4) with alternating polarity (+F1 - F2 + F3 - F4)
    // to prevent 180-degree inter-formant phase cancellation notches.
    float formant_sum = 0.0f;
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        const float sign = (i & 1u) ? -1.0f : 1.0f;
        formant_sum += sign * state.f_amp[i] * formants_[i].process(tract_in);
    }
    formant_sum *= 6.20f;

    // Unvoiced / fricative path through high-frequency bandpass shaper
    const float fric_out = state.frication * 0.55f * t.fric_gain_mul * fricative_filter_.process(white_noise);

    const float raw_mix = (formant_sum + fric_out) * state.gain * env_amp;
    return soft_limit(raw_mix * 0.95f);
}

size_t EdithEngine::render_phoneme(const PhonemeEvent& ev,
                                   int16_t* out_pcm,
                                   size_t max_samples) {
    return render_sequence(&ev, 1, out_pcm, max_samples, 18.0f);
}

size_t EdithEngine::render_sequence(const PhonemeEvent* events,
                                    size_t event_count,
                                    int16_t* out_pcm,
                                    size_t max_samples,
                                    float transition_ms) {
    if (!events || event_count == 0 || !out_pcm || max_samples == 0) {
        return 0;
    }

    const VoiceTuningProfile& tuning = tuning_ ? *tuning_ : TUNING_VARIANT_A_REF;
    size_t written = 0;
    const float fs = static_cast<float>(SAMPLE_RATE);

    for (size_t e = 0; e < event_count && written < max_samples; ++e) {
        const PhonemeEvent& ev = events[e];
        const PhonemeTarget& raw_target = resolve_target(ev.phoneme);
        PhonemeTarget target = scale_target_for_voice(raw_target, active_voice_, tuning, ev.phoneme);

        // Optional diphthong offglide target (Flash/RODATA, zero heap)
        const PhonemeTarget* raw_end = resolve_diphthong_end(ev.phoneme);
        const bool is_diphthong = (raw_end != nullptr);
        const PhonemeTarget end_target = is_diphthong
                                             ? scale_target_for_voice(*raw_end, active_voice_, tuning, ev.phoneme)
                                             : target;

        const float scaled_ms = clampf(ev.duration_ms / active_voice_.speed, 12.0f, 3000.0f);
        uint32_t total_samples = static_cast<uint32_t>(scaled_ms * fs / 1000.0f);
        if (total_samples == 0u) {
            total_samples = 1u;
        }
        if (written + total_samples > max_samples) {
            total_samples = static_cast<uint32_t>(max_samples - written);
        }

        // Determine coarticulated boundary behavior (avoid choppy dips between connected sounds)
        const bool prev_is_sound = (e > 0) && (events[e - 1].phoneme != PhonemeId::Silence);
        const bool next_is_sound = (e + 1 < event_count) && (events[e + 1].phoneme != PhonemeId::Silence);
        const bool cur_is_sound = (ev.phoneme != PhonemeId::Silence);
        const bool cur_is_unvoiced_fric = cur_is_sound && !raw_target.scale_formants;
        const bool prev_is_unvoiced_fric = prev_is_sound &&
                                           !resolve_target(events[e - 1].phoneme).scale_formants;
        const bool cur_is_nasal = (ev.phoneme == PhonemeId::ConsM) || (ev.phoneme == PhonemeId::ConsN);

        // Next phoneme target for anticipatory /h/ and intervocalic sonorant coarticulation
        PhonemeTarget next_scaled = target;
        bool next_is_voiced = false;
        if (next_is_sound) {
            const PhonemeId next_id = events[e + 1].phoneme;
            next_scaled = scale_target_for_voice(resolve_target(next_id), active_voice_, tuning, next_id);
            next_is_voiced = (next_scaled.voicing > 0.70f);
        }

        // /h/ anticipates the following vowel's formants immediately so onset blends cleanly
        const bool is_coart_h = (ev.phoneme == PhonemeId::ConsH) && next_is_voiced;
        if (is_coart_h) {
            for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                target.f_hz[k] = lerpf(target.f_hz[k], next_scaled.f_hz[k], 0.65f);
            }
        }

        // Intervocalic voiced lateral /l/ keeps continuous energy without mid-word dip
        const bool is_intervocalic_l = (ev.phoneme == PhonemeId::ConsL) && prev_is_sound && next_is_voiced;

        const float eff_attack = (cur_is_sound && prev_is_sound) ? 4.0f : target.attack_ms;
        const float eff_release = (cur_is_sound && next_is_sound) ? 6.0f : target.release_ms;
        const float eff_sustain = is_intervocalic_l
                                      ? ((target.sustain_level > 0.92f) ? target.sustain_level : 0.92f)
                                      : target.sustain_level;

        env_.configure(total_samples,
                       eff_attack,
                       target.decay_ms,
                       eff_sustain,
                       eff_release);

        if (!has_state_) {
            cur_state_ = target;
            has_state_ = true;
            cur_pitch_hz_ = active_voice_.pitch * ev.pitch_start_mul;
        }

        PhonemeTarget start_state = cur_state_;
        // Avoid sweeping vowel formants out of unvoiced fricatives (/s/, /sh/) that lack tract scaling
        if (prev_is_unvoiced_fric && cur_is_sound && !cur_is_unvoiced_fric) {
            for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                start_state.f_hz[k] = target.f_hz[k];
                start_state.bw_hz[k] = target.bw_hz[k];
            }
        }
        // Keep fricative BPF center stationary during unvoiced fricative attack (no upward chirp)
        if (cur_is_unvoiced_fric) {
            start_state.fric_hz = target.fric_hz;
            start_state.fric_bw_hz = target.fric_bw_hz;
        }

        // Preserve crisp unvoiced fricative edges and distinct nasal nuclei while keeping voiced glides smooth
        float eff_trans_ms = (tuning.cv_transition_ms > 0.0f && tuning.cv_transition_ms < transition_ms)
                                 ? tuning.cv_transition_ms
                                 : transition_ms;
        if (cur_is_unvoiced_fric || prev_is_unvoiced_fric) {
            if (eff_trans_ms > 12.0f) eff_trans_ms = 12.0f;
        } else if (cur_is_nasal && prev_is_sound) {
            if (eff_trans_ms > 16.0f) eff_trans_ms = 16.0f;
        } else if (prev_is_sound && (events[e - 1].phoneme == PhonemeId::ConsM ||
                                     events[e - 1].phoneme == PhonemeId::ConsN)) {
            if (eff_trans_ms > 20.0f) eff_trans_ms = 20.0f;
        }

        uint32_t trans_samples = static_cast<uint32_t>(clampf(eff_trans_ms, 4.0f, 120.0f) * fs / 1000.0f);
        if (trans_samples > (total_samples * 45u) / 100u) {
            trans_samples = (total_samples * 45u) / 100u;
        }
        if (trans_samples == 0u) {
            trans_samples = 1u;
        }
        const uint32_t tail_start = (total_samples > trans_samples)
                                        ? (total_samples - trans_samples)
                                        : 0u;

        // Mode-dependent expressive pitch bend applied strongly on phrase-final sound (avoiding mid-phrase sawtooth jumps)
        float mode_end_bias = 1.0f;
        if (mode_ == EmotionMode::Happy) {
            mode_end_bias = next_is_sound ? 1.01f : 1.04f;
        } else if (mode_ == EmotionMode::Sad) {
            mode_end_bias = next_is_sound ? 0.99f : 0.95f;
        } else if (mode_ == EmotionMode::Excited) {
            mode_end_bias = next_is_sound ? 1.015f : 1.06f;
        }

        const float pitch_start = active_voice_.pitch * ev.pitch_start_mul;
        const float pitch_end = active_voice_.pitch * ev.pitch_end_mul * mode_end_bias;
        const float stress = clampf(ev.stress, 0.0f, 1.3f);
        const float prev_stress = (cur_is_sound && prev_is_sound)
                                      ? clampf(events[e - 1].stress, 0.0f, 1.3f)
                                      : stress;

        uint32_t i = 0;
        while (i < total_samples) {
            const float pos = static_cast<float>(i) / static_cast<float>(total_samples);
            const float trans_t = (i < trans_samples)
                                      ? (static_cast<float>(i) / static_cast<float>(trans_samples))
                                      : 1.0f;

            // Smooth raised-cosine coarticulation curve from previous phoneme into onset target
            const float smooth_t = 0.5f * (1.0f - std::cos(PI_F * trans_t));
            const float cur_stress = lerpf(prev_stress, stress, smooth_t);
            PhonemeTarget frame_goal = target;
            if (prev_is_unvoiced_fric && cur_is_sound && !cur_is_unvoiced_fric && i < trans_samples) {
                frame_goal.fric_hz = start_state.fric_hz;
                frame_goal.fric_bw_hz = start_state.fric_bw_hz;
            }

            if (is_diphthong) {
                // Continuous diphthong glide over pos in [0.16, 0.88] inside single event
                const float glide_u = clampf((pos - 0.16f) / 0.72f, 0.0f, 1.0f);
                const float glide_t = 0.5f * (1.0f - std::cos(PI_F * glide_u));
                frame_goal = lerp_target(target, end_target, glide_t);
            } else if (is_coart_h) {
                // Breathy glottal voicing fade-in during final 35% of /h/ before vowel
                const float breath_u = clampf((pos - 0.65f) / 0.35f, 0.0f, 1.0f);
                frame_goal.voicing = lerpf(0.0f, 0.34f, breath_u);
            } else if (is_intervocalic_l && pos > 0.38f) {
                // Smooth lateral release gliding toward following vowel onset
                const float rel_u = clampf((pos - 0.38f) / 0.62f, 0.0f, 1.0f);
                const float rel_t = 0.5f * (1.0f - std::cos(PI_F * rel_u));
                for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                    frame_goal.f_hz[k] = lerpf(target.f_hz[k], next_scaled.f_hz[k], 0.62f * rel_t);
                }
            }

            cur_state_ = lerp_target(start_state, frame_goal, smooth_t);
            update_filters_from_state(cur_state_);

            const float target_pitch = lerpf(pitch_start, pitch_end, pos);
            cur_pitch_hz_ = lerpf(cur_pitch_hz_, target_pitch, 0.35f);

            const uint32_t block_len = ((total_samples - i) < CONTROL_BLOCK_SIZE)
                                           ? (total_samples - i)
                                           : static_cast<uint32_t>(CONTROL_BLOCK_SIZE);

            for (uint32_t b = 0; b < block_len; ++b) {
                float env_val = env_.next();

                // Smooth raised-cosine head/tail floor blending to avoid step discontinuities
                // without compounding boosts if head and tail windows overlap on tiny segments.
                float head_blend = 0.0f;
                if (cur_is_sound && prev_is_sound && i < trans_samples) {
                    const float head_t = static_cast<float>(i) / static_cast<float>(trans_samples);
                    head_blend = 0.5f * (1.0f + std::cos(PI_F * head_t));
                }

                float tail_blend = 0.0f;
                if (cur_is_sound && next_is_sound && i >= tail_start) {
                    const uint32_t tail_len = total_samples - tail_start;
                    const float tail_t = (tail_len > 1u)
                                             ? (static_cast<float>(i - tail_start) /
                                                static_cast<float>(tail_len - 1u))
                                             : 1.0f;
                    tail_blend = 0.5f * (1.0f - std::cos(PI_F * tail_t));
                }

                const float edge_blend = (head_blend > tail_blend) ? head_blend : tail_blend;
                if (edge_blend > 0.0f) {
                    const float min_floor = is_intervocalic_l ? 0.72f : 0.58f;
                    const float floor_env = min_floor + (1.0f - min_floor) * env_val;
                    env_val = lerpf(env_val, floor_env, edge_blend);
                }

                float sample_f = 0.0f;
                if (ev.phoneme == PhonemeId::Silence) {
                    prev_glottal_ = 0.0f;
                } else {
                    sample_f = step_sample(cur_state_, cur_pitch_hz_, env_val * cur_stress);
                }

                const float clamped = clampf(sample_f, -0.999f, 0.999f);
                out_pcm[written++] = static_cast<int16_t>(clamped * 32767.0f);
                ++i;
            }
        }
    }

    return written;
}

} // namespace edith
