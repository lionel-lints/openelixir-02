#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check the recording scenarios (docs/PLAN-triplets.md).

    check_record.py <timeline dir>

record_*: every played hit (HIT step flam: the 16th it is meant for, computed by the harness
independently of the firmware) must be recorded there as a plain step; a later hit on a step
replaces an earlier one. Recorded steps have no shift and no arp; _replace: the replaced steps' hits after the tap
don't sound.

recroll_*: a roll recorded in the first bar is played back in the second.
  - the recorded steps: speeds 16 and slower a plain step where the roll hit; 8T and 16T the shape
    of the roll's hits in the step (x--, -x-, --x, x-x); 32, 32T, 64 x2, x3, x4 on every step the
    roll touched
  - played back: the hits of the second bar one bar after the roll's hits (within one audio block):
    every speed except 32, 32T and 64 (they round to whole steps, and swing with their step), which
    are compared without swing on the steps the roll covered whole
triplets_*: the step with x-x and the major arp plays 60, then 64.
triplets8T*: 8T programmed as x-- -x- --x (4th step off) on every beat: the gaps between the hits
(1st->2nd, 2nd->3rd, 3rd->next beat) must all be 1/3 beat, within one audio block (printed;
following MIDI clock from the 2nd beat: the tempo estimate settles during the first).
"""
import os
import sys

ROLL_INTERVAL = [0, 384, 192, 96, 48, 32, 24, 16, 12, 8, 6]
SHAPES = {1: 0, 2: 6, 4: 7, 5: 8, 7: 2}     # hit mask (tick 0, 8, 16) -> flam value
FAST = {12: 1, 8: 2, 6: 3}                  # 32, 32T, 64 -> x2, x3, x4


def load(path):
    head, events = {}, []
    for line in open(path):
        p = line.split()
        if p[0] == "#":
            if p[1] == "scenario":
                kv = dict(zip(p[3::2], p[4::2]))
                head.update(bpm=int(kv["bpm"]), swing=int(kv["swing"]), block=float(kv["block"]),
                            systick=float(kv["systick"]))
            elif p[1] == "recroll":
                head["rate"] = int(p[5])
            continue
        events.append((int(p[0]), int(p[1]), p[2], [int(x) for x in p[3:]]))
    return head, events


def check_taps(name, head, events, errors):
    if "_replace" in name:
        # steps 10-13 held x4 with a shift (hits at ticks 9-27): replaced by a tap near their 1/3, their
        # hits after the tap don't sound (each step's last tap is the one near its 1/3)
        step = 24 * 2500.0 / head["bpm"]
        taps = {}
        for e in events:
            if e[2] == "HIT" and 10 <= e[3][0] <= 13:
                taps[e[3][0]] = e[1]
        late = [e for e in events if e[2] == "TRIG" and e[3][0] == 2
                and any(taps[n] < e[1] < (n + 1) * step for n in taps)]
        if late:
            errors.append(f"{len(late)} hits of the replaced steps 10-13 sounded after the tap")
    want = {}
    for e in events:
        if e[2] == "HIT":
            want[e[3][0]] = e[3][1]
    got = {}
    for e in events:
        if e[2] == "REC" and e[3][0] == 2:
            track, step, flam, shift, arp = e[3]
            got[step] = flam
            if step in want and (shift or arp):
                errors.append(f"step {step}: shift {shift} arp {arp} after recording")
    if got != want:
        errors.append(f"recorded {sorted(got.items())}, played {sorted(want.items())}")


def check_roll(head, events, errors):
    interval = ROLL_INTERVAL[head["rate"]]
    tick_systicks = 2500.0 / head["bpm"]
    bar = 16 * 24 * tick_systicks
    trig = [e for e in events if e[2] == "TRIG" and e[3][0] == 1]
    live = [e for e in trig if e[1] < bar]
    back = [e for e in trig if e[1] >= bar]
    # the roll's hits by step and tick (on the global grid, from step 2 tick 10 to step 13 tick 20)
    hits = {}
    for g in range(2 * 24 + 10, 13 * 24 + 20):
        if g % interval == 0:
            hits.setdefault(g // 24, []).append(g % 24)
    want = {}
    for step, ticks in hits.items():
        if interval in FAST:
            want[step] = FAST[interval]
        elif interval in (16, 32):
            want[step] = SHAPES[sum(1 << (t // 8) for t in ticks)]
        else:
            want[step] = 0
    if interval in FAST:
        for step in range(2, 14):
            want[step] = FAST[interval]
    got = {e[3][1]: e[3][2] for e in events if e[2] == "REC" and e[3][0] == 1}
    if got != want:
        errors.append(f"recorded {sorted(got.items())}, expected {sorted(want.items())}")
    if len(live) != sum(len(t) for t in hits.values()):
        errors.append(f"{len(live)} roll hits live, expected {sum(len(t) for t in hits.values())}")
    tol = head["block"] / head["systick"] + 1
    if interval in FAST:
        if head["swing"]:
            return
        lo, hi = 3 * 24 * tick_systicks, 14 * 24 * tick_systicks
        live = [e for e in live if lo - tol <= e[1] < hi - tol]
        back = [e for e in back if lo - tol <= e[1] - bar < hi - tol]
    if len(back) != len(live):
        errors.append(f"played back {len(back)} hits, the roll had {len(live)}")
        return
    worst = max((abs(b[1] - bar - l[1]) for b, l in zip(back, live)), default=0)
    if worst > tol:
        errors.append(f"played back up to {worst:.1f} system ticks off the roll")


def check_arp(events, errors):
    notes = [e[3][1] for e in events if e[2] == "TRIG" and e[3][0] == 1]
    if notes.count(64) != 2 or set(notes) != {60, 64}:
        errors.append(f"track 1 notes {sorted(set(notes))}, {notes.count(64)} x 64 (expected 2)")
    for i, n in enumerate(notes):
        if n == 64 and (i == 0 or notes[i - 1] != 60):
            errors.append("the arp's 64 doesn't follow its 60")


def check_eight_triplets(name, head, events, errors):
    t = [e[1] for e in events if e[2] == "TRIG" and e[3][0] == 1]
    third = 32 * 2500.0 / head["bpm"]                       # 1/3 beat in system ticks
    ms = 0.25
    gaps = {0: [], 1: [], 2: []}
    # following MIDI clock the first beat is placed with the tempo estimate still settling (the
    # repeats of x2 ... x8 alike): from the second beat
    first = 3 if "midiclock" in name else 0
    for i in range(first, len(t) - 1):
        gaps[i % 3].append(t[i + 1] - t[i])
    # (MIDI clock: the step starts in the block its pulse arrives in, the hit in its own: two blocks)
    tol = head["block"] / head["systick"] * (2 if "midiclock" in name else 1) + 1
    line = []
    for k, label in ((0, "1->2"), (1, "2->3"), (2, "3->next beat")):
        g = gaps[k]
        line.append(f"{label} {min(g) * ms:.2f}-{max(g) * ms:.2f} ms (avg {sum(g) / len(g) * ms:.2f})")
        if max(abs(x - third) for x in g) > tol:
            errors.append(f"{label} gaps {min(g) * ms:.2f}-{max(g) * ms:.2f} ms, 1/3 beat = {third * ms:.2f} ms")
    print(f"     {name}: 1/3 beat = {third * ms:.2f} ms; " + "; ".join(line))


def main():
    tdir = sys.argv[1]
    failed = total = 0
    for f in sorted(os.listdir(tdir)):
        name = f[:-4]
        if not (name.startswith(("record_", "recroll", "triplets"))):
            continue
        total += 1
        head, events = load(os.path.join(tdir, f))
        errors = []
        if name.startswith("record_"):
            check_taps(name, head, events, errors)
        elif name.startswith("recroll"):
            check_roll(head, events, errors)
        elif name.startswith("triplets8T"):
            check_eight_triplets(name, head, events, errors)
        else:
            check_arp(events, errors)
        if errors:
            failed += 1
            print(f"FAIL {name}")
            for e in errors:
                print(f"     {e}")
    print(f"recording: {total - failed} of {total} scenarios pass")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
