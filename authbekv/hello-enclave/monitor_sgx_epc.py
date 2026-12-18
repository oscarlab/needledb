#!/usr/bin/env python3
"""Monitor upstream Linux SGX EPC paging and save a summary graph.

The upstream SGX driver pages one 4 KiB EPC page out through
sgx_encl_ewb() and restores one page through sgx_encl_eldu().  Page-in
function entries count every load attempt, including attempts that return
ERR_PTR(-EBUSY) before executing ELDU.  A separate return probe counts only
successful page-ins.  On kernels where a logical function was inlined, use
the corresponding internal helper probes.

The kernel probes are system-wide. Run this monitor without unrelated SGX
workloads if the results need to be attributed to a single benchmark.

By default, counting starts before the monitored command is launched.  With
``--start-marker``, the probes attach first but counting remains disabled until
the marker is observed in the command's combined stdout/stderr stream.  An
optional ``--stop-marker`` disables counting again while allowing the monitored
command to finish normally.
"""

import argparse
import os
import re
import selectors
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time
from datetime import datetime
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import MaxNLocator


EWB_FUNCTION = "sgx_encl_ewb"
EWB_INT_FUNCTION = "__sgx_encl_ewb"
ELDU_INT_FUNCTION = "__sgx_encl_eldu"
ELDU_FUNCTION = "sgx_encl_eldu"
TRACE_READY = "EPC_TRACE_READY"
GATE_READY = "EPC_GATE_READY"
GATE_STOPPED_RE = re.compile(
    r"^EPC_GATE_STOPPED\s+(\d+)\s+(\d+)\s+(\d+)$"
)
MONITOR_READY = "EPC_MONITOR_READY"
SAMPLE_RE = re.compile(r"^EPC_SAMPLE\s+(\d+)\s+(\d+)\s+(\d+)$")
FINAL_RE = re.compile(r"^EPC_FINAL\s+(\d+)\s+(\d+)\s+(\d+)$")
STARTUP_TIMEOUT_SECONDS = 30
SHUTDOWN_TIMEOUT_SECONDS = 10
COMMAND_SHUTDOWN_TIMEOUT_SECONDS = 10


def find_bpftrace():
    executable = shutil.which("bpftrace")
    if executable is None:
        raise RuntimeError(
            "bpftrace was not found in PATH; install the bpftrace package"
        )
    return executable


