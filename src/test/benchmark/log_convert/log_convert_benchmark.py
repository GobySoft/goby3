#!/usr/bin/env python3
"""Time, compare and profile `goby log convert` on one or more .goby logs.

Standard library only. See README.md in this directory for examples.
"""

import argparse
import csv
import datetime
import filecmp
import json
import os
import platform
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time

CASES = {
    "debug_text": ["--format", "DEBUG_TEXT"],
    "debug_text_regex": [
        "--format", "DEBUG_TEXT",
        "--type_regex", ".*", "--group_regex", ".*",
        "--exclude_type_regex", "x^", "--exclude_group_regex", "x^",
    ],
    "json": ["--format", "JSON"],
    "hdf5": ["--format", "HDF5"],
    "hdf5_chunk100": ["--format", "HDF5", "--hdf5_chunk_length", "100"],
    "hdf5_chunk1000": ["--format", "HDF5", "--hdf5_chunk_length", "1000"],
    "hdf5_chunk10000": ["--format", "HDF5", "--hdf5_chunk_length", "10000"],
    "hdf5_chunk10000_gzip1": [
        "--format", "HDF5", "--hdf5_chunk_length", "10000", "--hdf5_compression_level", "1",
    ],
}
EXTENSIONS = {"DEBUG_TEXT": ".txt", "JSON": ".json", "HDF5": ".h5"}


def case_format(case):
    args = CASES[case]
    return args[args.index("--format") + 1]


def output_path(work_dir, log, case):
    stem = os.path.splitext(os.path.basename(log))[0]
    return os.path.join(work_dir, f"{stem}.{case}{EXTENSIONS[case_format(case)]}")


# before Goby 3.8.0 `goby log convert` exited 0 even when its goby_log_tool child failed (e.g. was
# OOM-killed), so runs go through this stand-in, which records the child's exit status
LOG_TOOL_SHIM = """#!/bin/sh
"$GOBY_BENCHMARK_LOG_TOOL" "$@"
rc=$?
echo $rc >> "$GOBY_BENCHMARK_STATUS"
exit $rc
"""
_shim_dir = None


def shim_dir():
    global _shim_dir
    if _shim_dir is None:
        _shim_dir = tempfile.mkdtemp(prefix="goby_log_convert_shim_")
        path = os.path.join(_shim_dir, "goby_log_tool")
        with open(path, "w") as f:
            f.write(LOG_TOOL_SHIM)
        os.chmod(path, 0o755)
    return _shim_dir


def tool_env(goby, shim=False):
    # `goby log convert` runs `goby_log_tool` from PATH, so put the matching one first
    # each directory is given twice: Boost.Process 1.74 (Ubuntu 22.04) never matches the first PATH entry
    env = dict(os.environ)
    goby_dir = os.path.dirname(os.path.abspath(goby))
    env["PATH"] = os.pathsep.join([goby_dir, goby_dir, env.get("PATH", "")])
    if shim:
        env["PATH"] = os.pathsep.join([shim_dir(), shim_dir(), env["PATH"]])
        env["GOBY_BENCHMARK_LOG_TOOL"] = os.path.join(goby_dir, "goby_log_tool")
    return env


def convert_command(goby, log, out, case, direct=False):
    if direct:
        tool = os.path.join(os.path.dirname(os.path.abspath(goby)), "goby_log_tool")
        return [tool, log, out] + CASES[case]
    return [goby, "log", "convert", log, out] + CASES[case]


def exit_description(code):
    if code < 0:
        return f"killed by {signal.Signals(-code).name}"
    if code > 128:
        return f"killed by {signal.Signals(code - 128).name}"
    return f"exit {code}"


