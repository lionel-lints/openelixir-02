# Plan: triplets and fast rolls in recording (2.1)

In 2.0 recording snaps every hit to the nearest 16th step and a step holds one recorded hit: a
recorded 8T or 16T roll comes back as an uneven stutter of 16ths, and 32, 32T and 64 rolls come back
as plain 16ths. This plan keeps what was played, without new tracks, a new grid or a new file format.

The decisions were settled one at a time, in this order.

## 1. Storage: triplet shapes in the step's repeat field

A step's repeat field (`flam`, 4 bits, values 0-5: off, x2, x3, x4, x6, x8) gets three new values,
shapes of the step's three thirds (0, 1/3 and 2/3 of a 16th = ticks 0, 8 and 16 of 24):

| Value | `flm` shows | Hits at tick |
|---|---|---|
| 6 | `-x-` | 8 |
| 7 | `--x` | 16 |
| 8 | `x-x` | 0 and 16 |

With the existing `x3` (`xxx`, ticks 0, 8, 16) and a plain step (`x--`) these are all the shapes 8T
and 16T need:

```
step:   1     2     3     4
16T:   x-x   -x-   x-x   -x-
8T:    x--   -x-   --x   ---
```

32T rolls are recorded as `x3` on every step they touch (no `xx-` and `-xx`: at that speed the
rounding at the roll's edges isn't heard). Triplets mix freely with straight steps on any track:
there is no triplet track or track speed.

A step stays a container: turning it off silences everything in it (its main step bit gates all of
its hits, as for repeats today), and copying or moving it carries the shape along.

Compatibility: the pattern file format doesn't change (the timing byte is already saved). The stock
firmware turns an unknown repeat value into a single hit on the beat (`flamIdxToPattern()`,
`default:`), so it plays a shape as a plain step.

## 2. A recorded roll replaces the steps it covers

What was just played is what is there; steps the roll didn't touch stay as they were.

## 3. Swing: shapes play straight, even repeats swing

Triplet shapes ignore swing (recorded triplets come back exactly as played at any swing). Even
repeats (x2 ... x8) swing with their step as today, so a recorded 32 or 64 roll on a swung step
starts late like a swung 16th with a ratchet.

## 4. Editing: `flm` shows the shapes as pictures

The step page's `flm` runs `off x2 x3 x4 x6 x8 -x- --x x-x`.

## 5. Micro-shift moves the whole shape

`sft` moves a shape like any step, keeping its spacing (a triplet figure can be pushed behind the
beat).

## 6. The step arp works on `x-x`

Like on any repeat: the hit on the beat plays the first chord note, the hit at 2/3 the next one.
The single-hit shapes play the step's note.

## 7. Taps snap to 16ths

While recording, a single hit (a pad, MIDI, or roll speed One) goes to the nearest step at its swung
position, as in 2.0, as a plain step. The shapes come from rolls and the step page.

First built as "the nearest of the step's beat, its 1/3 and 2/3 and the next beat" (with a rule
that a third within 2 ticks of a swung beat didn't count: at swing 64 a swung 16th sounds at 1/3).
Tried on the device and changed: a straight hit played a little early or late could become a
triplet, which made all recording less predictable for the occasional triplet tap.

## 8. A tap replaces whatever the step holds

A tap writes the step new (note, velocity, probability 100, a plain step: no repeats or shape, no
shift, no arp; its parameter locks stay, like automation recorded into it). Hits of the replaced
step that haven't sounded yet in this pass don't sound. (2.0 kept a step's repeats and shift when
a tap was recorded into it.)

## 9. Not in this plan

Feel recording (keeping human timing as micro-shift), `xx-` and `-xx`, taps snapping to thirds,
LED cues for steps with a shape (the LEDs are single-colour; a step with a shape lights like any
step, its shape is on the step page).

## Recording rolls, in detail

| Roll speed | Interval (ticks) | Recorded as |
|---|---|---|
| One | - | a tap: the nearest 16th, a plain step (7, 8) |
| 1/1, 1/2, 1/4, 1/8, 16 | multiples of 24 | a plain step per hit (swings, like the roll) |
| 8T, 16T | 32, 16 | the shape of the hits in each step (exact) |
| 32, 32T, 64 | 12, 8, 6 | `x2`, `x3`, `x4` on each step the roll touches |

A roll hit knows its tick in the step (rolls are on the global grid), so it isn't snapped like a
tap. The hits of one roll in one step are collected into the step's shape; the first hit of a roll
in a step replaces what the step held (2).

## Tests (test/sequencer)

- Playback: the shapes on straight and swung steps, with micro-shift and the arp, against the
  timing rules (`check.py`, which computes the hits independently of the firmware).
- Recording rolls: every roll speed at swing 0 and 64, recorded in the first bar and played back in
  the second: the played-back hits of 8T, 16T and the slower speeds must be the roll's hits (one
  audio block); the fast speeds must have the expected `x2`/`x3`/`x4` on each step they touched.
- Recording taps: hits near each step's beat and between steps (also near the thirds: they stay
  16ths), with swing; a tap replacing a step.
- 8T programmed on the step page (`x-- -x- --x`): the gaps between its hits equal (1/3 beat).
- Everything that doesn't record stays identical to the 2.0 timelines (golden/).
