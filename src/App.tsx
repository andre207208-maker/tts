import React, { useEffect, useRef, useState } from 'react';
import { Download, Pause, Play, RotateCcw, Volume2 } from 'lucide-react';

interface SegmentMarker {
  label: string;
  detail: string;
  startSec: number;
  endSec: number;
}

interface AudioTrack {
  id: 'phonemes' | 'emotions';
  title: string;
  filename: string;
  url: string;
  subtitle: string;
  samples: number;
  durationSec: number;
  peakInt16: number;
  rms: number;
  segments: SegmentMarker[];
}

const TRACKS: AudioTrack[] = [
  {
    id: 'phonemes',
    title: 'Phase 1 Phoneme Primitives & Coarticulation',
    filename: 'edith_phase1_phonemes.wav',
    url: '/audio/edith_phase1_phonemes.wav',
    subtitle: 'Three vowels (/a/, /i/, /u/), voiced /z/, unvoiced /s/, and coarticulated phrases (ma-i-su, he-lo).',
    samples: 84116,
    durationSec: 3.81,
    peakInt16: 15286,
    rms: 0.0823,
    segments: [
      { label: 'Vowel /a/', detail: 'F1=730 · F2=1120 Hz', startSec: 0.12, endSec: 0.36 },
      { label: 'Vowel /i/', detail: 'F1=290 · F2=2260 Hz', startSec: 0.50, endSec: 0.74 },
      { label: 'Vowel /u/', detail: 'F1=310 · F2=820 Hz', startSec: 0.88, endSec: 1.12 },
      { label: 'Voiced /z/', detail: 'Glottal + 4.9 kHz frication', startSec: 1.32, endSec: 1.54 },
      { label: 'Unvoiced /s/', detail: 'Xorshift32 + 5.5 kHz BPF', startSec: 1.70, endSec: 1.90 },
      { label: 'Seq: ma-i-su', detail: '28 ms cosine coarticulation', startSec: 2.14, endSec: 2.91 },
      { label: 'Seq: he-lo', detail: 'Aspiration + liquid glide', startSec: 3.09, endSec: 3.66 },
    ],
  },
  {
    id: 'emotions',
    title: 'EDITH_VOICE_V1 Emotion Modes & Pitch Sweep',
    filename: 'edith_phase1_emotions.wav',
    url: '/audio/edith_phase1_emotions.wav',
    subtitle: 'Phrase /h-e-l-i/ across Normal, Happy, Sleepy, Sad, Excited, plus 3-step pitch variation.',
    samples: 130346,
    durationSec: 5.91,
    peakInt16: 14939,
    rms: 0.0762,
    segments: [
      { label: 'Normal', detail: '272.0 Hz · 1.00x speed', startSec: 0.10, endSec: 0.60 },
      { label: 'Happy', detail: '301.5 Hz · 1.10x speed', startSec: 0.90, endSec: 1.40 },
      { label: 'Sleepy', detail: '228.5 Hz · 0.72x speed', startSec: 1.75, endSec: 2.48 },
      { label: 'Sad', detail: '242.1 Hz · 0.82x speed', startSec: 2.86, endSec: 3.52 },
      { label: 'Excited', detail: '322.6 Hz · 1.24x speed', startSec: 3.92, endSec: 4.35 },
      { label: 'Pitch Sweep', detail: '215 Hz · 272 Hz · 345 Hz', startSec: 4.55, endSec: 5.80 },
    ],
  },
];

const VOICE_PARAMS = [
  { key: 'pitch', value: '272.0 Hz', note: 'Base glottal f0' },
  { key: 'speed', value: '1.00 x', note: 'Tempo multiplier' },
  { key: 'formant_scale', value: '1.22 x', note: 'Compact vocal tract' },
  { key: 'breathiness', value: '0.08', note: 'Shaped aspiration mix' },
  { key: 'brightness', value: '0.58', note: 'Tilt + F3/F4 presence' },
  { key: 'emotion_level', value: '0.55', note: 'Vibrato & pitch contour' },
];

const MEMORY_METRICS = [
  { label: 'Engine Instance', value: '344', unit: 'bytes' },
  { label: 'Voice Profile', value: '24', unit: 'bytes' },
  { label: 'Phoneme Event', value: '20', unit: 'bytes' },
  { label: 'I2S Stream Chunk', value: '512', unit: 'bytes (256 samp)' },
];

