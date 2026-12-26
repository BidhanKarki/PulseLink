"""
Generate heartbeat_audio.h: one synthetic "lub-dub" for the DAC.

Real heart sounds are muffled thuds, not tones: most of their energy is
below ~150 Hz, they swell in over ~10 ms instead of clicking on, and they
have a rough, noisy texture. Each of the two sounds is built that way:

  - a deep sine, plus a quieter one an octave up so earbuds that are weak
    in the deep bass still carry it, starting slightly sharp and settling
  - mixed with low-pass-filtered noise for the muffled texture
  - shaped by a smooth rise and an exponential fade

The "dub" (S2) is a little higher, shorter and quieter than the "lub" (S1).
Nothing is clipped, so there are no buzzy overtones.

Samples are signed 12-bit (-2048..2047), the format of the signed DAC.
Each is stored as a 32-bit word holding the 12-bit two's-complement value
(e.g. -1 -> 0x00000FFF), so the DMA writes whole words to DAC0DATA with
the unused upper bits at 0.

The clip must end before the next beat starts, or audio_play_heartbeat()
skips that beat. The fastest beat max30102.c reports is 143 BPM (420 ms,
400 ms after 20 ms frame rounding), so the clip is limited to 350 ms.

Usage:
    python tools/gen_heartbeat.py                     # writes heartbeat_audio.h
    python tools/gen_heartbeat.py --wav preview.wav   # also a WAV to listen to
    python tools/gen_heartbeat.py --tone 1000         # 1 kHz test beep instead
    python tools/gen_heartbeat.py --from-wav beat.wav # a recorded heartbeat instead
    python tools/gen_heartbeat.py --from-wav beat.wav --louder

A recording is mixed to mono, resampled to SAMPLE_RATE, cut down to just
its sounds (silences between them shortened to MAX_GAP_MS) and scaled to
PEAK. It must be uncompressed PCM WAV containing one lub-dub.

--louder makes the thump easier to hear on earbuds at low volume, such as
through a large resistor straight from the DAC. Earbuds barely play the
60-80 Hz body of a heartbeat, and ears are least sensitive there. So the
clip is saturated, which adds overtones the ear still hears as the same
low thump, then high-passed to remove the deep bass that only uses up DAC
range, and scaled back up to PEAK. That is about 10 dB louder to the ear
(A-weighted). It deliberately adds overtones, unlike the note above.
"""

import argparse
import math
import random
import struct
import wave
from pathlib import Path

# Hz. audio_init() sets the sample timer to this rate. High enough that the
# DAC's sample-to-sample steps (no smoothing filter after it) sit far above
# hearing: at 8 kHz they gave an audible fizz, heard as rough or tinny.
SAMPLE_RATE = 32000
CLIP_MS = 300               # total clip length
MAX_CLIP_MS = 350           # must be shorter than the fastest beat (see above)
PEAK = 2000                 # peak sample, just under the 12-bit limit 2047
FADE_MS = 15                # fade to exactly 0 at the end, so no click
NOISE_CUTOFF_HZ = 160       # the noise is filtered to below this: muffled
GLIDE_MS = 20               # how fast the starting pitch settles
SEED = 373                  # fixed, so every run gives the same clip

# Each sound: when it starts, its pitch (freq) and how sharp it starts
# (glide = starting pitch / freq), how fast it swells in (attack_ms) and
# dies away (decay_ms), how much octave and noise it has, and its loudness.
SOUNDS = [
    # "lub" (S1): deeper, longer
    dict(start_ms=0,   freq=60, glide=1.25, attack_ms=12, decay_ms=55,
         octave=0.45, noise=0.35, amp=1.0),
    # "dub" (S2): a little higher, shorter, quieter
    dict(start_ms=190, freq=80, glide=1.2,  attack_ms=8,  decay_ms=38,
         octave=0.45, noise=0.3,  amp=0.75),
]

