"""Draws a week of the rain schedule from `rr_tests --schedule-sim` (CSV) as a picture.

    build\\relwithdebinfo\\rr_tests.exe --schedule-sim RealisticRainSchedule.cfg --days 7 > week.csv
    python tools\\schedule_plot.py week.csv week.png

One row per day: the rain the schedule wants minute by minute (0..1, the plugin's intensity scale), the sky closed before and after
each rain in grey, lightning in yellow. Plan and reasons: the design notes.
"""

import csv
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    rows = {}
    raw = open(sys.argv[1], "rb").read(2)
    # (Windows PowerShell's `>` writes UTF-16; cmd's and bash's plain bytes)
    encoding = "utf-16" if raw in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig"
    with open(sys.argv[1], newline="", encoding=encoding) as f:
        for r in csv.DictReader(f):
            day = int(r["day"])
            rows.setdefault(day, {"weekday": r["weekday"], "t": [], "rain": [], "bad": [], "light": []})
            d = rows[day]
            d["t"].append((float(r["minutes"]) - day * 1440.0) / 60.0)
            d["rain"].append(float(r["intensity"]))
            d["bad"].append(int(r["bad_weather"]))
            d["light"].append(float(r["lightning"]))
    days = sorted(rows)
    if not days:
        print("no rows")
        return 1
    fig, axes = plt.subplots(len(days), 1, figsize=(14, 1.35 * len(days) + 0.6), sharex=True, squeeze=False)
    for ax, day in zip(axes[:, 0], days):
        d = rows[day]
        ax.fill_between(d["t"], 0, 1, where=[b == 1 for b in d["bad"]], color="#b8bec6", alpha=0.45, linewidth=0, step="mid")
        ax.fill_between(d["t"], 0, d["rain"], color="#2f6db5", linewidth=0)
        if any(v > 0 for v in d["light"]):
            ax.plot(d["t"], d["light"], color="#e8b100", linewidth=0.8)
        ax.set_ylim(0, 1.02)
        ax.set_xlim(0, 24)
        ax.set_yticks([0, 0.5, 1])
        ax.set_ylabel(f"{d['weekday']}\n(dia {day})", rotation=0, ha="right", va="center", fontsize=9)
        ax.set_axisbelow(True)
        ax.grid(axis="x", color="#dddddd", linewidth=0.5)
    axes[-1, 0].set_xticks(range(0, 25, 2))
    axes[-1, 0].set_xlabel("hora do dia")
    fig.suptitle("Agenda de chuva: intensidade (azul), céu fechado (cinza), relâmpago (amarelo)", fontsize=11)
    fig.tight_layout()
    fig.savefig(sys.argv[2], dpi=110)
    print(f"written {sys.argv[2]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