export default function App() {
  const [activeTrackId, setActiveTrackId] = useState<'phonemes' | 'emotions'>('phonemes');
  const [isPlaying, setIsPlaying] = useState(false);
  const [currentTime, setCurrentTime] = useState(0);
  const [duration, setDuration] = useState(TRACKS[0].durationSec);
  const [loadError, setLoadError] = useState<string | null>(null);
  const [waveformPeaks, setWaveformPeaks] = useState<number[]>([]);

  const audioRef = useRef<HTMLAudioElement | null>(null);
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const rafRef = useRef<number | null>(null);

  const activeTrack = TRACKS.find((t) => t.id === activeTrackId) ?? TRACKS[0];

  // Decode actual C++ WAV bytes to extract accurate waveform peaks for the canvas
  useEffect(() => {
    let cancelled = false;
    setLoadError(null);
    setIsPlaying(false);
    setCurrentTime(0);

    async function decodeWav() {
      try {
        const res = await fetch(activeTrack.url);
        if (!res.ok) {
          throw new Error(`HTTP ${res.status}`);
        }
        const buf = await res.arrayBuffer();
        const AudioCtx = window.AudioContext || (window as unknown as { webkitAudioContext: typeof AudioContext }).webkitAudioContext;
        const ctx = new AudioCtx();
        const decoded = await ctx.decodeAudioData(buf);
        const channel = decoded.getChannelData(0);
        const bucketCount = 220;
        const step = Math.max(1, Math.floor(channel.length / bucketCount));
        const peaks: number[] = [];

        for (let i = 0; i < bucketCount; i++) {
          const start = i * step;
          const end = Math.min(channel.length, start + step);
          let maxAbs = 0;
          for (let j = start; j < end; j++) {
            const v = Math.abs(channel[j]);
            if (v > maxAbs) maxAbs = v;
          }
          peaks.push(maxAbs);
        }

        if (!cancelled) {
          setWaveformPeaks(peaks);
          setDuration(decoded.duration);
        }
        await ctx.close();
      } catch (err) {
        if (!cancelled) {
          setLoadError(err instanceof Error ? err.message : 'Unable to decode WAV file');
        }
      }
    }

    decodeWav();
    return () => {
      cancelled = true;
    };
  }, [activeTrack.url]);

  // Keep playhead synchronized smoothly during playback
  useEffect(() => {
    const tick = () => {
      if (audioRef.current) {
        setCurrentTime(audioRef.current.currentTime);
      }
      if (isPlaying) {
        rafRef.current = requestAnimationFrame(tick);
      }
    };

    if (isPlaying) {
      rafRef.current = requestAnimationFrame(tick);
    }
    return () => {
      if (rafRef.current !== null) {
        cancelAnimationFrame(rafRef.current);
      }
    };
  }, [isPlaying]);

  // Draw waveform canvas
  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;

    const dpr = window.devicePixelRatio || 1;
    const width = canvas.clientWidth;
    const height = canvas.clientHeight;
    canvas.width = Math.floor(width * dpr);
    canvas.height = Math.floor(height * dpr);
    ctx.scale(dpr, dpr);

    ctx.fillStyle = '#0B0F17';
    ctx.fillRect(0, 0, width, height);

    // Subtle horizontal centerline and dB gridlines
    ctx.strokeStyle = '#1E293B';
    ctx.lineWidth = 1;
    [0.25, 0.5, 0.75].forEach((ratio) => {
      ctx.beginPath();
      ctx.moveTo(0, height * ratio);
      ctx.lineTo(width, height * ratio);
      ctx.stroke();
    });

    const playRatio = duration > 0 ? Math.min(1, currentTime / duration) : 0;

    if (waveformPeaks.length > 0) {
      const barWidth = width / waveformPeaks.length;
      const midY = height / 2;
      const maxBarH = height * 0.82;

      waveformPeaks.forEach((peak, idx) => {
        const x = idx * barWidth;
        const barRatio = idx / waveformPeaks.length;
        const h = Math.max(2, peak * maxBarH);
        ctx.fillStyle = barRatio <= playRatio ? '#06B6D4' : '#334155';
        ctx.fillRect(x + 0.5, midY - h / 2, Math.max(1.5, barWidth - 1.5), h);
      });
    }

    // Playhead line
    const playX = playRatio * width;
    ctx.strokeStyle = '#E2E8F0';
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    ctx.moveTo(playX, 0);
    ctx.lineTo(playX, height);
    ctx.stroke();
  }, [waveformPeaks, currentTime, duration]);

  const togglePlay = async () => {
    const el = audioRef.current;
    if (!el) return;
    if (isPlaying) {
      el.pause();
      setIsPlaying(false);
    } else {
      try {
        await el.play();
        setIsPlaying(true);
      } catch {
        setIsPlaying(false);
      }
    }
  };

  const resetPlayback = () => {
    const el = audioRef.current;
    if (!el) return;
    el.pause();
    el.currentTime = 0;
    setCurrentTime(0);
    setIsPlaying(false);
  };

  const seekTo = async (sec: number) => {
    const el = audioRef.current;
    if (!el) return;
    el.currentTime = Math.max(0, Math.min(duration, sec));
    setCurrentTime(el.currentTime);
    try {
      await el.play();
      setIsPlaying(true);
    } catch {
      setIsPlaying(false);
    }
  };

  const handleCanvasClick = (e: React.MouseEvent<HTMLCanvasElement>) => {
    const rect = e.currentTarget.getBoundingClientRect();
    const ratio = Math.max(0, Math.min(1, (e.clientX - rect.left) / rect.width));
    void seekTo(ratio * duration);
  };

  return (
    <div className="min-h-screen bg-[#07090E] text-slate-100">
      {/* 3-Zone Top Bar Contract */}
      <header className="border-b border-slate-800 bg-[#0B0F17]">
        <div className="mx-auto flex max-w-6xl items-center justify-between gap-8 px-6 py-4">
          <a href="#top" className="text-base font-semibold tracking-tight text-slate-100 whitespace-nowrap shrink-0">
            EDITH MicroTTS
          </a>

          <nav className="hidden md:flex items-center gap-6 text-sm font-medium text-slate-400">
            <a href="#audition" className="hover:text-slate-100 transition-colors whitespace-nowrap shrink-0">
              WAV Audition
            </a>
            <a href="#voice-identity" className="hover:text-slate-100 transition-colors whitespace-nowrap shrink-0">
              Voice Profile
            </a>
            <a href="#memory" className="hover:text-slate-100 transition-colors whitespace-nowrap shrink-0">
              RAM Footprint
            </a>
          </nav>

          <div className="flex items-center gap-3 shrink-0">
            <a
              href={activeTrack.url}
              download={activeTrack.filename}
              className="inline-flex items-center gap-2 rounded-md bg-cyan-500 px-4 py-2 text-xs font-semibold text-slate-950 hover:bg-cyan-400 transition-colors whitespace-nowrap shrink-0"
            >
              <Download className="h-3.5 w-3.5" />
              Download WAV
            </a>
          </div>
        </div>
      </header>

      <main id="top" className="mx-auto max-w-6xl px-6 py-10 space-y-10">
        {/* Hero Header */}
        <section className="flex flex-col gap-3 border-b border-slate-800/80 pb-8">
          <div className="flex flex-wrap items-center gap-2 text-xs font-mono text-slate-400">
            <span>Phase 1 Prototype</span>
            <span aria-hidden="true">·</span>
            <span>22,050 Hz Mono</span>
            <span aria-hidden="true">·</span>
            <span>16-bit PCM WAV</span>
            <span aria-hidden="true">·</span>
            <span>Zero Heap DSP</span>
          </div>
          <h1 className="max-w-3xl text-3xl font-semibold tracking-tight text-slate-50 text-balance">
            Original Mathematical Voice Engine for ESP32-WROOM-32
          </h1>
          <p className="max-w-2xl text-sm leading-relaxed text-slate-400">
            Compiled directly from the C++17 formant synthesizer (`g++ -std=c++17`). Audition the generated PCM WAV files below, jump directly to phoneme or emotion segments, and inspect the static memory footprint.
          </p>
        </section>

        {/* Audition Stage */}
        <section id="audition" className="grid grid-cols-1 gap-6 lg:grid-cols-12">
          {/* Left Column: Track Selector & Segment Jumpers */}
          <div className="lg:col-span-4 space-y-4">
            <div className="rounded-lg border border-slate-800 bg-[#111827] p-4 space-y-3">
              <h2 className="text-xs font-mono uppercase tracking-wider text-slate-400">
                Generated WAV Outputs
              </h2>
              <div className="space-y-2">
                {TRACKS.map((track) => {
                  const active = track.id === activeTrackId;
                  return (
                    <button
                      key={track.id}
                      onClick={() => setActiveTrackId(track.id)}
                      className={`w-full rounded-md border p-3 text-left transition-colors ${
                        active
                          ? 'border-cyan-500/70 bg-cyan-500/10 text-slate-50'
                          : 'border-slate-800 bg-[#0B0F17] text-slate-300 hover:border-slate-700'
                      }`}
                    >
                      <div className="text-sm font-semibold">{track.title}</div>
                      <div className="mt-1 flex items-center gap-2 text-xs font-mono tabular-nums text-slate-400">
                        <span>{track.durationSec.toFixed(2)} s</span>
                        <span aria-hidden="true">·</span>
                        <span>{track.samples.toLocaleString()} samp</span>
                      </div>
                    </button>
                  );
                })}
              </div>
            </div>

            <div className="rounded-lg border border-slate-800 bg-[#111827] p-4 space-y-3">
              <h2 className="text-xs font-mono uppercase tracking-wider text-slate-400">
                Segment Markers (Click to Seek)
              </h2>
              <div className="divide-y divide-slate-800/80">
                {activeTrack.segments.map((seg) => {
                  const isCurrent = currentTime >= seg.startSec && currentTime <= seg.endSec;
                  return (
                    <button
                      key={seg.label}
                      onClick={() => void seekTo(seg.startSec)}
                      className={`flex w-full items-center justify-between py-2.5 px-2 text-left transition-colors rounded ${
                        isCurrent ? 'bg-cyan-500/10 text-cyan-300' : 'hover:bg-slate-800/50 text-slate-200'
                      }`}
                    >
                      <div>
                        <div className="text-xs font-semibold">{seg.label}</div>
                        <div className="text-[11px] font-mono text-slate-400">{seg.detail}</div>
                      </div>
                      <div className="text-xs font-mono tabular-nums text-slate-400">
                        {seg.startSec.toFixed(2)}s
                      </div>
                    </button>
                  );
                })}
              </div>
            </div>
          </div>

          {/* Right Column: Oscilloscope & Transport */}
          <div className="lg:col-span-8 rounded-lg border border-slate-800 bg-[#111827] p-6 flex flex-col justify-between space-y-6">
            <div className="space-y-2">
              <div className="flex flex-wrap items-center justify-between gap-4">
                <h2 className="text-lg font-semibold text-slate-50">{activeTrack.title}</h2>
                <span className="text-xs font-mono tabular-nums text-cyan-400">
                  {activeTrack.filename}
                </span>
              </div>
              <p className="text-sm text-slate-400">{activeTrack.subtitle}</p>
            </div>

            <div className="space-y-3">
              <div className="relative overflow-hidden rounded-md border border-slate-800 bg-[#0B0F17]">
                <canvas
                  ref={canvasRef}
                  onClick={handleCanvasClick}
                  className="h-52 w-full cursor-crosshair block"
                />
                {loadError && (
                  <div className="absolute inset-0 flex items-center justify-center bg-slate-950/90 text-xs font-mono text-rose-400">
                    Failed to load WAV: {loadError}
                  </div>
                )}
              </div>

              <div className="flex flex-wrap items-center justify-between gap-4">
                <div className="flex items-center gap-3">
                  <button
                    onClick={() => void togglePlay()}
                    className="inline-flex items-center gap-2 rounded-md bg-cyan-500 px-4 py-2 text-xs font-semibold text-slate-950 hover:bg-cyan-400 transition-colors whitespace-nowrap shrink-0"
                  >
                    {isPlaying ? <Pause className="h-4 w-4" /> : <Play className="h-4 w-4" />}
                    {isPlaying ? 'Pause' : 'Play WAV'}
                  </button>
                  <button
                    onClick={resetPlayback}
                    className="inline-flex items-center gap-2 rounded-md border border-slate-700 bg-[#0B0F17] px-3 py-2 text-xs font-medium text-slate-200 hover:border-slate-600 transition-colors whitespace-nowrap shrink-0"
                  >
                    <RotateCcw className="h-3.5 w-3.5" />
                    Reset
                  </button>
                </div>

                <div className="flex items-center gap-4 text-xs font-mono tabular-nums text-slate-300">
                  <span className="inline-flex items-center gap-1.5 text-slate-400">
                    <Volume2 className="h-3.5 w-3.5" />
                    Peak {activeTrack.peakInt16} / 32767
                  </span>
                  <span>
                    {currentTime.toFixed(2)}s / {duration.toFixed(2)}s
                  </span>
                </div>
              </div>
            </div>

            <div className="grid grid-cols-2 gap-4 border-t border-slate-800 pt-5 sm:grid-cols-4">
              <div>
                <div className="text-[11px] font-mono uppercase tracking-wider text-slate-400">Sample Rate</div>
                <div className="mt-1 text-lg font-mono font-semibold tabular-nums text-slate-100">22,050 Hz</div>
              </div>
              <div>
                <div className="text-[11px] font-mono uppercase tracking-wider text-slate-400">RMS Level</div>
                <div className="mt-1 text-lg font-mono font-semibold tabular-nums text-slate-100">
                  {activeTrack.rms.toFixed(4)}
                </div>
              </div>
              <div>
                <div className="text-[11px] font-mono uppercase tracking-wider text-slate-400">Clipped Samples</div>
                <div className="mt-1 text-lg font-mono font-semibold tabular-nums text-emerald-400">0</div>
              </div>
              <div>
                <div className="text-[11px] font-mono uppercase tracking-wider text-slate-400">Format</div>
                <div className="mt-1 text-lg font-mono font-semibold tabular-nums text-slate-100">16-bit PCM</div>
              </div>
            </div>

            <audio
              ref={audioRef}
              src={activeTrack.url}
              onEnded={() => setIsPlaying(false)}
              onPause={() => setIsPlaying(false)}
              onPlay={() => setIsPlaying(true)}
            />
          </div>
        </section>

        {/* Voice Identity & Memory Footprint */}
        <section className="grid grid-cols-1 gap-6 lg:grid-cols-2">
          <div id="voice-identity" className="rounded-lg border border-slate-800 bg-[#111827] p-6 space-y-4">
            <h2 className="text-base font-semibold text-slate-100">EDITH_VOICE_V1 Default Parameters</h2>
            <div className="divide-y divide-slate-800">
              {VOICE_PARAMS.map((param) => (
                <div key={param.key} className="flex items-center justify-between py-2.5 text-sm">
                  <div>
                    <span className="font-mono text-cyan-400">{param.key}</span>
                    <span className="ml-3 text-xs text-slate-400">{param.note}</span>
                  </div>
                  <span className="font-mono font-semibold tabular-nums text-slate-100">{param.value}</span>
                </div>
              ))}
            </div>
          </div>

          <div id="memory" className="rounded-lg border border-slate-800 bg-[#111827] p-6 space-y-4">
            <h2 className="text-base font-semibold text-slate-100">Measured C++17 Static Footprint</h2>
            <p className="text-xs leading-relaxed text-slate-400">
              Measured on host binary via sizeof(). Core DSP modules allocate zero heap memory and avoid double-precision math for ESP32-WROOM-32 compatibility.
            </p>
            <div className="grid grid-cols-2 gap-4 pt-1">
              {MEMORY_METRICS.map((m) => (
                <div key={m.label} className="rounded-md border border-slate-800 bg-[#0B0F17] p-4">
                  <div className="text-[11px] font-mono uppercase tracking-wider text-slate-400">{m.label}</div>
                  <div className="mt-1 text-2xl font-mono font-semibold tabular-nums text-slate-100">
                    {m.value}
                    <span className="ml-1.5 text-xs font-normal text-slate-400">{m.unit}</span>
                  </div>
                </div>
              ))}
            </div>
          </div>
        </section>
      </main>
    </div>
  );
}
