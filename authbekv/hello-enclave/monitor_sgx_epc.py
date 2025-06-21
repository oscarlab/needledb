#!/usr/bin/env python3
"""
monitor_sgx_epc.py
Log SGX EPC paging activity and save one grid graph:

  ┌───────────────┬────────────────┐
  │ page-ins / s  │ page-outs / s  │
  ├───────────────┼────────────────┤
  │ cumulative in │ cumulative out │
  └───────────────┴────────────────┘
"""
import argparse
import sys
import time
from pathlib import Path
from datetime import datetime

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import MaxNLocator

PROC_FILE = Path("/proc/sgx_stats")


def read_page_counters():
    try:
        with PROC_FILE.open() as f:
            fields = list(map(int, f.read().strip().split()))
            return fields[3], fields[4]
    except FileNotFoundError:
        sys.exit(f"{PROC_FILE} not found – Fortanix SGX driver and sgxtop installed?")
    except Exception as exc:
        sys.exit(f"Failed to parse {PROC_FILE}: {exc}")


def main(interval: float, filename: str = None):
    elapsed, speed_in, speed_out, tot_in, tot_out = ([] for _ in range(5))

    start_time = time.time()
    prev_in, prev_out = read_page_counters()
    base_in, base_out = prev_in, prev_out

    print(f"Sampling every {interval:.3f}s – Ctrl-C to stop (Auto stop when using tests.py) …")
    try:
        while True:
            time.sleep(interval)
            now = time.time()
            cur_in, cur_out = read_page_counters()

            t = now - start_time
            elapsed.append(t)
            speed_in.append((cur_in - prev_in) / interval)
            speed_out.append((cur_out - prev_out) / interval)
            tot_in.append(cur_in - base_in)
            tot_out.append(cur_out - base_out)

            prev_in, prev_out = cur_in, cur_out

    except KeyboardInterrupt:
        print("\nStopping – writing PNG …")

    fig, axes = plt.subplots(2, 2, figsize=(12, 8), sharex="all")
    (ax1, ax2), (ax3, ax4) = axes

    ax1.plot(elapsed, [x/4 for x in speed_in]);  ax1.set_title("Page-ins / second");  ax1.set_ylabel("pages/s")
    ax2.plot(elapsed, [x/4 for x in speed_out]); ax2.set_title("Page-outs / second"); ax2.set_ylabel("pages/s")
    ax3.plot(elapsed, [x/4 for x in tot_in]);    ax3.set_title("Cumulative page-ins"); ax3.set_xlabel("seconds"); ax3.set_ylabel("pages")
    ax4.plot(elapsed, [x/4 for x in tot_out]);   ax4.set_title("Cumulative page-outs"); ax4.set_xlabel("seconds"); ax4.set_ylabel("pages")

    # Set y-axis limits to start from 0
    ax1.set_ylim(bottom=0)
    ax2.set_ylim(bottom=0)
    ax3.set_ylim(bottom=0)
    ax4.set_ylim(bottom=0)
    
    # Force integer-only y-axis labels
    ax1.yaxis.set_major_locator(MaxNLocator(integer=True))
    ax2.yaxis.set_major_locator(MaxNLocator(integer=True))
    ax3.yaxis.set_major_locator(MaxNLocator(integer=True))
    ax4.yaxis.set_major_locator(MaxNLocator(integer=True))

    plt.tight_layout()

    if filename:
        # Use provided filename
        outfile = Path(filename)
        if not outfile.suffix.lower() == '.png':
            outfile = outfile.with_suffix('.png')
        outfile.parent.mkdir(parents=True, exist_ok=True)
    else:
        # Use default timestamped filename
        now = datetime.now()
        date_dir = Path("./results/epc_graphs") / now.strftime("%Y%m%d")
        date_dir.mkdir(parents=True, exist_ok=True)
        outfile = date_dir / f"epc_paging_grid-{now.strftime('%H%M%S')}.png"

    fig.savefig(outfile, dpi=150)
    print(f"Saved graph → {outfile.resolve()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Monitor SGX EPC paging")
    parser.add_argument("-i", "--interval", type=float, default=1.0,
                        help="sampling interval in seconds (default 1.0)")
    parser.add_argument("-f", "--filename", type=str,
                        help="output filename (default: timestamped file in ./results/epc_graphs/)")
    args = parser.parse_args()
    if args.interval <= 0:
        parser.error("interval must be > 0")
    main(args.interval, args.filename)