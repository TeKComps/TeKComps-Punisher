# TeKComps branding, v1.0.6 (TeK, Dec 10: "for the public ver take out my sound ... and make it look better for the
# user. all my builds i want to keep that"): the PUBLIC intro sound -> assets\brand\intro-public.wav.
# Made here from sine waves and noise (no one else's sound, no recording), the same every time (fixed random seed).
# TeK's own builds keep his recorded sound (intro-tek.wav, rebuild-from-iso.ps1 copies it when it's there); the
# public package and the public source leave intro-tek.wav out (make_package.py, .gitattributes), so the game plays
# this one (ps2_splash.cpp: intro-tek.wav, else intro-public.wav, else intro.wav).
#
# The sound, 2.75 s, 48 kHz 16-bit stereo, peak -6 dBFS (the game mixes it under its own volume and mute):
#   0.00-0.33 s  a short build-up: noise through a filter that opens + a low tone sliding up
#   0.33 s       the hit (the splash lines the logo's snap up with the loudest moment, measured from the file):
#                a deep boom that drops in pitch, a short crack, and a metal ring (inharmonic partials, a little
#                different left and right)
#   0.33-2.75 s  a dark A minor tail that swells in and fades, with short echoes for room; out by 2.75 s
#   python -I tools\branding\make_public_intro_sound.py [out.wav]
import math, random, struct, sys, wave, os

RATE = 48000
LEN = 2.75
HIT = 0.33
n = int(RATE * LEN)
rnd = random.Random(1210)
L = [0.0] * n
R = [0.0] * n

lp1 = lp2 = 0.0
riser_phase = 0.0
boom_phase = 0.0
hp_prev_in = hp_prev_out = 0.0
ring = [(196.0, 1.00, 2.2), (467.3, 0.60, 3.0), (742.9, 0.45, 3.8), (1108.7, 0.30, 4.8), (1563.1, 0.20, 6.0)]
ring_ph = [[0.0, 0.0] for _ in ring]
pad = [(55.0, 0.55), (110.0, 0.50), (130.81, 0.40), (164.81, 0.38), (220.0, 0.22), (329.63, 0.10)]
pad_ph = [[0.0, 0.0] for _ in pad]
hit_part = [0.0] * n  # the hit's crack + ring, for the echoes

for i in range(n):
    t = i / RATE
    tt = t - HIT
    # the build-up (cut off 5 ms after the hit starts)
    rise = 0.0
    if t < HIT + 0.005:
        white = rnd.random() * 2.0 - 1.0
        cut = 0.01 + 0.20 * min(1.0, t / HIT) ** 2
        lp1 += cut * (white - lp1)
        lp2 += cut * (lp1 - lp2)
        f = 60.0 + 120.0 * (t / HIT) ** 2
        riser_phase += 2.0 * math.pi * f / RATE
        env = (min(t, HIT) / HIT) ** 3 * (1.0 if t < HIT else max(0.0, 1.0 - (t - HIT) / 0.005))
        rise = (lp2 * 2.2 + 0.35 * math.sin(riser_phase)) * env
    boom = crack = metal_l = metal_r = 0.0
    if tt >= 0.0:
        attack = min(1.0, tt / 0.003)
        f = 38.0 + 70.0 * math.exp(-tt * 6.0)
        boom_phase += 2.0 * math.pi * f / RATE
        boom = math.sin(boom_phase) * math.exp(-tt * 3.2) * attack
        # the crack: a bright noise burst (high-passed), 10 ms
        x = (rnd.random() * 2.0 - 1.0) * math.exp(-tt * 90.0)
        hp = 0.97 * (hp_prev_out + x - hp_prev_in)
        hp_prev_in, hp_prev_out = x, hp
        crack = hp * 0.9
        for k, (fr, amp, dec) in enumerate(ring):
            e = amp * math.exp(-tt * dec) * min(1.0, tt / 0.002)
            ring_ph[k][0] += 2.0 * math.pi * fr * 0.998 / RATE
            ring_ph[k][1] += 2.0 * math.pi * fr * 1.002 / RATE
            metal_l += math.sin(ring_ph[k][0]) * e
            metal_r += math.sin(ring_ph[k][1]) * e
        metal_l *= 0.16
        metal_r *= 0.16
    tail_l = tail_r = 0.0
    if tt >= 0.0:
        env = min(1.0, tt / 0.35) ** 2 * math.exp(-tt * 0.9)
        for k, (fr, amp) in enumerate(pad):
            pad_ph[k][0] += 2.0 * math.pi * fr * (1.0 - 0.002) / RATE
            pad_ph[k][1] += 2.0 * math.pi * fr * (1.0 + 0.002) / RATE
            tail_l += math.sin(pad_ph[k][0]) * amp
            tail_r += math.sin(pad_ph[k][1]) * amp
        tail_l *= 0.22 * env
        tail_r *= 0.22 * env
    hit_part[i] = crack + 0.5 * (metal_l + metal_r)
    L[i] = 0.30 * rise + 1.00 * boom + crack + metal_l + tail_l
    R[i] = 0.30 * rise + 1.00 * boom + crack + metal_r + tail_r

# short echoes of the hit (a room), alternating sides
for ms, g, side in ((37, 0.35, 0), (59, 0.28, 1), (83, 0.22, 0), (113, 0.17, 1), (151, 0.12, 0), (197, 0.08, 1)):
    d = int(RATE * ms / 1000.0)
    tgt = L if side == 0 else R
    for i in range(d, n):
        tgt[i] += hit_part[i - d] * g

# fade out over the last 0.5 s, normalize to -6 dBFS
for i in range(n):
    t = i / RATE
    f = min(1.0, (LEN - t) / 0.5)
    f = f * f * (3.0 - 2.0 * f)
    L[i] *= f
    R[i] *= f
peak = max(max(abs(v) for v in L), max(abs(v) for v in R))
gain = 0.5 / peak
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'brand', 'intro-public.wav')
with wave.open(out, 'wb') as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(RATE)
    w.writeframes(b''.join(struct.pack('<hh', int(max(-32768, min(32767, L[i] * gain * 32767))),
                                       int(max(-32768, min(32767, R[i] * gain * 32767)))) for i in range(n)))
# where the loudest 10 ms is (the game lines the snap up with it)
win = RATE // 100
best, at = 0.0, 0
for s in range(0, n - win, win // 2):
    e = sum(L[j] * L[j] + R[j] * R[j] for j in range(s, s + win))
    if e > best:
        best, at = e, s
print('%s: %.2f s, peak -6 dBFS, loudest 10 ms at %.3f s (the hit is at %.2f s)' % (out, LEN, at / RATE, HIT))