# --louder (see above). Stronger settings are louder but buzzier and less
# deep: drive 10 with 180 Hz is about 3 dB louder again.
LOUDER_DRIVE = 6            # tanh saturation amount
LOUDER_HIGHPASS_HZ = 140    # removed below this, at 24 dB per octave

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "heartbeat_audio.h"


def lowpass_noise(n, rng):
    """n samples of white noise through two one-pole low-pass filters,
    scaled so its loudness is comparable to a sine of amplitude 1."""
    a = 1 - math.exp(-2 * math.pi * NOISE_CUTOFF_HZ / SAMPLE_RATE)
    y1 = y2 = 0.0
    out = []
    for _ in range(n):
        y1 += a * (rng.uniform(-1, 1) - y1)
        y2 += a * (y1 - y2)
        out.append(y2)
    rms = math.sqrt(sum(v * v for v in out) / n)
    return [v * 0.707 / rms for v in out]


def envelope(t_ms, attack_ms, decay_ms):
    """Smooth (raised-cosine) rise over attack_ms, then exponential fade."""
    if t_ms < attack_ms:
        return 0.5 - 0.5 * math.cos(math.pi * t_ms / attack_ms)
    return math.exp(-(t_ms - attack_ms) / decay_ms)


def thud(n, rng, start_ms, freq, glide, attack_ms, decay_ms, octave, noise, amp):
    """One heart sound, as n floats (zero before start_ms)."""
    out = [0.0] * n
    first = int(start_ms * SAMPLE_RATE / 1000)
    texture = lowpass_noise(n - first, rng)
    phase = 0.0
    for i in range(first, n):
        t_ms = (i - first) * 1000 / SAMPLE_RATE
        f = freq * (1 + (glide - 1) * math.exp(-t_ms / GLIDE_MS))
        body = math.sin(phase) + octave * math.sin(2 * phase)
        out[i] = amp * envelope(t_ms, attack_ms, decay_ms) * (body + noise * texture[i - first])
        phase += 2 * math.pi * f / SAMPLE_RATE
    return out


def highpass(x, cutoff_hz):
    """Second-order Butterworth high-pass (12 dB per octave)."""
    w = 2 * math.pi * cutoff_hz / SAMPLE_RATE
    alpha = math.sin(w) / (2 * math.sqrt(0.5))
    cos_w = math.cos(w)
    a0 = 1 + alpha
    b0 = b2 = (1 + cos_w) / 2 / a0
    b1 = -(1 + cos_w) / a0
    a1 = -2 * cos_w / a0
    a2 = (1 - alpha) / a0
    out, x1, x2, y1, y2 = [], 0.0, 0.0, 0.0, 0.0
    for v in x:
        y = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, v, y1, y
        out.append(y)
    return out


def make_louder(x):
    """Saturate to add overtones, then remove the deep bass (see --louder).
    The result still needs scaling to PEAK."""
    peak = max(abs(v) for v in x)
    x = [math.tanh(LOUDER_DRIVE * v / peak) for v in x]
    return highpass(highpass(x, LOUDER_HIGHPASS_HZ), LOUDER_HIGHPASS_HZ)


def make_clip(louder=False):
    n = int(CLIP_MS * SAMPLE_RATE / 1000)
    rng = random.Random(SEED)
    mix = [0.0] * n
    for s in SOUNDS:
        for i, v in enumerate(thud(n, rng, **s)):
            mix[i] += v
    if louder:
        mix = make_louder(mix)

    # Scale to the target peak (no clipping)
    scale = PEAK / max(abs(v) for v in mix)
    mix = [v * scale for v in mix]

    # Fade the tail so the clip ends at 0, where the DAC is left afterwards
    fade = int(FADE_MS * SAMPLE_RATE / 1000)
    for k in range(fade):
        mix[n - fade + k] *= 1 - (k + 1) / fade

    return [max(-2048, min(2047, round(v))) for v in mix]


# --from-wav: turning a recording of one heartbeat into the clip
TRIM_WINDOW_MS = 5          # loudness is measured in windows this long
TRIM_THRESHOLD_DB = 45      # this far below the loudest window = silence
TRIM_PAD_MS = (5, 15)       # kept before / after each sound
MAX_GAP_MS = 40             # longer silences between sounds shrink to this
EDGE_FADE_MS = 3            # fade at each cut, so no clicks


