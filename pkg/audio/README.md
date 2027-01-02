# audio

Pure-Blood zero-allocation studio DSP, synthesizer racks, score DSL, and objective audio QA.

## Offline mix edits

Start with `let mix = score.bounce_raw(kit)`, `let mix = track.to_buffer()` (consumes
the track), or `let mix = audio.decode_wav(bytes)?`. All three give you a stereo
`audio.Buffer` with public interleaved `samples`. Apply passes in playback order:

```blood
let grid = audio.BeatGrid.new(120.0)
mix.filter(.HighPass, 45.0)
mix.filter(.HighShelf { gain_db: -3.0 }, 6000.0)
mix.apply_gain([
    audio.GainKey { at_ns: 0, gain_db: 2.4 },
    audio.GainKey { at_ns: grid.beat_ns(), gain_db: -9.0 },
    audio.GainKey { at_ns: grid.bar_ns(), gain_db: -9.0 },
    audio.GainKey { at_ns: grid.bar_ns() + grid.step_ns(), gain_db: 2.4 },
])?
mix.echo(grid.beat_ns() / 2, 0.35, 0.4)
let out = audio.master_buffer_lufs(mix, -16.0, -1.0)
```

The gain curve is authored in dB; a single key gives a constant lift. Move it after
`echo` to duck the repeats too. Each pass starts cold and preserves duration. Leave
silence in the source for tails. Echo repeats stay on their own channel; the studio
`PingPongDelay` uses cross-feedback and a fixed 48 kHz clock. Filter cutoffs clamp
to 12 Hz–42% of the DSP rate (8–768 kHz). Allow headroom for boosts and feedback.
These passes preserve ordinary levels above unity. Gain and echo replace nonfinite
results with zero, including overflow in the feedback path. To protect recursive
filter state, filters treat nonfinite input as silence and bound input to ±1e18.
Bypassed passes leave samples untouched.

Master once after the effects. For limiting alone, `audio.apply_true_peak_limiter`
takes separate input and preallocated output (at least as many samples), sample
rate, linear drive and linear ceiling. Its 4× detector and 192-frame lookahead
estimate intersample peaks; the lookahead duration varies with rate. The raw pass
doesn't remeasure or trim overshoot. `master_buffer_lufs` does both and also targets
loudness. Check `audio.measure_lufs(out.samples, out.sample_rate).true_peak_dbtp`
again after resampling or lossy encoding, which can introduce new peaks.

## Package layout

- **Capabilities:** `caps: []` (no `std.sys.Fs`). WAV encoding and decoding run in memory. Callers
  write bytes via `std.sys.Fs.write`. The render kernel uses no C FFI or warm heap allocations.
- **Layout:**
  - `core/` — sample buffers, polyphase Blackman-sinc resampling (`PolyphaseResampler`, stateful streaming `MonoResampler`) and bandlimited sinc sampling (`resample.blood`), mono/stereo 16/24-bit PCM and 32-bit IEEE float WAV encoding (plus byte-preserving arbitrary-channel interleaved 16-bit PCM via `encode_wav_pcm16` without float conversion or dither) plus 8/16/24/32-bit PCM and 32-bit float WAV decoding (mono fold-down for multichannel via `decode_wav_mono`), fast trig/exp math and 1% settling-time / exponential time-constant helpers (`settle_s_to_tau_ms`, `tau_ms_to_settle_s`, `tau_ms_coeff`), radix-2 FFT (including checked variants and `fft_radix2_shape_ok`) and Hann window, groove grids, harmony/scales, Foley-to-beat sync (`measure_transient_offset_s`, `schedule_delay_ms`), fixed-capacity power-of-two mono PCM ring buffer (`ring.blood`: `Ring`)
  - `dsp/` — oscillators, filters (SVF, 4-stage nonlinear ZDF `LadderFilter` & 2x oversampled `Ladder2x`, LR8 mono-bass, HP4, with defaulted `sr_hz` sample-rate parameters), 2x/4x oversampled tape saturation (`TapeSaturator`, `TapeSaturator4x`), uniform partitioned-FFT convolution (`convolve.blood`: `Convolver`, `StereoConvolver` including true-stereo `LL/LR/RL/RR`), 16-voice polyphonic virtual-analog synth (`analog_poly.blood`, `analog_presets.blood`: `AnalogPolySynth`, `AnalogPolyVoice`, `AnalogPatch` with `moog_lead_or_bass`, `cs80_brass_pad`, `juno_strings`, `horror_drone`), 3-phase ensemble chorus and stereo tape wow/flutter (`modfx.blood`: `EnsembleChorus`, `TapeDrift`), 24-voice FM with pitch glide, sustain/gate release, configurable sample rate, custom operator ratios/levels/mod index, and per-operator ADSR (`FmVoice`, `FmPatch`, `FmOpEnv`), 3-band and 5-formant SATB vocal choir (`FormantFilter`, `VocalVoice`, `VoicePart`, `FormantShape5`), `< 1 cent` Karplus-Strong plucked string (`PluckVoice`), 8-bit NES/GameBoy chiptune (`ChipOsc`, `ChipVoice`), Reese with explicit `release` and configurable sample rate (`ReeseBass`), 2x oversampled `BraamHorn` (with key-tracking, dynamic bell flare, and breath/lip-buzz onset), 6-voice / 10 s `SwellBank` (with `add_from_buffer`), 16-mode modal resonators (including inharmonic cathedral `Bell`), 4-voice polyphonic CinemaDrum, orthogonal FDN reverb with configurable input HPF, 12-tap stereo early reflections, and passive 2-band LF/HF damping, `GritFx` (decimator/bitcrusher/tape/2-tap chorus), dynamics/limiting, automation, DC-removed chunk level metrics (`ChunkMetrics`, `measure_chunk`, `level_db`), pitch tools (`YinDetector`, TD-PSOLA `psola_shift`, phase-locked STFT `phase_vocoder_stretch` / `phase_vocoder_pitch_shift`), offline mouth de-clicker (`declick.blood`: `declick`, `DeclickStrength`), Silero-compatible VAD hysteresis and live endpointing (`vad.blood`: `VadParams`, `vad_probs_to_segments`, `LiveVadEndpoint`), and adaptive noise-floor pause segmentation (`pause.blood`: `SpeechFrames`, `SpeechFramer`, `PauseSegmenter`)
  - `score/` — declarative `Score`, `Rack`, typed `*Spec` DSL (`VocalSpec`, `PluckSpec`, `ChipSpec`, `BoomSpec`, `GlassSpec`, `ModalSpec`, `GritSpec`), offline, stem-separated (`StemBuffer`, `Score.bounce_stems`), and seamless-loop bounces (`LoopSpec`, `bounce_loop`, `master_loop`)
  - `verify/` — multi-rate BS.1770-4 LUFS, true-peak, LRA, spectral balance, click/seam QA; silent critic (`analyze_critic`: per-bar 20–50 Hz spread, bar-lag spectral-envelope correlation, `> 15 dB` sharp transients, `attack_loss_db`)
  - `tests/` — zero-allocation and DSP invariants; vocoder, Foley-sync and critic checks against real control signals (`tests/signals.blood`)
