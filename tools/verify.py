"""Recount adjacent HDMI scan changes in six 60 Hz measurement windows."""
import csv
from pathlib import Path

TRIALS = Path(__file__).resolve().parents[1] / "results" / "trials.csv"
MODES = ("solo", "concurrent")
PAIRS = (1, 2, 4)
SECONDS = 9


def summarize(rows):
    counts = {}
    for row in rows:
        mode = row["mode"]
        key = (int(row["pair"]), mode)
        if key in counts or key[0] not in PAIRS or mode not in MODES:
            raise ValueError("unexpected or duplicate trial")
        bits = row["changes"]
        if len(bits) != SECONDS * 60 or not set(bits) <= {"0", "1"}:
            raise ValueError("expected 540 adjacent comparisons")
        if int(row["render_us"]) <= 0:
            raise ValueError("no render activity")
        video = int(row["video_us"])
        progress = [row[k] for k in ("first_frame", "last_frame", "final_frame")]
        if mode == "concurrent":
            first, last, final = map(int, progress)
            if not (video > 0 and 0 <= first < last <= final == 696):
                raise ValueError("missing video activity or unfinished encode")
        elif video or any(progress):
            raise ValueError("unexpected transcode during solo measurement")
        counts[key] = bits.count("1")
    if len(counts) != len(PAIRS) * len(MODES):
        raise ValueError("incomplete trial set")
    return {mode: [counts[pair, mode] for pair in PAIRS] for mode in MODES}


def read_trials():
    with TRIALS.open(encoding="ascii", newline="") as f:
        return list(csv.DictReader(f))


if __name__ == "__main__":
    totals = {}
    for mode, counts in summarize(read_trials()).items():
        totals[mode] = sum(counts)
        rate = totals[mode] / (SECONDS * len(counts))
        print(f"{mode:10} {counts}  {rate:.2f} changes/s")
    print(f"Reduction: {1 - totals['concurrent']/totals['solo']:.2%}")
