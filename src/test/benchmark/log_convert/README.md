# `goby log convert` benchmark

Built with `-Denable_testing=ON`, like the tests:

- `goby_benchmark_log_generator`: writes a synthetic `.goby` log through `LogEntry` and the Protobuf/DCCL log plugins. About 100 group/type pairs: IMU and attitude at 10–50 Hz, GPS fixes with repeated satellites, process health, spectra and mission plans at 0.1–1 Hz, Poisson-timed events, DCCL intervehicle messages, and every 10 s an intervehicle `Subscription` of 70–100 kB whose metadata nests dozens of `FileDescriptorProto`s (as in real logs, where these can be most of the file). Output is deterministic for a given `--seed` on a given platform. About 70 kB and 360 entries per simulated second: `--size_mb 200` is 48 minutes and 1.05 million entries.
- `log_convert_benchmark.py` (python3, standard library only): times, diffs and profiles `goby log convert`.

`ctest -L benchmark` runs a smoke test of both on a 20-second log.

## Generate a log

```bash
goby_benchmark_log_generator --output synthetic_200MB.goby --size_mb 200
goby_benchmark_log_generator --output synthetic_1h.goby --duration 3600 --seed 2
```

## Time each format

```bash
log_convert_benchmark.py run --goby build/bin/goby -i synthetic_200MB.goby \
    --work-dir /path/with/space --output results.json [--baseline baseline.json] [--repeat 3]
```

Cases (`--cases`, comma-separated, default all): `debug_text`, `debug_text_regex` (all four regex options set, matching everything), `json`, `hdf5`, `hdf5_chunk100`, `hdf5_chunk1000`, `hdf5_chunk10000`, `hdf5_chunk10000_gzip1`.

For each case it records wall time, user and system CPU, peak RSS (of `goby` and the `goby_log_tool` it runs, from `wait4`) and the output size, prints a table and writes `results.json` and `results.csv`. The input is read once beforehand so every case starts from a warm page cache. `goby log convert` runs the `goby_log_tool` found in `PATH`, so the script puts the `--goby` binary's directory first. `--direct` runs `goby_log_tool` itself, without the parent's 100 ms polling.

A case fails when the command, or the `goby_log_tool` that `goby log convert` starts, exits non-zero, or the output is missing or empty. Before Goby 3.8.0, `goby log convert` exited 0 even when its `goby_log_tool` was killed (e.g. out of memory, leaving an empty `.h5`), so the script runs it through a small stand-in `goby_log_tool` that records the real one's exit status.

`--memory-max 7G` runs each conversion under `systemd-run --user --scope -p MemoryMax=7G -p MemorySwapMax=0 -p OOMPolicy=continue`, so a conversion that runs away (the `hdf5` case on a large log) is killed and reported instead of taking the machine down. The limit counts page cache too, so keep it well above a few hundred MB.

Give `--goby` several binaries (`--goby /usr/bin/goby build/bin/goby`) to alternate between them run by run, so they share the machine's load and temperature, and print each one's speed-up over the first. On a shared or laptop machine this is far more reliable than comparing with a results file from another time: wall times there varied by up to 2x between runs.

`compare results.json --baseline baseline.json` prints the speed-up per case from two results files.

## Check outputs match

```bash
log_convert_benchmark.py diff --goby-a /usr/bin/goby --goby-b build/bin/goby -i synthetic_200MB.goby
```

DEBUG_TEXT is compared byte for byte, JSON byte for byte then line by line as parsed JSON. HDF5 is compared byte for byte and, where the bytes differ (as for chunked files), by content with `h5dump` (package `hdf5-tools`) or `h5py`; with neither, such cases are reported as not compared.

## Profile

```bash
log_convert_benchmark.py profile --goby build/bin/goby -i synthetic_200MB.goby --cases debug_text,hdf5
```

This uses `perf record -g` when `perf` may run (`kernel.perf_event_paranoid` of 2 or lower: `sudo sysctl kernel.perf_event_paranoid=1`), and otherwise samples the main thread's stack with `gdb` every `--interval` seconds (default 0.05). Build with `-DCMAKE_BUILD_TYPE=RelWithDebInfo` for useful names.

By hand:

```bash
perf record -F 999 -g -- build/bin/goby_log_tool synthetic_200MB.goby out.txt --format DEBUG_TEXT
perf report --no-children --sort dso,symbol    # self time per function
perf report --children                         # time per stage, including callees

valgrind --tool=callgrind build/bin/goby_log_tool small.goby out.h5 --format HDF5
callgrind_annotate callgrind.out.<pid> | head -40   # or kcachegrind
```

Callgrind runs 20–50 times slower, so give it a log of a few minutes (`--duration 120`).

## Raspberry Pi

The script needs only python3. Copy the generator and script along with the `goby` and `goby_log_tool` under test (or build on the Pi), then:

```bash
log_convert_benchmark.py run --goby /usr/bin/goby -i /path/to/real.goby --work-dir /path/with/space \
    --memory-max 3G --output pi.json
```

On a 4 GB Pi the `hdf5` cases can run out of memory on a large log; with `--memory-max` they are reported as killed and the rest still run.

`baseline-x86_64.json` holds results for a 200 MB and an 800 MB synthetic log on an x86-64 development machine.