def check_probes(bpftrace):
    result = subprocess.run(
        # The internal helpers use a double-underscore prefix on some kernels,
        # while builds that inline __sgx_encl_eldu expose sgx_encl_eldu instead.
        [bpftrace, "-l", "kprobe:*sgx_encl_*"],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    output = result.stdout or ""
    if result.returncode != 0:
        detail = output.strip() or f"bpftrace exited with status {result.returncode}"
        raise RuntimeError(f"failed to list SGX kernel probes: {detail}")

    available = {
        line.strip().split(":", 1)[1]
        for line in output.splitlines()
        if line.strip().startswith("kprobe:")
    }

    if EWB_FUNCTION in available:
        ewb_probe = f"kprobe:{EWB_FUNCTION}"
        ewb_predicate = None
        ewb_description = f"{EWB_FUNCTION} entry (logical page-out)"
    elif EWB_INT_FUNCTION in available:
        ewb_probe = f"kretprobe:{EWB_INT_FUNCTION}"
        ewb_predicate = "retval == 0"
        ewb_description = f"successful {EWB_INT_FUNCTION} return"
    else:
        raise RuntimeError(
            "no upstream SGX EWB function is probeable; tried: "
            f"{EWB_FUNCTION}, {EWB_INT_FUNCTION}"
        )

    if ELDU_FUNCTION in available:
        # sgx_encl_eldu() returns a valid kernel EPC-page pointer on success or
        # ERR_PTR(-errno) on failure. Linux error pointers occupy the final
        # 4095 unsigned pointer values. Explicit uint64 casts make the test
        # unambiguous on this machine's bpftrace 0.9.4.
        eldu_probe = f"kprobe:{ELDU_FUNCTION}"
        eldu_predicate = None
        eldu_description = f"{ELDU_FUNCTION} entry (page-in attempt)"
        eldu_success_probe = f"kretprobe:{ELDU_FUNCTION}"
        eldu_success_predicate = (
            "retval != 0 && (uint64)retval < (uint64)-4095"
        )
        eldu_success_description = (
            f"successful {ELDU_FUNCTION} return (completed page-in)"
        )
    elif ELDU_INT_FUNCTION in available:
        eldu_probe = f"kprobe:{ELDU_INT_FUNCTION}"
        eldu_predicate = None
        eldu_description = f"{ELDU_INT_FUNCTION} entry (ELDU attempt)"
        eldu_success_probe = f"kretprobe:{ELDU_INT_FUNCTION}"
        eldu_success_predicate = "retval == 0"
        eldu_success_description = (
            f"successful {ELDU_INT_FUNCTION} return (completed page-in)"
        )
    else:
        raise RuntimeError(
            "no upstream SGX ELDU function is probeable; tried: "
            f"{ELDU_FUNCTION}, {ELDU_INT_FUNCTION}"
        )

    return (
        ewb_probe,
        ewb_predicate,
        ewb_description,
        eldu_probe,
        eldu_predicate,
        eldu_description,
        eldu_success_probe,
        eldu_success_predicate,
        eldu_success_description,
    )


def make_counter_probe(probe, predicate, counter, gated=False):
    predicates = []
    if predicate:
        predicates.append(f"({predicate})")
    if gated:
        predicates.append("@epc_enabled == 1")
    predicate_clause = f"\n/{' && '.join(predicates)}/" if predicates else ""
    return f"""
{probe}{predicate_clause}
{{
    @{counter}++;
}}
"""


def make_bpftrace_program(
    interval_ms,
    ewb_probe,
    ewb_predicate,
    eldu_probe,
    eldu_predicate,
    eldu_success_probe,
    eldu_success_predicate,
    gate_pid=None,
    gate_fd=None,
    stop_fd=None,
):
    gated = gate_pid is not None and gate_fd is not None
    # Emit cumulative totals instead of resetting counters at every interval.
    # This avoids losing increments that race with an interval boundary.
    ewb_program = make_counter_probe(
        ewb_probe, ewb_predicate, "epc_out", gated=gated
    )
    eldu_program = make_counter_probe(
        eldu_probe, eldu_predicate, "epc_in", gated=gated
    )
    eldu_success_program = make_counter_probe(
        eldu_success_probe,
        eldu_success_predicate,
        "epc_in_successful",
        gated=gated,
    )
    enabled_init = "    @epc_enabled = 0;\n" if gated else ""
    if gated:
        # ksys_write(fd, buf, count) exposes fd as arg0 and, unlike the
        # sys_enter_write tracepoint, does not make old bpftrace releases
        # compile against the kernel header tree.  That matters on custom
        # kernels whose installed build tree lacks generated/autoconf.h.
        gate_program = f"""
kprobe:ksys_write
/pid == {gate_pid} && arg0 == {gate_fd}/
{{
    @epc_in = 0;
    @epc_in_successful = 0;
    @epc_out = 0;
    @epc_enabled = 1;
    printf(\"{GATE_READY}\\n\");
}}
"""
    else:
        gate_program = ""

    if gated and stop_fd is not None:
        stop_program = f"""
kprobe:ksys_write
/pid == {gate_pid} && arg0 == {stop_fd}/
{{
    @epc_enabled = 0;
    printf("EPC_GATE_STOPPED %llu %llu %llu\\n",
           @epc_in, @epc_in_successful, @epc_out);
}}
"""
    else:
        stop_program = ""

    return f"""
BEGIN
{{
    @epc_in = 0;
    @epc_in_successful = 0;
    @epc_out = 0;
{enabled_init}    printf(\"{TRACE_READY}\\n\");
}}

{gate_program}
{stop_program}
{ewb_program}
{eldu_program}
{eldu_success_program}

interval:ms:{interval_ms}
{{
    printf(\"EPC_SAMPLE %llu %llu %llu\\n\",
           @epc_in, @epc_in_successful, @epc_out);
}}

END
{{
    printf(\"EPC_FINAL %llu %llu %llu\\n\",
           @epc_in, @epc_in_successful, @epc_out);
    clear(@epc_in);
    clear(@epc_in_successful);
    clear(@epc_out);
}}
"""


def start_tracer(interval_ms, gated=False, stop_gated=False):
    bpftrace = find_bpftrace()
    (
        ewb_probe,
        ewb_predicate,
        ewb_description,
        eldu_probe,
        eldu_predicate,
        eldu_description,
        eldu_success_probe,
        eldu_success_predicate,
        eldu_success_description,
    ) = check_probes(bpftrace)

    gate_fd = os.open(os.devnull, os.O_WRONLY) if gated else None
    stop_fd = os.open(os.devnull, os.O_WRONLY) if stop_gated else None
    process = subprocess.Popen(
        [
            bpftrace,
            "-B",
            # Ubuntu 20.04 ships bpftrace 0.9.4, which supports "none"
            # but not the newer "line" buffering mode or the -q option.
            "none",
            "-e",
            make_bpftrace_program(
                interval_ms,
                ewb_probe,
                ewb_predicate,
                eldu_probe,
                eldu_predicate,
                eldu_success_probe,
                eldu_success_predicate,
                gate_pid=os.getpid() if gated else None,
                gate_fd=gate_fd,
                stop_fd=stop_fd,
            ),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    assert process.stdout is not None

    startup_output = []
    deadline = time.monotonic() + STARTUP_TIMEOUT_SECONDS
    with selectors.DefaultSelector() as selector:
        selector.register(process.stdout, selectors.EVENT_READ)
        while time.monotonic() < deadline:
            remaining = deadline - time.monotonic()
            if not selector.select(timeout=max(0, remaining)):
                break

            line = process.stdout.readline()
            if line == "":
                break
            line = line.rstrip("\n")
            if line == TRACE_READY:
                return (
                    process,
                    eldu_description,
                    eldu_success_description,
                    ewb_description,
                    gate_fd,
                    stop_fd,
                )
            startup_output.append(line)

    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()

    if gate_fd is not None:
        os.close(gate_fd)
    if stop_fd is not None:
        os.close(stop_fd)

    detail = "\n".join(startup_output).strip()
    if not detail:
        if process.returncode is None:
            detail = "timed out while attaching probes"
        else:
            detail = f"bpftrace exited with status {process.returncode}"
    raise RuntimeError(f"bpftrace did not attach to the SGX paging probes: {detail}")


def output_path(filename):
    if filename:
        outfile = Path(filename)
        if outfile.suffix.lower() != ".png":
            outfile = outfile.with_suffix(".png")
        outfile.parent.mkdir(parents=True, exist_ok=True)
        return outfile

    now = datetime.now()
    date_dir = Path("./results/epc_graphs") / now.strftime("%Y%m%d")
    date_dir.mkdir(parents=True, exist_ok=True)
    return date_dir / f"epc_paging_grid-{now.strftime('%H%M%S')}.png"


def save_graph(
    elapsed,
    speed_in,
    speed_in_successful,
    speed_out,
    total_in,
    total_in_successful,
    total_out,
    filename,
):
    fig, axes = plt.subplots(2, 2, figsize=(12, 8), sharex="all")
    (ax1, ax2), (ax3, ax4) = axes

    ax1.plot(elapsed, speed_in, label="all attempts", alpha=0.7)
    ax1.plot(elapsed, speed_in_successful, label="successful")
    ax1.set_title("EPC page-in attempts and successes / second")
    ax1.set_ylabel("pages/s")
    ax1.legend()

    ax2.plot(elapsed, speed_out)
    ax2.set_title("EPC page-out calls / second (EWB path)")
    ax2.set_ylabel("pages/s")

    ax3.plot(elapsed, total_in, label="all attempts", alpha=0.7)
    ax3.plot(elapsed, total_in_successful, label="successful")
    ax3.set_title("Cumulative EPC page-in attempts and successes")
    ax3.set_xlabel("seconds")
    ax3.set_ylabel("pages")
    ax3.legend()

    ax4.plot(elapsed, total_out)
    ax4.set_title("Cumulative EPC page-out calls")
    ax4.set_xlabel("seconds")
    ax4.set_ylabel("pages")

    for axis in (ax1, ax2, ax3, ax4):
        axis.set_ylim(bottom=0)
        axis.yaxis.set_major_locator(MaxNLocator(integer=True))

    fig.tight_layout()
    outfile = output_path(filename)
    fig.savefig(outfile, dpi=150)
    plt.close(fig)
    return outfile


def stop_command(process, sig=signal.SIGINT):
    if process is None or process.poll() is not None:
        return None if process is None else process.returncode

    try:
        os.killpg(process.pid, sig)
    except ProcessLookupError:
        pass

    try:
        return process.wait(timeout=COMMAND_SHUTDOWN_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass

    try:
        return process.wait(timeout=2)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        return process.wait()


def shell_exit_code(returncode):
    if returncode is None:
        return 0
    if returncode < 0:
        return 128 - returncode
    return returncode


def main(
    interval,
    filename=None,
    command=None,
    start_marker=None,
    stop_marker=None,
):
    interval_ms = max(1, round(interval * 1000))
    effective_interval = interval_ms / 1000.0
    gated = start_marker is not None
    (
        tracer,
        eldu_description,
        eldu_success_description,
        ewb_description,
        gate_fd,
        stop_fd,
    ) = start_tracer(
        interval_ms, gated=gated, stop_gated=stop_marker is not None
    )
    assert tracer.stdout is not None

    elapsed = []
    speed_in = []
    speed_in_successful = []
    speed_out = []
    total_in = []
    total_in_successful = []
    total_out = []

    start_time = time.monotonic()
    previous_time = start_time
    previous_in = 0
    previous_in_successful = 0
    previous_out = 0
    unrecognized_output = []
    measurement_active = not gated
    marker_seen = threading.Event()
    marker_time = [None]
    stop_marker_seen = threading.Event()
    gate_ready_seen = threading.Event()
    gate_stopped_seen = threading.Event()
    command_output_errors = []
    command_output_thread = None

    def record_sample(current_in, current_in_successful, current_out, now=None):
        nonlocal previous_time, previous_in, previous_in_successful, previous_out
        now = time.monotonic() if now is None else now
        duration = max(now - previous_time, 1e-9)

        if (
            current_in < previous_in
            or current_in_successful < previous_in_successful
            or current_out < previous_out
        ):
            raise RuntimeError("bpftrace EPC counters unexpectedly decreased")

        elapsed.append(now - start_time)
        speed_in.append((current_in - previous_in) / duration)
        speed_in_successful.append(
            (current_in_successful - previous_in_successful) / duration
        )
        speed_out.append((current_out - previous_out) / duration)
        total_in.append(current_in)
        total_in_successful.append(current_in_successful)
        total_out.append(current_out)

        previous_time = now
        previous_in = current_in
        previous_in_successful = current_in_successful
        previous_out = current_out

    def consume_line(line):
        nonlocal start_time, previous_time, previous_in
        nonlocal previous_in_successful, previous_out
        nonlocal measurement_active
        line = line.strip()
        if not line:
            return

        if line == GATE_READY:
            gate_ready_seen.set()
            measurement_active = True
            start_time = marker_time[0] or time.monotonic()
            previous_time = start_time
            previous_in = 0
            previous_in_successful = 0
            previous_out = 0
            print(
                f"EPC_MEASUREMENT_STARTED start_marker={start_marker!r}",
                flush=True,
            )
            return

        match = GATE_STOPPED_RE.match(line)
        if match:
            gate_stopped_seen.set()
            if measurement_active:
                record_sample(
                    int(match.group(1)),
                    int(match.group(2)),
                    int(match.group(3)),
                )
            measurement_active = False
            print(
                f"EPC_MEASUREMENT_STOPPED stop_marker={stop_marker!r}",
                flush=True,
            )
            return

        match = SAMPLE_RE.match(line)
        if match:
            if measurement_active:
                record_sample(
                    int(match.group(1)),
                    int(match.group(2)),
                    int(match.group(3)),
                )
            return

        match = FINAL_RE.match(line)
        if match:
            # Include the final partial sampling interval in the graph.
            if measurement_active:
                record_sample(
                    int(match.group(1)),
                    int(match.group(2)),
                    int(match.group(3)),
                )
            return

        unrecognized_output.append(line)

    print(MONITOR_READY, flush=True)
    print(
        f"Sampling upstream SGX EWB/ELDU events every "
        f"{effective_interval:.3f}s; press Ctrl-C to stop",
        flush=True,
    )
    print(f"Page-in attempt counter: {eldu_description}", flush=True)
    print(
        f"Successful page-in counter: {eldu_success_description}",
        flush=True,
    )
    print(f"Page-out counter: {ewb_description}", flush=True)
    if gated:
        print(
            f"EPC counting is paused until command output contains: "
            f"{start_marker!r}",
            flush=True,
        )
        if stop_marker is not None:
            print(
                f"EPC counting will stop when command output contains: "
                f"{stop_marker!r}",
                flush=True,
            )

    interrupted = False
    command_process = None
    command_returncode = None
    tracer_returncode = None
    try:
        if command:
            print(f"Running monitored command: {shlex.join(command)}", flush=True)
            try:
                # Isolate the command in its own process group so Ctrl-C or a
                # tracing failure can stop the entire benchmark process tree.
                command_process = subprocess.Popen(
                    command,
                    start_new_session=True,
                    stdout=subprocess.PIPE if gated else None,
                    stderr=subprocess.STDOUT if gated else None,
                    text=gated,
                    encoding="utf-8" if gated else None,
                    errors="replace" if gated else None,
                    bufsize=1 if gated else -1,
                )
            except OSError as exc:
                raise RuntimeError(
                    f"failed to start monitored command {command[0]}: {exc}"
                ) from exc

            if gated:
                assert command_process.stdout is not None

                def forward_command_output():
                    try:
                        for output_line in command_process.stdout:
                            sys.stdout.write(output_line)
                            sys.stdout.flush()
                            if not marker_seen.is_set() and start_marker in output_line:
                                marker_time[0] = time.monotonic()
                                os.write(gate_fd, b"1")
                                marker_seen.set()
                            if (
                                stop_marker is not None
                                and marker_seen.is_set()
                                and not stop_marker_seen.is_set()
                                and stop_marker in output_line
                            ):
                                os.write(stop_fd, b"0")
                                stop_marker_seen.set()
                    except (OSError, ValueError) as exc:
                        command_output_errors.append(str(exc))

                command_output_thread = threading.Thread(
                    target=forward_command_output,
                    name="epc-command-output",
                    daemon=True,
                )
                command_output_thread.start()

        while True:
            if command_process is not None:
                command_returncode = command_process.poll()
                if command_returncode is not None:
                    break

            line = tracer.stdout.readline()
            if line == "":
                tracer_returncode = tracer.wait()
                break
            consume_line(line)
    except KeyboardInterrupt:
        interrupted = True
    finally:
        if command_process is not None:
            if command_process.poll() is None:
                command_returncode = stop_command(command_process)
            else:
                command_returncode = command_process.returncode

        if command_output_thread is not None:
            command_output_thread.join(timeout=COMMAND_SHUTDOWN_TIMEOUT_SECONDS)

        if tracer.poll() is None:
            tracer.send_signal(signal.SIGINT)

        try:
            remaining_output, _ = tracer.communicate(timeout=SHUTDOWN_TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            tracer.terminate()
            try:
                remaining_output, _ = tracer.communicate(timeout=2)
            except subprocess.TimeoutExpired:
                tracer.kill()
                remaining_output, _ = tracer.communicate()

        tracer_returncode = tracer.returncode
        for line in (remaining_output or "").splitlines():
            consume_line(line)

        if gate_fd is not None:
            os.close(gate_fd)
        if stop_fd is not None:
            os.close(stop_fd)

    if tracer_returncode not in (0, 130, -signal.SIGINT):
        detail = "\n".join(unrecognized_output).strip()
        if detail:
            detail = f": {detail}"
        raise RuntimeError(
            f"bpftrace stopped unexpectedly with status {tracer_returncode}{detail}"
        )

    if command_output_errors:
        raise RuntimeError(
            "failed while reading monitored command output: "
            + "; ".join(command_output_errors)
        )

    if gated and not marker_seen.is_set() and not interrupted:
        raise RuntimeError(
            f"start marker was not observed in command output: {start_marker!r}"
        )

    if gated and marker_seen.is_set() and not gate_ready_seen.is_set():
        raise RuntimeError("the EPC counter gate did not activate after the start marker")

    if (
        stop_marker is not None
        and marker_seen.is_set()
        and not stop_marker_seen.is_set()
        and not interrupted
    ):
        raise RuntimeError(
            f"stop marker was not observed in command output: {stop_marker!r}"
        )

    if stop_marker_seen.is_set() and not gate_stopped_seen.is_set():
        raise RuntimeError("the EPC counter gate did not stop after the stop marker")

    # A very short run can terminate before the first interval probe fires.
    if not elapsed:
        record_sample(0, 0, 0)

    outfile = save_graph(
        elapsed,
        speed_in,
        speed_in_successful,
        speed_out,
        total_in,
        total_in_successful,
        total_out,
        filename,
    )
    final_in = total_in[-1]
    final_in_successful = total_in_successful[-1]
    final_out = total_out[-1]
    reason = "Stopped" if interrupted else "Tracer stopped"
    print(
        f"{reason}: {final_in} EPC page-in attempts, "
        f"{final_in_successful} successful EPC page-ins "
        f"({final_in_successful * 4} KiB), "
        f"{final_out} EPC page-out calls ({final_out * 4} KiB)",
        flush=True,
    )
    print(
        "EPC_SUMMARY "
        f"page_in_calls={final_in} "
        f"successful_page_in_calls={final_in_successful} "
        f"page_out_calls={final_out} "
        f"page_in_bytes={final_in * 4096} "
        f"successful_page_in_bytes={final_in_successful * 4096} "
        f"page_out_bytes={final_out * 4096}",
        flush=True,
    )
    print(f"Saved graph -> {outfile.resolve()}", flush=True)

    if command_process is not None:
        if interrupted:
            return 130
        exit_code = shell_exit_code(command_returncode)
        print(f"Monitored command exited with status {exit_code}", flush=True)
        return exit_code
    return 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(
        description="Monitor upstream Linux SGX EPC paging with bpftrace"
    )
    parser.add_argument(
        "-i",
        "--interval",
        type=float,
        default=1.0,
        help="sampling interval in seconds (default: 1.0)",
    )
    parser.add_argument(
        "-f",
        "--filename",
        help="output filename (default: timestamped file in ./results/epc_graphs/)",
    )
    parser.add_argument(
        "--start-marker",
        help=(
            "start counting only after this literal text appears in the "
            "monitored command's combined stdout/stderr"
        ),
    )
    parser.add_argument(
        "--stop-marker",
        help=(
            "stop counting after this literal text appears in the monitored "
            "command's combined stdout/stderr; requires --start-marker"
        ),
    )
    parser.add_argument(
        "command",
        nargs=argparse.REMAINDER,
        help="command to run after probes attach; place it after --",
    )
    args = parser.parse_args()
    if args.interval <= 0:
        parser.error("interval must be > 0")
    command = args.command
    if command and command[0] == "--":
        command = command[1:]
    if args.start_marker == "":
        parser.error("--start-marker must not be empty")
    if args.stop_marker == "":
        parser.error("--stop-marker must not be empty")
    if args.start_marker is not None and not command:
        parser.error("--start-marker requires a monitored command after --")
    if args.stop_marker is not None and args.start_marker is None:
        parser.error("--stop-marker requires --start-marker")

    try:
        sys.exit(
            main(
                args.interval,
                args.filename,
                command,
                args.start_marker,
                args.stop_marker,
            )
        )
    except RuntimeError as exc:
        sys.exit(f"EPC monitor error: {exc}")
