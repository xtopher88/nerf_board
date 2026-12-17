# audio: sound to the MAX98357A

I2S to the MAX98357A amplifier, the amplifier on/off order, a small mixer, tones and WAV files.
Plan: `docs/firmware-plan.md` sections 4 (flash writes stall sound) and 7 (sound).

**Runs on the revision B board.** The board's features were checked with it in December 2026. The list under "Check on hardware" was written before the boards were built. Which of its detailed measurements have been done is not recorded here.

## How it works

- One I2S channel (I2S0, master) sends 16-bit Philips-format stereo to the amplifier. BCLK GPIO17, LRCLK GPIO8,
  DOUT GPIO16. No MCLK. BCLK is 32 x the sample rate (705.6 kHz at 22050 Hz).
- **The amplifier plays the left channel** (AMP_SD high). The mixer writes each sample to the left slot and 0 to
  the right slot.
- A task on core 1 (priority 20) mixes up to 4 voices into one DMA buffer at a time and writes it to I2S. The mixer,
  the voice table, the sine table and the mix buffers are in internal RAM. WAV clips are in PSRAM.
- When all 4 voices are busy, a new sound replaces the oldest.
- An underrun (a DMA buffer the task did not refill in time) plays silence, not a repeat. The I2S interrupt is
  IRAM-safe (`CONFIG_I2S_ISR_IRAM_SAFE`), so this also holds while the flash is written. Underruns are counted.

### Amplifier order (no pop)

- **On:** start I2S sending silence, wait for the first buffer to go out, raise AMP_SD, send silence for the wake
  time (`CONFIG_NERF_AUDIO_AMP_WAKE_MS`, 2 ms, rounded up to whole buffers), then sound.
- **Off:** fade every voice out (5 ms), send silence until the whole DMA ring is silent, lower AMP_SD, send one more
  silent buffer, then stop I2S.
- The amplifier turns off after 3 s with no sound (`CONFIG_NERF_AUDIO_IDLE_OFF_MS`).
- `audio::off()` does the off order at once and waits for it (about 20 ms, at most 100 ms). It is meant for the
  power manager's shutdown hook. If the audio task does not answer, it forces AMP_SD low.
- AMP_SD is driven low in `init()` before anything else.

### Flash writes

`audio` registers a `flash_pause` hook. When a flash write starts, the hook asks the task to fade out, turn the
amplifier off and stop I2S, and waits for that (at most 50 ms). The sounds are dropped, not resumed. While the
flash is written, every new sound is refused with `ESP_ERR_INVALID_STATE`, and `beep()` does nothing. After the
write, the next sound starts normally.

### Sounds

- **Tones:** sine from a 256-point table with interpolation, 5 ms fade in and out. `sweep()` glides exponentially.
- **WAV files:** `play_file()` loads the whole file into PSRAM, converts it to 16-bit mono at the output rate, and
  plays it. It blocks the caller while it loads. It accepts PCM 8-bit or 16-bit, and 4-bit IMA ADPCM, mono or stereo
  (downmixed as (L+R)/2), 4000 to 96000 Hz. Other rates are resampled by linear interpolation. Downsampling has no
  filter, so convert files to 22050 Hz on the PC for the best sound. A clip may be at most 2 MB after conversion
  (about 47 s at 22050 Hz, `CONFIG_NERF_AUDIO_MAX_CLIP_KB`), whatever the file's format. Clips get a 1 ms fade at
  both ends.
- **IMA ADPCM (2026-12-16).** Format 0x0011, 4 bits a sample, so a quarter of the size of 16-bit: a quarter of the
  Bluetooth time and of the drive. The loader decodes it block by block (`wav::ima_decode_block`, the reference
  decoder built from shifts, so it matches other decoders to the sample) into the same 16-bit PSRAM buffer, so
  `play_file()`, `snd.play` and `load_clip()` (the engine's preloading) all take it and playing costs nothing more.
  Any block size whose data is whole 4-byte groups per channel, the block's own samples-per-block if smaller, a
  short last block (its header and whole groups), and the `fact` chunk's length (encoders fill out the last block).
  A step index past 88 in a block header is taken as 88. The web pages send ADPCM by default (`web/sound.js`: 512-byte
  blocks, 1017 frames). Measured on the rev B board: a 5 s sound loads in 61 ms as ADPCM (55 KB) and 67 ms as 16-bit
  (221 KB), so reading less makes up for decoding; the Rifle's 11 sounds as ADPCM preload in 46 ms. Not listened to yet.
- Clear errors, for example: "only 8-bit and 16-bit PCM, and 4-bit IMA ADPCM, are supported", "only mono and stereo
  are supported", "not a WAV file (no RIFF header)", "WAV fmt chunk is damaged" (an ADPCM block size that does not fit).
- `wav.cpp` (parser, conversion, ADPCM, resampler) has no ESP-IDF code: the host tests build it
  (`firmware/test/host/test_wav.cpp`, with ffmpeg-made vectors in `test/host/data`).
- **Ids and loops (2026-12-15).** Every sound `play_file()` starts has an id (never 0). When the sound ends, played
  out, stopped, replaced because every voice was busy, or dropped while the flash is written, its id goes on a list of
  32 that `take_finished()` empties, oldest first. This is the behaviour engine's "play and wait until done"
  ([docs/blocks.md](../../../docs/blocks.md)). `loop` plays the clip again from the start, with no fade at the join,
  until `stop_id()` or `stop()` ends it. The engine (`main/player.cpp`) takes the list each step. `snd.ids` checks it on
  the board.
- **Clips loaded in advance (2026-12-15).** `load_clip()` loads and converts a WAV file once into PSRAM; `play_clip()`
  plays it with no load, so a trigger does not wait on the drive. A clip is counted: a voice playing it holds a
  reference, so `release_clip()` while it plays is safe, and the memory goes when the last voice ends. The engine
  preloads the active profile's sounds this way (293 KB for the rifle's 11 placeholder sounds) and keeps a clip across
  a reload when its file has not changed. `new_id()` and `play_file_as()` let a caller hand out an id at once and load
  the file later in another task.