def read_wav(path):
    """A PCM WAV file as mono floats in -1..1, and its sample rate."""
    with wave.open(str(path), "rb") as w:
        ch, width, fs, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if width == 1:
        vals = [b - 128 for b in raw]            # 8-bit WAV is unsigned
        full = 128
    else:
        vals = [int.from_bytes(raw[i:i + width], "little", signed=True)
                for i in range(0, len(raw), width)]
        full = 1 << (8 * width - 1)
    return [sum(vals[i * ch:(i + 1) * ch]) / (ch * full) for i in range(n)], fs


def resample(x, fs_in):
    """Resample to SAMPLE_RATE with a windowed-sinc low-pass, so sound
    above the new Nyquist limit is removed instead of folding back."""
    if fs_in == SAMPLE_RATE:
        return list(x)
    ratio = fs_in / SAMPLE_RATE
    fc = 0.45 * min(fs_in, SAMPLE_RATE) / fs_in   # cutoff, cycles per input sample
    half = int(math.ceil(10 / (2 * fc)))          # 10 zero crossings each side
    out = []
    for m in range(int(len(x) / ratio)):
        centre = m * ratio
        acc = norm = 0.0
        for i in range(max(0, int(centre) - half), min(len(x), int(centre) + half + 1)):
            d = i - centre
            if abs(d) > half:
                continue
            s = 2 * fc * (math.sin(math.pi * 2 * fc * d) / (math.pi * 2 * fc * d) if d else 1.0)
            h = s * (0.5 + 0.5 * math.cos(math.pi * d / half))
            acc += x[i] * h
            norm += h
        out.append(acc / norm)
    return out


def trim_silence(x):
    """Drop the silence before and after the sounds, and shorten long
    silences between them to MAX_GAP_MS."""
    win = int(TRIM_WINDOW_MS * SAMPLE_RATE / 1000)
    levels = [math.sqrt(sum(v * v for v in x[i:i + win]) / len(x[i:i + win]))
              for i in range(0, len(x), win)]
    thresh = max(levels) * 10 ** (-TRIM_THRESHOLD_DB / 20)

    pre, post = (int(ms * SAMPLE_RATE / 1000) for ms in TRIM_PAD_MS)
    gap = int(MAX_GAP_MS * SAMPLE_RATE / 1000)
    regions = []                                  # [start, end) of each sound
    for k, level in enumerate(levels):
        if level < thresh:
            continue
        a, b = max(0, k * win - pre), min(len(x), (k + 1) * win + post)
        if regions and a <= regions[-1][1] + gap:
            regions[-1][1] = b                    # close enough: one sound
        else:
            regions.append([a, b])

    fade = int(EDGE_FADE_MS * SAMPLE_RATE / 1000)
    out = []
    for j, (a, b) in enumerate(regions):
        seg = x[a:b]
        for k in range(min(fade, len(seg))):
            seg[k] *= k / fade
            seg[-1 - k] *= k / fade
        if j:
            out += [0.0] * gap
        out += seg
    return out


def make_clip_from_wav(path, louder=False):
    x, fs = read_wav(path)
    mean = sum(x) / len(x)
    x = resample([v - mean for v in x], fs)
    x = trim_silence(x)
    if louder:
        x = make_louder(x)

    scale = PEAK / max(abs(v) for v in x)
    x = [v * scale for v in x]
    fade = int(FADE_MS * SAMPLE_RATE / 1000)
    for k in range(min(fade, len(x))):
        x[len(x) - fade + k] *= 1 - (k + 1) / fade
    return [max(-2048, min(2047, round(v))) for v in x]


