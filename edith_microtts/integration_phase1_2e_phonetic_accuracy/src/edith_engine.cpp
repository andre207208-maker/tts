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

PhonemeTarget scale_target_for_voice(const PhonemeTarget& raw, const EdithVoice& v) {
    PhonemeTarget scaled = raw;
    if (raw.scale_formants) {
        for (size_t i = 0; i < NUM_FORMANTS; ++i) {
            scaled.f_hz[i] = clampf(raw.f_hz[i] * v.formant_scale, 120.0f, 8800.0f);
        }
    }
    // Brightness shapes higher formants (F3, F4) for cute vs warm character
    const float bright_delta = (v.brightness - 0.5f) * 0.45f;
    scaled.f_amp[2] = clampf(raw.f_amp[2] * (1.0f + bright_delta), 0.0f, 1.0f);
    scaled.f_amp[3] = clampf(raw.f_amp[3] * (1.0f + bright_delta * 1.4f), 0.0f, 1.0f);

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
    set_voice(EDITH_VOICE_V1, EmotionMode::Normal);
    reset_state();
}

void EdithEngine::set_voice(const EdithVoice& voice, EmotionMode mode) {
    base_voice_ = voice;
    mode_ = mode;
    active_voice_ = apply_emotion_mode(voice, mode);
    cur_pitch_hz_ = active_voice_.pitch;
}

