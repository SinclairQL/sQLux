# Differential Test Skills

Use this guide when running, extending, or debugging `compare_branches.py`.

## Purpose

The harness builds two local Git refs in isolated source/build/run directories, runs the same guest workload, and compares consecutive emulated frame timing and rendered pixels. It is a regression comparison, not a host-performance benchmark.

## Choose a workload

- With no workload flags, the harness runs the deterministic flashing/static BASIC fixture on MDV3 and applies the active Mode 8 and flash-phase checks.
- `--static-text` runs the fixed-text BASIC fixture without an MDV image.
- `--mdv-file path.mdv` copies the image into each run as MDV1 but, by default, boots the fixed-text fixture from MDV3. This avoids time-varying content in the image while retaining it as mounted input.
- Add `--boot-mdv-image` to explicitly boot the supplied MDV image. Its screen may depend on host time. `--boot-command` is valid only with this option.
- `--mdv-reverse` changes the mounted image's sector order. The original input file is copied, not modified.

Example deterministic MDV comparison:

```sh
python3 tests/compare_branches.py \
  --baseline origin/master \
  --candidate HEAD \
  --mdv-file /path/to/workload.mdv \
  --frames 1000
```

## Comparison guarantees

- Require exactly the requested number of trace rows with contiguous guest-frame IDs.
- Compare all trace fields frame-by-frame, including emulated cycle timing and rendered-pixel hashes.
- Flash-fixture runs wait for a stable active Mode 8 screen and validate the flash workload. Non-flash workloads use the configurable warmup gate (`--warmup-frames`, default 200) and skip flash-specific checks.
- The QL cursor may blink during the fixed-text workload; the displayed text itself does not use the host clock.

## Safe maintenance

- Keep frame-trace instrumentation in `tests/differential_trace.h` and `tests/differential_trace.inc`. `compare_branches.py` injects it into archived source copies; do not add test-only tracing to normal emulator sources.
- Keep each ref's build, writable MDV copy, logs, and trace in separate work directories. Never run the two refs against the same writable guest image.
- Preserve QDOS device naming: `mdv3_` in a boot command selects MDV3; the host-backed MDV3 directory contains the file without that device prefix. The static fixture uses the short guest name `mdv3_stxt` and host file `stxt`.
- Update the unit tests and this guide when workload selection or trace requirements change.

## Verify

Run the harness unit tests:

```sh
python3 -m unittest discover -s tests -p 'test_*.py' -v
```

Run a comparison with an explicit, empty artifact directory if you want to keep build and trace artifacts:

```sh
python3 tests/compare_branches.py \
  --baseline origin/master \
  --candidate HEAD \
  --static-text \
  --frames 64 \
  --work-dir /path/to/new-artifact-directory
```

The harness reports the artifact path. Inspect `summary.json`, both `frames.csv` files, and the emulator/build logs when investigating a mismatch. A successful process exit requires the completion marker and exact frame count, not just emulator startup.

## Requirements

Git refs must be available locally. The host needs Python 3.10+, CMake, a C compiler, and SDL3 development files.