def run_measured(cmd, env, memory_max=None, stdout=subprocess.DEVNULL):
    """Runs cmd; returns wall/user/sys seconds and peak RSS of it and the children it waited for."""
    if memory_max:
        cmd = ["systemd-run", "--user", "--scope", "--quiet", "-p", f"MemoryMax={memory_max}",
               "-p", "MemorySwapMax=0", "-p", "OOMPolicy=continue", "--"] + cmd
    shimmed = "GOBY_BENCHMARK_LOG_TOOL" in env
    if shimmed:
        fd, status_path = tempfile.mkstemp(prefix="goby_log_convert_status_")
        os.close(fd)
        env = dict(env, GOBY_BENCHMARK_STATUS=status_path)
    start = time.perf_counter()
    proc = subprocess.Popen(cmd, env=env, stdout=stdout, stderr=subprocess.PIPE)
    stderr_chunks = []
    # read stderr before wait4 so a chatty process cannot block on a full pipe
    for chunk in iter(lambda: proc.stderr.read(65536), b""):
        stderr_chunks.append(chunk)
    _, status, usage = os.wait4(proc.pid, 0)
    wall = time.perf_counter() - start
    proc.returncode = os.waitstatus_to_exitcode(status)

    failure = None
    if proc.returncode != 0:
        failure = exit_description(proc.returncode)
        if memory_max and proc.returncode in (-signal.SIGTERM, -signal.SIGKILL):
            failure += f" (MemoryMax={memory_max} reached?)"
    if shimmed:
        with open(status_path) as f:
            child_codes = [int(line) for line in f if line.strip()]
        os.remove(status_path)
        bad = [c for c in child_codes if c != 0]
        if not failure and bad:
            failure = "goby_log_tool " + exit_description(bad[0])
            if bad[0] == 128 + signal.SIGKILL:
                failure += " (out of memory?)"
        elif not failure and not child_codes:
            failure = "goby_log_tool did not run"
    return {
        "wall_s": round(wall, 3),
        "user_s": round(usage.ru_utime, 3),
        "sys_s": round(usage.ru_stime, 3),
        # Linux reports ru_maxrss in KiB
        "max_rss_mb": round(usage.ru_maxrss / 1024, 1),
        "returncode": proc.returncode,
        "failure": failure,
        "stderr": b"".join(stderr_chunks).decode(errors="replace")[-2000:],
    }


def warm_cache(path):
    with open(path, "rb") as f:
        while f.read(1 << 24):
            pass


def goby_version(goby):
    try:
        tool = os.path.join(os.path.dirname(os.path.abspath(goby)), "goby_log_tool")
        out = subprocess.run([tool, "--version"], capture_output=True, text=True, timeout=30)
        text = (out.stdout or out.stderr).strip()
        return re.search(r"Version (\S+)", text).group(1)
    except (OSError, AttributeError, subprocess.SubprocessError):
        return "unknown"


def machine_info():
    info = {"machine": platform.machine(), "system": platform.platform(), "cpus": os.cpu_count()}
    try:
        with open("/proc/cpuinfo") as f:
            for line in f:
                key = line.split(":")[0].strip()
                if key in ("model name", "Model"):
                    info["cpu"] = line.split(":", 1)[1].strip()
                    break
        with open("/proc/meminfo") as f:
            info["mem_total_mb"] = int(f.readline().split()[1]) // 1024
    except OSError:
        pass
    return info


def parse_cases(text):
    cases = list(CASES) if text == "all" else text.split(",")
    for case in cases:
        if case not in CASES:
            sys.exit(f"Unknown case '{case}'; choose from: {', '.join(CASES)}")
    return cases


def run_cases(gobys, logs, cases, out_dirs, repeat, keep, direct, memory_max=None):
    """Runs each case `repeat` times per goby, alternating between gobys so they share conditions."""
    envs = [tool_env(goby, shim=not direct) for goby in gobys]
    results = []
    for log in logs:
        warm_cache(log)
        for case in cases:
            outs = [output_path(d, log, case) for d in out_dirs]
            runs = [[] for _ in gobys]
            for _ in range(repeat):
                for i, goby in enumerate(gobys):
                    if os.path.exists(outs[i]):
                        os.remove(outs[i])
                    runs[i].append(run_measured(convert_command(goby, log, outs[i], case, direct),
                                                envs[i], memory_max))
            for i, goby in enumerate(gobys):
                results.append(summarize(goby, log, case, outs[i], runs[i], repeat))
                print_row(results[-1], f"[{i}]" if len(gobys) > 1 else "")
                if not keep and os.path.exists(outs[i]):
                    os.remove(outs[i])
    return results