void EdithEngine::reset_state() {
    osc_.reset();
    noise_.reset(0xED174001u);
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        formants_[i].reset();
    }
    fricative_filter_.reset();
    env_.reset();
    cur_state_ = get_phoneme_target(PhonemeId::Silence);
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
    // Advance subtle cute vibrato LFO (~5.2 Hz) scaled by emotion_level
    vibrato_phase_ += TWO_PI_F * 5.2f / static_cast<float>(SAMPLE_RATE);
    if (vibrato_phase_ >= TWO_PI_F) {
        vibrato_phase_ -= TWO_PI_F;
    }
    const float vib_depth = 0.005f + 0.015f * clampf(active_voice_.emotion_level, 0.0f, 1.0f);

    const float glottal = osc_.process(pitch_hz, active_voice_.brightness, vibrato_phase_, vib_depth);
    // First-order lip radiation pre-emphasis (r=0.90) preserves V4/1.2C tonal identity
    const float glottal_rad = glottal - 0.90f * prev_glottal_;
    prev_glottal_ = glottal;

    const float white_noise = noise_.next_white();
    const float shaped_noise = noise_.next_shaped(active_voice_.brightness);

    // Vocal tract excitation = radiated glottal pulse + breathy aspiration noise
    const float breath_amt = clampf(state.aspiration + active_voice_.breathiness * state.voicing, 0.0f, 1.0f);
    const float tract_in = state.voicing * glottal_rad + breath_amt * 0.42f * shaped_noise;

    // Parallel formant resonator bank (F1..F4) with alternating polarity (+F1 - F2 + F3 - F4)
    float formant_sum = 0.0f;
    for (size_t i = 0; i < NUM_FORMANTS; ++i) {
        const float sign = (i & 1u) ? -1.0f : 1.0f;
        formant_sum += sign * state.f_amp[i] * formants_[i].process(tract_in);
    }
    formant_sum *= 6.20f;

    // Unvoiced / fricative / stop-burst path through bandpass shaper
    const float fric_out = state.frication * 0.55f * fricative_filter_.process(white_noise);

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

    size_t written = 0;
    const float fs = static_cast<float>(SAMPLE_RATE);

    for (size_t e = 0; e < event_count && written < max_samples; ++e) {
        const PhonemeEvent& ev = events[e];
        const PhonemeTarget& raw_target = get_phoneme_target(ev.phoneme);
        PhonemeTarget target = scale_target_for_voice(raw_target, active_voice_);

        // Optional diphthong offglide target (Flash/RODATA, zero heap)
        const PhonemeTarget* raw_end = get_diphthong_end_target(ev.phoneme);
        const bool is_diphthong = (raw_end != nullptr);
        const PhonemeTarget end_target = is_diphthong
                                             ? scale_target_for_voice(*raw_end, active_voice_)
                                             : target;

        const float scaled_ms = clampf(ev.duration_ms / active_voice_.speed, 12.0f, 3000.0f);
        uint32_t total_samples = static_cast<uint32_t>(scaled_ms * fs / 1000.0f);
        if (total_samples == 0u) {
            total_samples = 1u;
        }
        if (written + total_samples > max_samples) {
            total_samples = static_cast<uint32_t>(max_samples - written);
        }

        const bool prev_is_sound = (e > 0) && (events[e - 1].phoneme != PhonemeId::Silence);
        const bool next_is_sound = (e + 1 < event_count) && (events[e + 1].phoneme != PhonemeId::Silence);
        const bool cur_is_sound = (ev.phoneme != PhonemeId::Silence);
        const bool cur_is_unvoiced_fric = cur_is_sound && !raw_target.scale_formants;

        const PhonemeTarget raw_prev = prev_is_sound
                                           ? get_phoneme_target(events[e - 1].phoneme)
                                           : get_phoneme_target(PhonemeId::Silence);
        const bool prev_is_unvoiced_fric = prev_is_sound && !raw_prev.scale_formants;
        const bool prev_is_stop_voiceless = prev_is_sound && (raw_prev.art_class == ArticulationClass::StopVoiceless);
        const bool prev_is_stop_voiced = prev_is_sound && (raw_prev.art_class == ArticulationClass::StopVoiced);
        const bool prev_is_stop = prev_is_stop_voiceless || prev_is_stop_voiced;
        const bool prev_is_nasal = prev_is_sound && (raw_prev.art_class == ArticulationClass::Nasal);
        const bool prev_is_lateral = prev_is_sound && (raw_prev.art_class == ArticulationClass::Lateral);

        const bool cur_is_stop_voiceless = (raw_target.art_class == ArticulationClass::StopVoiceless);
        const bool cur_is_stop_voiced = (raw_target.art_class == ArticulationClass::StopVoiced);
        const bool cur_is_stop = cur_is_stop_voiceless || cur_is_stop_voiced;
        const bool cur_is_nasal = (raw_target.art_class == ArticulationClass::Nasal);
        const bool cur_is_lateral = (raw_target.art_class == ArticulationClass::Lateral);
        const bool cur_is_glide = (raw_target.art_class == ArticulationClass::Glide);

        // Next phoneme target for anticipatory /h/, stop VOT/release, lateral & glide coarticulation
        PhonemeTarget next_scaled = target;
        bool next_is_voiced = false;
        bool next_is_stop_voiceless = false;
        if (next_is_sound) {
            const PhonemeTarget& raw_next = get_phoneme_target(events[e + 1].phoneme);
            next_scaled = scale_target_for_voice(raw_next, active_voice_);
            next_is_voiced = (next_scaled.voicing > 0.70f);
            next_is_stop_voiceless = (raw_next.art_class == ArticulationClass::StopVoiceless);
        }

        // /h/ anticipates following vowel formants strongly so breathy onset matches vowel
        const bool is_coart_h = (ev.phoneme == PhonemeId::ConsH) && next_is_voiced;
        if (is_coart_h) {
            for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                target.f_hz[k] = lerpf(target.f_hz[k], next_scaled.f_hz[k], 0.75f);
            }
        }

        const bool is_intervocalic_l = cur_is_lateral && prev_is_sound && next_is_voiced;

        // Envelope boundary behavior:
        // - Before voiceless stop closure, drop gently instead of holding 0.58 floor
        // - For stops, custom multi-phase envelope handles closure/burst/VOT cleanly
        const float eff_attack = (cur_is_sound && prev_is_sound && !prev_is_stop_voiceless)
                                     ? 4.0f
                                     : target.attack_ms;
        const float eff_release = (cur_is_sound && next_is_sound && !next_is_stop_voiceless)
                                      ? 6.0f
                                      : (next_is_stop_voiceless ? 8.0f : target.release_ms);
        const float eff_sustain = target.sustain_level;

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
        if (prev_is_unvoiced_fric && cur_is_sound && !cur_is_unvoiced_fric) {
            for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                start_state.f_hz[k] = target.f_hz[k];
                start_state.bw_hz[k] = target.bw_hz[k];
            }
        }
        // Post-stop vowel entrance: start from closed F1 + place-specific F2 locus for crisp plosive perception
        if (prev_is_stop && cur_is_sound && !cur_is_stop && raw_target.scale_formants) {
            start_state.f_hz[0] = clampf(235.0f * active_voice_.formant_scale, 150.0f, 600.0f);
            start_state.f_hz[1] = clampf(raw_prev.f2_locus_hz * active_voice_.formant_scale, 400.0f, 3800.0f);
            start_state.frication = 0.0f;
            start_state.aspiration = prev_is_stop_voiceless ? 0.35f : 0.12f;
        }
        // Keep fricative / burst BPF center stationary (no upward sweep chirp)
        if (cur_is_unvoiced_fric || cur_is_stop) {
            start_state.fric_hz = target.fric_hz;
            start_state.fric_bw_hz = target.fric_bw_hz;
        }

        // Phonetic transition durations: crisp stop/nasal/lateral releases without clicks
        float eff_trans_ms = transition_ms;
        if (cur_is_unvoiced_fric || prev_is_unvoiced_fric) {
            if (eff_trans_ms > 12.0f) eff_trans_ms = 12.0f;
        } else if (prev_is_stop) {
            if (eff_trans_ms > 14.0f) eff_trans_ms = 14.0f;
        } else if (cur_is_stop) {
            if (eff_trans_ms > 8.0f) eff_trans_ms = 8.0f;
        } else if (cur_is_lateral) {
            if (eff_trans_ms > 11.0f) eff_trans_ms = 11.0f;
        } else if (prev_is_lateral) {
            if (eff_trans_ms > 14.0f) eff_trans_ms = 14.0f;
        } else if (cur_is_nasal && prev_is_sound) {
            if (eff_trans_ms > 14.0f) eff_trans_ms = 14.0f;
        } else if (prev_is_nasal) {
            if (eff_trans_ms > 13.0f) eff_trans_ms = 13.0f;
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

        // Mode-dependent expressive pitch bend applied strongly on phrase-final sound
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
        const float prev_stress = (cur_is_sound && prev_is_sound && !prev_is_stop_voiceless)
                                      ? clampf(events[e - 1].stress, 0.0f, 1.3f)
                                      : stress;

        // Stop phase boundaries
        const float stop_close_end = cur_is_stop_voiceless
                                         ? (prev_is_sound ? 0.54f : 0.22f)
                                         : (prev_is_sound ? 0.56f : 0.34f);
        const float stop_burst_end = stop_close_end + 0.16f;

        uint32_t i = 0;
        while (i < total_samples) {
            const float pos = static_cast<float>(i) / static_cast<float>(total_samples);
            const float trans_t = (i < trans_samples)
                                      ? (static_cast<float>(i) / static_cast<float>(trans_samples))
                                      : 1.0f;

            const float smooth_t = 0.5f * (1.0f - std::cos(PI_F * trans_t));
            const float cur_stress = lerpf(prev_stress, stress, smooth_t);
            PhonemeTarget frame_goal = target;
            if (prev_is_unvoiced_fric && cur_is_sound && !cur_is_unvoiced_fric && i < trans_samples) {
                frame_goal.fric_hz = start_state.fric_hz;
                frame_goal.fric_bw_hz = start_state.fric_bw_hz;
            }

            if (cur_is_stop_voiceless) {
                // Multi-phase voiceless stop: Occlusion -> Place Burst -> Aspiration / VOT
                const float f2_locus = clampf(raw_target.f2_locus_hz * active_voice_.formant_scale, 400.0f, 3800.0f);
                const float f1_closed = clampf(260.0f * active_voice_.formant_scale, 150.0f, 600.0f);
                if (pos < stop_close_end) {
                    frame_goal.voicing = 0.0f;
                    frame_goal.aspiration = 0.0f;
                    frame_goal.frication = 0.0f;
                } else if (pos < stop_burst_end) {
                    frame_goal.voicing = 0.0f;
                    frame_goal.frication = target.burst_gain;
                    frame_goal.aspiration = 0.28f;
                    frame_goal.f_hz[0] = f1_closed;
                    frame_goal.f_hz[1] = next_is_voiced ? lerpf(f2_locus, next_scaled.f_hz[1], 0.35f) : f2_locus;
                } else {
                    const float vot_span = (1.0f - stop_burst_end > 0.01f) ? (1.0f - stop_burst_end) : 0.01f;
                    const float u_vot = clampf((pos - stop_burst_end) / vot_span, 0.0f, 1.0f);
                    frame_goal.frication = target.burst_gain * 0.40f * (1.0f - clampf(u_vot / 0.45f, 0.0f, 1.0f));
                    if (next_is_voiced) {
                        frame_goal.aspiration = lerpf(0.90f, 0.55f, u_vot);
                        frame_goal.voicing = (u_vot > 0.72f) ? lerpf(0.0f, 0.48f, (u_vot - 0.72f) / 0.28f) : 0.0f;
                        for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                            const float start_f = (k == 0u) ? f1_closed : ((k == 1u) ? f2_locus : target.f_hz[k]);
                            frame_goal.f_hz[k] = lerpf(start_f, next_scaled.f_hz[k], 0.70f * u_vot);
                        }
                    } else {
                        // Word-final voiceless stop release puff (e.g., final /k/ in Music)
                        frame_goal.aspiration = lerpf(0.82f, 0.12f, u_vot);
                        frame_goal.voicing = 0.0f;
                    }
                }
            } else if (cur_is_stop_voiced) {
                // Multi-phase voiced stop: Low Voice Bar -> Voiced Burst -> Immediate Locus Glide
                const float f2_locus = clampf(raw_target.f2_locus_hz * active_voice_.formant_scale, 400.0f, 3800.0f);
                const float f1_bar = clampf(195.0f * active_voice_.formant_scale, 130.0f, 450.0f);
                if (pos < stop_close_end) {
                    frame_goal.voicing = 0.54f;
                    frame_goal.aspiration = 0.02f;
                    frame_goal.frication = 0.0f;
                    frame_goal.f_hz[0] = f1_bar;
                    frame_goal.f_amp[0] = 0.62f;
                    frame_goal.f_amp[1] = 0.06f;
                    frame_goal.f_amp[2] = 0.00f;
                    frame_goal.f_amp[3] = 0.00f;
                    frame_goal.gain = 0.58f;
                } else if (pos < stop_burst_end) {
                    frame_goal.voicing = 0.65f;
                    frame_goal.frication = target.burst_gain;
                    frame_goal.aspiration = 0.22f;
                    frame_goal.f_hz[0] = clampf(240.0f * active_voice_.formant_scale, 150.0f, 550.0f);
                    frame_goal.f_hz[1] = f2_locus;
                    frame_goal.f_amp[0] = 0.72f;
                    frame_goal.f_amp[1] = 0.56f;
                    frame_goal.f_amp[2] = 0.24f;
                    frame_goal.f_amp[3] = 0.08f;
                    frame_goal.gain = 0.88f;
                } else {
                    const float rel_span = (1.0f - stop_burst_end > 0.01f) ? (1.0f - stop_burst_end) : 0.01f;
                    const float u_rel = clampf((pos - stop_burst_end) / rel_span, 0.0f, 1.0f);
                    frame_goal.frication = target.burst_gain * 0.25f * (1.0f - clampf(u_rel / 0.40f, 0.0f, 1.0f));
                    frame_goal.aspiration = lerpf(0.20f, 0.05f, u_rel);
                    frame_goal.voicing = lerpf(0.70f, 0.98f, u_rel);
                    frame_goal.gain = lerpf(0.86f, 0.94f, u_rel);
                    if (next_is_voiced) {
                        for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                            const float start_f = (k == 0u) ? clampf(240.0f * active_voice_.formant_scale, 150.0f, 550.0f)
                                                            : ((k == 1u) ? f2_locus : target.f_hz[k]);
                            frame_goal.f_hz[k] = lerpf(start_f, next_scaled.f_hz[k], 0.65f * u_rel);
                            frame_goal.f_amp[k] = lerpf(target.f_amp[k], next_scaled.f_amp[k], 0.65f * u_rel);
                        }
                    }
                }
            } else if (is_diphthong) {
                // Continuous diphthong glide over pos in [0.16, 0.88]
                const float glide_u = clampf((pos - 0.16f) / 0.72f, 0.0f, 1.0f);
                const float glide_t = 0.5f * (1.0f - std::cos(PI_F * glide_u));
                frame_goal = lerp_target(target, end_target, glide_t);
            } else if (is_coart_h) {
                // Keep /h/ genuinely aspirate through 80%, then initiate vowel voicing smoothly
                const float breath_u = clampf((pos - 0.80f) / 0.20f, 0.0f, 1.0f);
                frame_goal.voicing = lerpf(0.0f, 0.28f, breath_u);
            } else if (is_intervocalic_l && pos > 0.62f) {
                // Hold real lateral constriction for 62%, then crisp lateral release over final 38%
                const float rel_u = clampf((pos - 0.62f) / 0.38f, 0.0f, 1.0f);
                const float rel_t = 0.5f * (1.0f - std::cos(PI_F * rel_u));
                for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                    frame_goal.f_hz[k] = lerpf(target.f_hz[k], next_scaled.f_hz[k], 0.42f * rel_t);
                }
                frame_goal.gain = lerpf(target.gain, 0.90f, rel_t);
            } else if (cur_is_nasal && next_is_voiced && pos > 0.74f) {
                // Crisp pre-release nasal-to-oral transition in final 26%
                const float rel_u = clampf((pos - 0.74f) / 0.26f, 0.0f, 1.0f);
                const float rel_t = 0.5f * (1.0f - std::cos(PI_F * rel_u));
                for (size_t k = 0; k < NUM_FORMANTS; ++k) {
                    frame_goal.f_hz[k] = lerpf(target.f_hz[k], next_scaled.f_hz[k], 0.25f * rel_t);
                }
            } else if (cur_is_glide && next_is_voiced && pos > 0.20f) {
                // Dynamic glide (/w/, /j/) smoothly gliding from onset locus into following vowel
                const float g_u = clampf((pos - 0.20f) / 0.80f, 0.0f, 1.0f);
                const float g_t = 0.5f * (1.0f - std::cos(PI_F * g_u));
                frame_goal = lerp_target(target, next_scaled, 0.85f * g_t);
            }

            if (cur_is_stop) {
                // Stop stage updates follow articulatory stages briskly without 24ms smear
                if (pos < stop_close_end && prev_is_sound && i < trans_samples) {
                    cur_state_ = lerp_target(start_state, frame_goal, smooth_t);
                } else {
                    cur_state_ = frame_goal;
                }
            } else {
                cur_state_ = lerp_target(start_state, frame_goal, smooth_t);
            }
            update_filters_from_state(cur_state_);

            const float target_pitch = lerpf(pitch_start, pitch_end, pos);
            cur_pitch_hz_ = lerpf(cur_pitch_hz_, target_pitch, 0.35f);

            const uint32_t block_len = ((total_samples - i) < CONTROL_BLOCK_SIZE)
                                           ? (total_samples - i)
                                           : static_cast<uint32_t>(CONTROL_BLOCK_SIZE);

            for (uint32_t b = 0; b < block_len; ++b) {
                const float p_samp = static_cast<float>(i) / static_cast<float>(total_samples);
                float env_val = env_.next();

                if (cur_is_stop_voiceless) {
                    // Multi-phase voiceless stop envelope: smooth closure fade -> zero occlusion -> crisp burst -> VOT
                    if (p_samp < stop_close_end) {
                        if (prev_is_sound && i < trans_samples) {
                            const float fade_t = static_cast<float>(i) / static_cast<float>(trans_samples);
                            env_val = 0.35f * 0.5f * (1.0f + std::cos(PI_F * fade_t));
                        } else {
                            env_val = 0.0f;
                        }
                    } else if (p_samp < stop_burst_end) {
                        const float b_u = (p_samp - stop_close_end) / 0.16f;
                        const float b_att = clampf(b_u / 0.16f, 0.0f, 1.0f); // ~1.8 ms snap attack
                        env_val = 0.5f * (1.0f - std::cos(PI_F * b_att));
                    } else {
                        const float vot_span = (1.0f - stop_burst_end > 0.01f) ? (1.0f - stop_burst_end) : 0.01f;
                        const float u_vot = clampf((p_samp - stop_burst_end) / vot_span, 0.0f, 1.0f);
                        env_val = next_is_voiced ? 0.92f : 0.5f * (1.0f + std::cos(PI_F * u_vot));
                    }
                } else if (cur_is_stop_voiced) {
                    if (p_samp < stop_close_end) {
                        const float c_att = (prev_is_sound) ? 1.0f : clampf(p_samp / 0.12f, 0.0f, 1.0f);
                        env_val = 0.85f * 0.5f * (1.0f - std::cos(PI_F * c_att));
                    } else if (p_samp < stop_burst_end) {
                        const float b_u = (p_samp - stop_close_end) / 0.16f;
                        const float b_att = clampf(b_u / 0.16f, 0.0f, 1.0f);
                        env_val = lerpf(0.75f, 1.00f, 0.5f * (1.0f - std::cos(PI_F * b_att)));
                    } else {
                        env_val = next_is_voiced ? 0.95f : 0.5f * (1.0f + std::cos(PI_F * clampf((p_samp - stop_burst_end) / (1.0f - stop_burst_end), 0.0f, 1.0f)));
                    }
                } else {
                    float head_blend = 0.0f;
                    if (cur_is_sound && prev_is_sound && !prev_is_stop_voiceless && i < trans_samples) {
                        const float head_t = static_cast<float>(i) / static_cast<float>(trans_samples);
                        head_blend = 0.5f * (1.0f + std::cos(PI_F * head_t));
                    }

                    float tail_blend = 0.0f;
                    if (cur_is_sound && next_is_sound && !next_is_stop_voiceless && i >= tail_start) {
                        const uint32_t tail_len = total_samples - tail_start;
                        const float tail_t = (tail_len > 1u)
                                                 ? (static_cast<float>(i - tail_start) /
                                                    static_cast<float>(tail_len - 1u))
                                                 : 1.0f;
                        tail_blend = 0.5f * (1.0f - std::cos(PI_F * tail_t));
                    }

                    const float edge_blend = (head_blend > tail_blend) ? head_blend : tail_blend;
                    if (edge_blend > 0.0f) {
                        const float min_floor = is_intervocalic_l ? 0.64f : 0.58f;
                        const float floor_env = min_floor + (1.0f - min_floor) * env_val;
                        env_val = lerpf(env_val, floor_env, edge_blend);
                    }
                }

                float sample_f = 0.0f;
                if (ev.phoneme == PhonemeId::Silence || (cur_is_stop_voiceless && env_val <= 1e-5f)) {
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