def make_tone(freq):
    """A plain sine beep, the same length as the clip, for testing the
    audio path: earbuds play 1 kHz far louder than a low thump."""
    n = int(CLIP_MS * SAMPLE_RATE / 1000)
    fade = int(FADE_MS * SAMPLE_RATE / 1000)
    out = []
    for i in range(n):
        env = min(1.0, i / fade, (n - 1 - i) / fade)
        out.append(round(PEAK * env * math.sin(2 * math.pi * freq * i / SAMPLE_RATE)))
    return out


def dac_word(v):
    """Signed 12-bit sample as the word written to DAC0DATA."""
    return v & 0xFFF


def write_header(samples, what):
    rows = []
    for i in range(0, len(samples), 8):
        rows.append("    " + ", ".join(f"0x{dac_word(v):03X}U" for v in samples[i:i + 8]) + ",")
    body = "\n".join(rows)
    HEADER.write_text(
        f"""/*
 * Heartbeat sound for audio.c: {what}, {len(samples) * 1000 // SAMPLE_RATE} ms.
 * Generated by tools/gen_heartbeat.py; edit that script, not this file.
 *
 * Signed 12-bit samples for the signed DAC (0 is silence), one per tick of
 * the sample timer, which must run at HEARTBEAT_SAMPLE_RATE. Each word
 * holds the 12-bit two's-complement value (0xFFF is -1, 0x800 is -2048),
 * ready for a 32-bit DMA write to DAC0DATA.
 *
 * Defines the table, so include it from one .c file only.
 */

#ifndef HEARTBEAT_AUDIO_H
#define HEARTBEAT_AUDIO_H

#include <stdint.h>

#define HEARTBEAT_SAMPLE_RATE  {SAMPLE_RATE}U
#define HEARTBEAT_SAMPLES      {len(samples)}U

static const uint32_t heartbeat_audio[HEARTBEAT_SAMPLES] = {{
{body}
}};

#endif
""",
        newline="\n",
    )


def write_wav(path, samples, bpm, beats):
    """The clip repeated at the given BPM, as 16-bit WAV for listening."""
    period = int(SAMPLE_RATE * 60 / bpm)
    out = [0] * (period * beats)
    for b in range(beats):
        for i, v in enumerate(samples):
            out[b * period + i] = v * 16          # 12-bit -> 16-bit
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(struct.pack(f"<{len(out)}h", *out))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--wav", help="also write a preview WAV to this path")
    ap.add_argument("--bpm", type=float, default=72, help="preview rate (default 72)")
    ap.add_argument("--beats", type=int, default=6, help="beats in the preview (default 6)")
    ap.add_argument("--tone", type=float, metavar="HZ",
                    help="write a test beep at this pitch instead of the heartbeat")
    ap.add_argument("--from-wav", metavar="FILE",
                    help="use a recording of one heartbeat (PCM WAV) instead of the synthetic one")
    ap.add_argument("--louder", action="store_true",
                    help="saturate and high-pass the heartbeat so earbuds play it louder")
    args = ap.parse_args()

    if args.from_wav:
        samples = make_clip_from_wav(args.from_wav, args.louder)
        what = f'one "lub-dub" from {Path(args.from_wav).name}'
    elif args.tone:
        samples = make_tone(args.tone)
        what = f"TEST TONE {args.tone:g} Hz, not the heartbeat"
    else:
        samples = make_clip(args.louder)
        what = 'one "lub-dub"'
    if args.louder and not args.tone:
        what += " (--louder)"
    ms = len(samples) * 1000 / SAMPLE_RATE
    if ms > MAX_CLIP_MS:
        raise SystemExit(f"{ms:.0f} ms clip is over {MAX_CLIP_MS} ms; beats at 143 BPM would be skipped")

    write_header(samples, what)
    print(f"Wrote {HEADER.name}: {len(samples)} samples, {ms:.0f} ms at {SAMPLE_RATE} Hz, "
          f"peak {max(abs(v) for v in samples)}")

    if args.wav:
        write_wav(args.wav, samples, args.bpm, args.beats)
        print(f"Wrote {args.wav}: {args.beats} beats at {args.bpm:g} BPM")


if __name__ == "__main__":
    main()