def summarize(goby, log, case, out, runs, repeat):
    output_bytes = os.path.getsize(out) if os.path.exists(out) else None
    failure = next((r["failure"] for r in runs if r["failure"]), None)
    if not failure and not output_bytes:
        failure = "no output" if output_bytes is None else "empty output"
    row = {
        "goby": os.path.abspath(goby),
        "input": os.path.basename(log),
        "input_bytes": os.path.getsize(log),
        "case": case,
        "args": CASES[case],
        "ok": failure is None,
        "failure": failure,
        "output_bytes": output_bytes,
        "repeat": repeat,
    }
    for key in ("wall_s", "user_s", "sys_s", "max_rss_mb"):
        row[key] = statistics.median(r[key] for r in runs)
    if failure:
        row["stderr"] = runs[-1]["stderr"]
        # e.g. HDF5 when goby was built without it
        row["unsupported"] = "is not supported" in row["stderr"]
    row["runs"] = [{k: v for k, v in r.items() if k != "stderr"} for r in runs]
    return row


def print_header():
    print(f"{'input':<28} {'case':<24} {'wall s':>8} {'user s':>8} {'sys s':>7} "
          f"{'RSS MB':>8} {'out MB':>9}  ok")


def print_row(row, tag=""):
    out_mb = f"{row['output_bytes'] / 1e6:.1f}" if row["output_bytes"] is not None else "-"
    case = f"{row['case']} {tag}".strip()
    print(f"{row['input']:<28} {case:<24} {row['wall_s']:>8.2f} {row['user_s']:>8.2f} "
          f"{row['sys_s']:>7.2f} {row['max_rss_mb']:>8.1f} {out_mb:>9}  "
          f"{'yes' if row['ok'] else 'NO: ' + row['failure']}", flush=True)