### Volume

Output = sample x voice volume x master volume (`set_volume`, 0..1) x **`audio::kVolumeCeiling` = 0.5**. The ceiling
is a constant in `audio.h`. It stays fixed until the amplifier current with the real speaker is measured, because
the 1.5 A battery limit covers sound and LEDs together.

**The user sets the master volume in `config.json`:** `"sound": { "volume": 0.7 }`, 0 to 1 (default 1). The phone
page has a slider for it on the Sounds tab. `main/settings.cpp` reads the file with the engine's loader and calls
`set_volume()` at start-up, when the PC is done with the drive, when the web page saves `config.json` over Bluetooth,
and on `cfg.reload`. A file that is not valid JSON keeps the volume already applied. `snd.vol` changes it until the
next reload. The web pages use it to change the volume live while the slider moves, before it is saved.

**Loading files while the PC has the drive.** `main.cpp` gives audio a `FileAccess` hook (`set_file_access`) that holds
a `storage::Access` in borrow mode while `play_file()` or `snd.play` loads a file. The PC sees no drive for the load
(tens of ms) and gets it back before the clip starts; giving it back does not write flash, so the clip plays whole.
Audio does not depend on `storage` itself.

## API (`audio/audio.h`)

| Function | What it does |
|---|---|
| `init()` | AMP_SD low, start the task, create the I2S channel, register commands and status |
| `tone(hz, ms, volume)` | Sine tone, 20 Hz up to 45 % of the rate, 1 to 60000 ms |
| `sweep(from, to, ms, volume)` | Gliding tone |
| `play_file(path, volume, &reason, &id, loop)` | Load and play a WAV file; `reason` says why it failed. `id` gets the sound's id (0 if it does not play). `loop`: again from the start until stopped |
| `take_finished(out, max)` | The ids of sounds that ended since the last call, oldest first |
| `new_id()`, `play_file_as(id, path, volume, loop, &reason)` | An id now, and the file played with it later (the engine's loader task) |
| `load_clip(path, &clip, &reason)`, `play_clip(clip, volume, id, loop)`, `release_clip(clip)` | A sound loaded into PSRAM in advance, played with no load. `clip_bytes`, `clip_ms` |
| `stop_id(id)` | Fade out one sound |
| `stop()` | Fade out every sound |
| `set_volume(v)`, `volume()` | Master volume 0..1 |
| `playing()` | True while any voice sounds |
| `beep()` | 2 kHz, 60 ms, half volume: a confirmation beep for other modules |
| `off()` | Amplifier off now, in order; for the shutdown hook |
| `sample_rate()` | Output rate |

## Commands

| Command | Flags | What it does |
|---|---|---|
| `snd.tone [hz] [ms] [vol]` | I | Tone (default 1000 Hz, 500 ms, 0.5), then `ask:` whether it was clean |
| `snd.sweep [from] [to] [ms]` | I | Glide (default 100 Hz to 45 % of the rate, 3 s), then `ask:` about rattles and dropouts |
| `snd.play <path>` | | Load and play a WAV file (PCM or IMA ADPCM). Prints the format, the length and the load time. The path may have spaces. Borrows the drive from the PC for the load |
| `snd.stop` | | Fade out every sound |
| `snd.ids <path>` | | Play a short file and wait for its id to be reported done; then loop it, check it is still playing after twice its length, and `stop_id` it. Passed on the rev B board, 2026-12-15: a 400 ms clip reported done after 410 ms, the loop stopped in 9 ms |
| `snd.vol [0..1]` | | Show or set the master volume |
| `snd.amp <0\|1>` | | 1: amplifier on and held on, I2S sending silence (for measuring idle current and hiss). 0: off now |
| `snd.test` | I | Three rising tones (440, 880, 1760 Hz), then `ask:` whether they were clean |
| `snd.selfcheck` | A | I2S channel created, BCLK within 1 % of 32 x rate, task running, WAV parser on in-memory headers (good and bad), stereo downmix, 8-bit conversion, an IMA ADPCM block decoded to known values, resampler lengths and values. No listening. Passed on the rev B board, 2026-12-16 |

Interactive commands play the sound, print one line starting with `ask:`, and return INFO. The test runner or web
page asks the person.

Status `audio`: `ok`, `rate`, `bclk_hz`, `playing`, `voices`, `amp_on`, `amp_hold`, `amp_starts`, `volume`,
`ceiling`, `flash_paused`, `underruns`, `write_errors`.

## Settings (`config/audio.defaults`, menu "Nerf sound")

| Setting | Default | Notes |
|---|---:|---|
| `CONFIG_NERF_AUDIO_RATE` | 22050 | 44100 works too |
| `CONFIG_NERF_AUDIO_DMA_DESC_NUM` | 3 | DMA buffers |
| `CONFIG_NERF_AUDIO_DMA_FRAMES` | 64 | Frames per buffer, and the mixer block |
| `CONFIG_NERF_AUDIO_IDLE_OFF_MS` | 3000 | Amplifier off after this much silence |
| `CONFIG_NERF_AUDIO_AMP_WAKE_MS` | 2 | Silence after AMP_SD rises |
| `CONFIG_NERF_AUDIO_MAX_CLIP_KB` | 2048 | Largest clip after conversion |
| `CONFIG_NERF_AUDIO_TASK_PRIORITY` | 20 | |
| `CONFIG_I2S_ISR_IRAM_SAFE` | y | Underruns and flash writes give silence, not a buzz |

## Latency (computed, not measured)

One buffer is 64 / 22050 = **2.90 ms** (1.45 ms at 44100 Hz). The DMA ring holds 3 buffers, 768 bytes.

- **Amplifier already on:** a request waits for the mixer's next block, and that block plays after the 2 buffers
  already queued. Worst case (3 + 1) x 2.90 = **11.6 ms**, typically about 8.7 ms. At 44100 Hz: 5.8 ms worst.
- **Amplifier off (first sound after 3 s of quiet):** one silent buffer to start the clocks, one wake buffer, then
  the same path. About 5 x 2.90 = **14.5 ms**. At 44100 Hz: about 8.7 ms.

These count from the moment the request reaches the audio task to the first sample on DOUT. They do not include
the trigger's debounce, the event path, or loading a WAV file. `play_file()` loads the file first, so it is not the
trigger path: the engine plays the profile's sounds from clips loaded in advance (`play_clip`).

## Check on hardware

1. **Slot order.** With a logic analyser on BCLK, LRCLK and DOUT, play `snd.tone`: the data must be in the
   LRCLK-low half of each frame (left, Philips). If it is in the high half, change `kLeft` / `kRight` in `audio.cpp`.
2. **I2S timing.** BCLK = 32 x rate (705.6 kHz at 22050 Hz), LRCLK = rate, data changes on the falling edge of BCLK
   and is one BCLK late after LRCLK changes (Philips). Check the real rate: `snd.selfcheck` prints the BCLK the
   driver chose; measure it too (the 22050 Hz clock comes from a fractional divider).
3. **No pop.** Listen and probe the speaker while running `snd.tone`, `snd.amp 1`, `snd.amp 0`, and while waiting
   for the 3 s idle turn-off. Check on the analyser that AMP_SD rises only after BCLK and LRCLK are running, and
   falls before they stop. Also check power-on and reset: AMP_SD (GPIO6) floats until `init()`, so a pull-down on the
   board matters.
4. **Wake time.** Check that the first tone after idle starts cleanly (2 ms wake). If its start is cut, raise
   `CONFIG_NERF_AUDIO_AMP_WAKE_MS`.
5. **Latency.** Drive a GPIO high when the request is made (a test command can do this later) and measure to the first
   non-zero DOUT bit, with the amplifier on and off. Target under 15 ms from trigger to sound.
6. **Underruns.** `status` -> `audio.underruns` must stay 0 during sweeps and WAV playback, also with Wi-Fi or
   Bluetooth busy. If not, raise `CONFIG_NERF_AUDIO_DMA_DESC_NUM` to 4 (adds 2.9 ms).
7. **Flash writes.** Copy a file to the drive while a tone plays: the sound must fade and stop with no buzz or click,
   and a sound after the write must play normally.
8. **WAV files.** Play 8-bit and 16-bit, mono and stereo, at 8, 11.025, 22.05, 44.1 and 48 kHz. Note the load time
   that `snd.play` prints.
11. **IMA ADPCM by ear.** Play the same sound as ADPCM and as 16-bit (the web page's "Send sounds as" setting makes
    either): the ADPCM one may hiss a little on quiet tails. Decide with the owner whether ADPCM stays the default.
9. **Volume ceiling.** Measure the amplifier current at `snd.vol 1` with a loud sound and the real speaker, then
   choose the ceiling with the owner.
10. **Amplifier current when idle.** With `snd.amp 1` and silence, and with the amplifier off.
