#!/usr/bin/env python3
import csv
import os
import sys


def load_rows(csv_path):
    rows = []
    with open(csv_path, "r", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        for row in reader:
            rows.append(
                {
                    "mode": row["mode"],
                    "case": row["case"],
                    "n": int(row["n"]),
                    "threads": int(row["threads"]),
                    "core_limit": int(row["core_limit"]),
                    "time_ms": float(row["time_ms"]),
                    "speedup": float(row["speedup"]),
                    "efficiency": float(row["efficiency"]),
                    "verify": row["verify"],
                }
            )
    return rows


def plot_manual(rows, axes):
    row = rows[0]
    axes[0].bar([f"n={row['n']}"], [row["time_ms"]], color="#006d77")
    axes[0].set_title("Manual Run Time")
    axes[0].set_ylabel("Time (ms)")

    axes[1].bar([f"t={row['threads']}"], [row["speedup"]], color="#83c5be")
    axes[1].set_title("Manual Run Speedup")
    axes[1].set_ylabel("Speedup")

    axes[2].bar([f"t={row['threads']}"], [row["efficiency"]], color="#e29578")
    axes[2].set_title("Manual Run Efficiency")
    axes[2].set_ylabel("Efficiency")
    axes[2].set_xlabel("Configuration")


def plot_benchmark(rows, plt, axes):
    core_limits = sorted({row["core_limit"] for row in rows})
    palette = ["#1d3557", "#457b9d", "#2a9d8f", "#e9c46a", "#f4a261", "#e76f51"]

    for index, core_limit in enumerate(core_limits):
        subset = [row for row in rows if row["core_limit"] == core_limit and row["threads"] == core_limit]
        subset.sort(key=lambda item: item["n"])
        if not subset:
            continue

        x = [row["n"] for row in subset]
        time_y = [row["time_ms"] for row in subset]
        speedup_y = [row["speedup"] for row in subset]
        efficiency_y = [row["efficiency"] for row in subset]
        color = palette[index % len(palette)]
        label = f"cores={core_limit}, threads={core_limit}"

        axes[0].plot(x, time_y, marker="o", linewidth=2, color=color, label=label)
        axes[1].plot(x, speedup_y, marker="o", linewidth=2, color=color, label=label)
        axes[2].plot(x, efficiency_y, marker="o", linewidth=2, color=color, label=label)

    axes[0].set_title("Time vs Matrix Size")
    axes[0].set_ylabel("Time (ms)")
    axes[0].legend()

    axes[1].set_title("Speedup vs Matrix Size")
    axes[1].set_ylabel("Speedup")

    axes[2].set_title("Efficiency vs Matrix Size")
    axes[2].set_ylabel("Efficiency")
    axes[2].set_xlabel("Matrix size N")


def main():
    if len(sys.argv) != 2:
        print("Usage: python scripts/visualize.py results/timing.csv")
        return 1

    csv_path = sys.argv[1]

    try:
        import matplotlib

        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except Exception as exc:
        print(f"Visualization error: matplotlib is not available ({exc})")
        return 2

    rows = load_rows(csv_path)
    if not rows:
        print("Visualization: no data")
        return 0

    fig, axes = plt.subplots(3, 1, figsize=(12, 12), constrained_layout=True)

    if all(row["mode"] == "manual" for row in rows):
        plot_manual(rows, axes)
    else:
        plot_benchmark(rows, plt, axes)

    for ax in axes:
        ax.grid(True, linestyle="--", alpha=0.35)

    output_dir = os.path.dirname(csv_path) or "."
    output_path = os.path.join(output_dir, "performance.png")
    fig.savefig(output_path, dpi=150)
    print(f"Visualization saved: {output_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