def write_results(results, meta, path):
    with open(path, "w") as f:
        json.dump({"meta": meta, "results": results}, f, indent=1)
        f.write("\n")
    csv_path = os.path.splitext(path)[0] + ".csv"
    fields = ["goby", "input", "input_bytes", "case", "ok", "failure", "wall_s", "user_s", "sys_s", "max_rss_mb",
              "output_bytes", "repeat"]
    with open(csv_path, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fields, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(results)
    print(f"Wrote {path} and {csv_path}")


def print_comparison(title, pairs):
    print(f"\n{title} (speed-up = reference wall / this wall):")
    print(f"{'input':<28} {'case':<24} {'ref s':>8} {'this s':>8} {'speed-up':>9} "
          f"{'ref MB':>8} {'this MB':>8}")
    for ref, row in pairs:
        if not ref:
            print(f"{row['input']:<28} {row['case']:<24} {'(no reference)':>18}")
            continue
        speedup = ref["wall_s"] / row["wall_s"] if row["wall_s"] else float("nan")
        print(f"{row['input']:<28} {row['case']:<24} {ref['wall_s']:>8.2f} {row['wall_s']:>8.2f} "
              f"{speedup:>8.2f}x {ref['max_rss_mb']:>8.1f} {row['max_rss_mb']:>8.1f}")


def compare_results(baseline_path, results):
    with open(baseline_path) as f:
        baseline = {}
        for r in json.load(f)["results"]:
            baseline.setdefault((r["input"], r["case"]), r)
    print_comparison(f"Compared with {baseline_path}",
                     [(baseline.get((r["input"], r["case"])), r) for r in results])


def compare_gobys(results, reference):
    ref = {(r["input"], r["case"]): r for r in results if r["goby"] == reference}
    others = [r for r in results if r["goby"] != reference]
    print_comparison(f"Compared with {reference}",
                     [(ref.get((r["input"], r["case"])), r) for r in others])


def cmd_run(args):
    cases = parse_cases(args.cases)
    work_dir = args.work_dir or tempfile.mkdtemp(prefix="goby_log_convert_benchmark_")
    out_dirs = [work_dir] if len(args.goby) == 1 else [
        os.path.join(work_dir, str(i)) for i in range(len(args.goby))]
    for d in out_dirs:
        os.makedirs(d, exist_ok=True)
    meta = {
        "date": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
        "goby": {os.path.abspath(g): goby_version(g) for g in args.goby},
        "direct": args.direct,
        "label": args.label,
        **machine_info(),
    }
    for i, (goby, version) in enumerate(meta["goby"].items()):
        print(f"[{i}] {goby} ({version})" if len(args.goby) > 1 else f"{goby} ({version})")
    print(f"on {meta.get('cpu', meta['machine'])}")
    print_header()
    results = run_cases(args.goby, args.input, cases, out_dirs, args.repeat, args.keep_outputs,
                        args.direct, args.memory_max)
    if args.output:
        write_results(results, meta, args.output)
    if len(args.goby) > 1:
        compare_gobys(results, os.path.abspath(args.goby[0]))
    if args.baseline:
        compare_results(args.baseline, results)
    if not args.work_dir and not args.keep_outputs:
        shutil.rmtree(work_dir, ignore_errors=True)
    return 0 if all(r["ok"] for r in results) else 1


def cmd_compare(args):
    with open(args.results) as f:
        results = json.load(f)["results"]
    compare_results(args.baseline, results)
    return 0


def first_text_difference(a, b, limit=3):
    diffs = []
    with open(a, "rb") as fa, open(b, "rb") as fb:
        for n, (la, lb) in enumerate(zip(fa, fb), 1):
            if la != lb:
                diffs.append(f"  line {n}:\n    a: {la[:200]!r}\n    b: {lb[:200]!r}")
                if len(diffs) >= limit:
                    break
        else:
            if fa.read(1) or fb.read(1):
                diffs.append("  one file is longer than the other")
    return diffs


def json_lines_equal(a, b):
    with open(a) as fa, open(b) as fb:
        while True:
            la, lb = fa.readline(), fb.readline()
            if not la and not lb:
                return True
            if not la or not lb or json.loads(la) != json.loads(lb):
                return False


def h5dump_lines(path):
    proc = subprocess.Popen(["h5dump", path], stdout=subprocess.PIPE, text=True)
    first = True
    for line in proc.stdout:
        # the first line names the file
        if first:
            first = False
            continue
        yield line
    proc.wait()


def compare_hdf5(a, b):
    if filecmp.cmp(a, b, shallow=False):
        return "identical", []
    if shutil.which("h5dump"):
        for n, (la, lb) in enumerate(zip(h5dump_lines(a), h5dump_lines(b)), 1):
            if la != lb:
                return "DIFFERENT", [f"  h5dump line {n}:\n    a: {la[:200]!r}\n    b: {lb[:200]!r}"]
        return "same content (h5dump)", []
    try:
        import h5py  # noqa: F401 optional
    except ImportError:
        return "not compared", ["  bytes differ; install hdf5-tools (h5dump) or python3-h5py "
                                "to compare the content"]
    return compare_hdf5_h5py(a, b)


def arrays_equal(a, b):
    import numpy

    a, b = numpy.asarray(a), numpy.asarray(b)
    # NaN (e.g. a field's default) equals NaN
    floats = a.dtype.kind == "f" and b.dtype.kind == "f"
    return a.shape == b.shape and numpy.array_equal(a, b, equal_nan=floats)


def compare_hdf5_h5py(a, b):
    import h5py
    import numpy

    diffs = []
    with h5py.File(a, "r") as fa, h5py.File(b, "r") as fb:
        names_a, names_b = [], []
        fa.visit(names_a.append)
        fb.visit(names_b.append)
        if sorted(names_a) != sorted(names_b):
            only = sorted(set(names_a) ^ set(names_b))
            return "DIFFERENT", [f"  objects only in one file: {only[:10]}"]
        for name in sorted(names_a):
            oa, ob = fa[name], fb[name]
            if isinstance(oa, h5py.Dataset):
                if oa.shape != ob.shape or oa.dtype != ob.dtype:
                    diffs.append(f"  {name}: shape/dtype {oa.shape}/{oa.dtype} vs "
                                 f"{ob.shape}/{ob.dtype}")
                elif not arrays_equal(oa[()], ob[()]):
                    diffs.append(f"  {name}: values differ")
            if sorted(oa.attrs) != sorted(ob.attrs) or not all(
                    arrays_equal(oa.attrs[k], ob.attrs[k]) for k in oa.attrs):
                diffs.append(f"  {name}: attributes differ")
            if len(diffs) >= 3:
                break
    return ("DIFFERENT", diffs) if diffs else ("same content (h5py)", [])


def compare_outputs(a, b, case):
    fmt = case_format(case)
    if fmt == "HDF5":
        return compare_hdf5(a, b)
    if filecmp.cmp(a, b, shallow=False):
        return "identical", []
    if fmt == "JSON" and json_lines_equal(a, b):
        return "same content (JSON)", []
    return "DIFFERENT", first_text_difference(a, b)


def cmd_diff(args):
    cases = parse_cases(args.cases)
    work_dir = args.work_dir or tempfile.mkdtemp(prefix="goby_log_convert_diff_")
    dirs = [os.path.join(work_dir, name) for name in ("a", "b")]
    for name, goby, d in zip(("a", "b"), (args.goby_a, args.goby_b), dirs):
        os.makedirs(d, exist_ok=True)
        print(f"{name}: {os.path.abspath(goby)} ({goby_version(goby)})")
    print_header()
    run_cases([args.goby_a, args.goby_b], args.input, cases, dirs, 1, True, args.direct,
              args.memory_max)
    failed = False
    print()
    for log in args.input:
        for case in cases:
            a, b = (output_path(d, log, case) for d in dirs)
            if not (os.path.exists(a) and os.path.exists(b)):
                verdict, detail = "MISSING OUTPUT", []
            else:
                verdict, detail = compare_outputs(a, b, case)
            failed |= verdict in ("DIFFERENT", "MISSING OUTPUT")
            print(f"{os.path.basename(log):<28} {case:<24} {verdict}")
            for line in detail:
                print(line)
            if not args.keep_outputs:
                for path in (a, b):
                    if os.path.exists(path):
                        os.remove(path)
    if not args.work_dir and not args.keep_outputs:
        shutil.rmtree(work_dir, ignore_errors=True)
    return 1 if failed else 0


def perf_usable():
    if not shutil.which("perf"):
        return False
    return subprocess.run(["perf", "stat", "-e", "task-clock", "true"],
                          capture_output=True).returncode == 0


def profile_with_perf(cmd, env, data_path, top):
    subprocess.run(["perf", "record", "-F", "999", "-g", "-o", data_path, "--"] + cmd, env=env,
                   stdout=subprocess.DEVNULL, check=True)
    report = subprocess.run(["perf", "report", "-i", data_path, "--stdio", "--no-children",
                             "--sort", "dso,symbol", "-g", "none", "--percent-limit", "0.5"],
                            capture_output=True, text=True)
    lines = [ln for ln in report.stdout.splitlines() if ln.strip() and not ln.startswith("#")]
    print("\n".join(lines[:top]))
    print(f"(full profile: perf report -i {data_path})")


GDB_SAMPLER = r"""
import collections, gdb, os, re, signal, threading
interval = float(os.environ["GOBY_PROFILE_INTERVAL"])
self_counts, total_counts, samples = collections.Counter(), collections.Counter(), 0
gdb.execute("set pagination off")
gdb.execute("handle SIGINT stop nopass print")
inferior = gdb.selected_inferior()
pid = inferior.pid

def short(name):
    name = re.sub(r"\(.*\)( const)?$", "", name)
    depth, out = 0, []
    for ch in name:
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth -= 1
        elif depth == 0:
            out.append(ch)
    return "".join(out)

while True:
    timer = threading.Timer(interval, lambda: os.kill(pid, signal.SIGINT))
    timer.start()
    try:
        gdb.execute("continue", to_string=True)
    except gdb.error:
        break
    finally:
        timer.cancel()
    if not inferior.is_valid() or inferior.pid == 0:
        break
    try:
        gdb.execute("thread 1", to_string=True)
        frame, seen, first = gdb.newest_frame(), set(), True
        while frame is not None:
            name = frame.name()
            name = short(name) if name else "?? (%s)" % os.path.basename(gdb.solib_name(frame.pc()) or "?")
            if first:
                self_counts[name] += 1
                first = False
            if name not in seen:
                total_counts[name] += 1
                seen.add(name)
            frame = frame.older()
        samples += 1
    except gdb.error:
        break

with open(os.environ["GOBY_PROFILE_OUT"], "w") as f:
    f.write(repr({"samples": samples, "self": dict(self_counts), "total": dict(total_counts)}))
"""


def profile_with_gdb(cmd, env, out_path, top, interval):
    import ast
    import ctypes

    def allow_any_ptracer():
        # Yama ptrace_scope=1 lets only ancestors attach; allow gdb to attach to this process
        pr_set_ptracer, pr_set_ptracer_any = 0x59616D61, -1
        ctypes.CDLL(None).prctl(pr_set_ptracer, ctypes.c_ulong(pr_set_ptracer_any & 0xFFFFFFFFFFFFFFFF), 0, 0, 0)

    script = out_path + ".gdb.py"
    with open(script, "w") as f:
        f.write(GDB_SAMPLER)
    proc = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, preexec_fn=allow_any_ptracer)
    gdb_env = dict(os.environ, GOBY_PROFILE_OUT=out_path, GOBY_PROFILE_INTERVAL=str(interval))
    subprocess.run(["gdb", "-q", "-batch", "-p", str(proc.pid), "-x", script], env=gdb_env,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    proc.wait()
    with open(out_path) as f:
        data = ast.literal_eval(f.read())
    n = max(data["samples"], 1)
    print(f"{data['samples']} samples every {interval} s (main thread)")
    print(f"{'self %':>7}  function")
    for name, count in sorted(data["self"].items(), key=lambda kv: -kv[1])[:top]:
        print(f"{100 * count / n:>6.1f}%  {name}")
    print(f"\n{'total %':>7}  function (inclusive)")
    for name, count in sorted(data["total"].items(), key=lambda kv: -kv[1])[:top * 2]:
        print(f"{100 * count / n:>6.1f}%  {name}")


def cmd_profile(args):
    cases = parse_cases(args.cases)
    work_dir = args.work_dir or tempfile.mkdtemp(prefix="goby_log_convert_profile_")
    os.makedirs(work_dir, exist_ok=True)
    profiler = args.profiler
    if profiler == "auto":
        profiler = "perf" if perf_usable() else "gdb"
        if profiler == "gdb" and not shutil.which("gdb"):
            sys.exit("Neither a usable perf (check kernel.perf_event_paranoid) nor gdb was found")
    env = tool_env(args.goby)
    for log in args.input:
        for case in cases:
            out = output_path(work_dir, log, case)
            # profile goby_log_tool itself: `goby log convert` only waits for it
            cmd = convert_command(args.goby, log, out, case, direct=True)
            print(f"\n=== {os.path.basename(log)} {case} ({profiler}) ===", flush=True)
            if profiler == "perf":
                profile_with_perf(cmd, env, out + ".perf.data", args.top)
            else:
                profile_with_gdb(cmd, env, out + ".profile", args.top, args.interval)
            if os.path.exists(out):
                os.remove(out)
    return 0


def cmd_smoke(args):
    os.makedirs(args.work_dir, exist_ok=True)
    log = os.path.join(args.work_dir, "smoke.goby")
    subprocess.run([args.generator, "--output", log, "--duration", "20"], check=True)
    print_header()
    results = run_cases([args.goby], [log], list(CASES), [args.work_dir], 1, False, False)
    results_path = os.path.join(args.work_dir, "results.json")
    write_results(results, machine_info(), results_path)
    compare_results(results_path, results)
    diff_args = argparse.Namespace(goby_a=args.goby, goby_b=args.goby, input=[log],
                                   cases="debug_text,json", work_dir=os.path.join(args.work_dir, "diff"),
                                   keep_outputs=True, direct=False, memory_max=None)
    if cmd_diff(diff_args) != 0:
        return 1
    with open(output_path(os.path.join(args.work_dir, "diff", "a"), log, "debug_text")) as f:
        lines = f.readlines()
    if len(lines) < 5000 or "| goby::benchmark::imu::raw::0 |" not in "".join(lines[:2000]):
        print("Unexpected DEBUG_TEXT output from the synthetic log")
        return 1
    return 0 if all(r["ok"] or r.get("unsupported") for r in results) else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    def common(p, goby=True, multi=False):
        if goby:
            p.add_argument("--goby", required=True, nargs="+" if multi else None,
                           help="`goby` binary to run (its directory must also hold the matching "
                           "goby_log_tool)" + ("; give several to alternate between them run by "
                           "run and compare each with the first" if multi else ""))
        p.add_argument("--input", "-i", nargs="+", required=True, help=".goby log(s)")
        p.add_argument("--cases", default="all", help=f"comma-separated, or 'all': {', '.join(CASES)}")
        p.add_argument("--work-dir", help="where outputs are written (default: a temporary "
                       "directory; DEBUG_TEXT/JSON outputs are several times the input size)")
        p.add_argument("--keep-outputs", action="store_true")
        p.add_argument("--memory-max", help="cap each conversion's memory (e.g. 7G) with "
                       "systemd-run --user --scope -p MemoryMax=... -p MemorySwapMax=0 "
                       "-p OOMPolicy=continue")
        p.add_argument("--direct", action="store_true", help="run goby_log_tool directly instead "
                       "of `goby log convert` (which polls its child every 100 ms)")

    p = sub.add_parser("run", help="time each case and write a results file")
    common(p, multi=True)
    p.add_argument("--output", "-o", help="results JSON (a .csv is written next to it)")
    p.add_argument("--repeat", type=int, default=1, help="runs per case; the median is reported")
    p.add_argument("--baseline", help="earlier results JSON to print the speed-up against")
    p.add_argument("--label", default="", help="free text stored in the results")
    p.set_defaults(func=cmd_run)

    p = sub.add_parser("compare", help="print speed-ups between two results files")
    p.add_argument("results")
    p.add_argument("--baseline", required=True)
    p.set_defaults(func=cmd_compare)

    p = sub.add_parser("diff", help="check two goby binaries produce the same outputs")
    p.add_argument("--goby-a", required=True, help="reference `goby` binary")
    p.add_argument("--goby-b", required=True, help="`goby` binary under test")
    common(p, goby=False)
    p.set_defaults(func=cmd_diff)

    p = sub.add_parser("profile", help="sample where goby_log_tool spends its time")
    common(p)
    p.add_argument("--profiler", choices=("auto", "perf", "gdb"), default="auto")
    p.add_argument("--interval", type=float, default=0.05, help="gdb sampling interval (s)")
    p.add_argument("--top", type=int, default=25)
    p.set_defaults(func=cmd_profile)

    p = sub.add_parser("smoke", help="quick self-test on a small generated log")
    p.add_argument("--generator", required=True)
    p.add_argument("--goby", required=True)
    p.add_argument("--work-dir", required=True)
    p.set_defaults(func=cmd_smoke)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
