# Cross-branch timing and screen comparison

`compare_branches.py` builds two Git refs in isolated source/build/run directories,
boots the same QL BASIC Mode 8 flash fixture, and compares per-frame emulated
cycle timing and rendered pixels. It is intended for comparing sQLux revisions,
not host wall-clock performance.

Run from the repository root:

```sh
python3 tests/compare_branches.py \
  --baseline origin/master \
  --candidate mcp-bridge \
  --frames 1000
```

To compare a deterministic static BASIC text screen instead of the flash
fixture:

```sh
python3 tests/compare_branches.py \
  --baseline origin/master \
  --candidate mcp-bridge \
  --static-text \
  --frames 1000
```

To mount a supplied cartridge image while comparing the static-text workload
(the default whenever `--mdv-file` is used):

```sh
python3 tests/compare_branches.py \
  --baseline origin/master \
  --candidate mcp-bridge \
  --mdv-file /path/to/workload.mdv \
  --warmup-frames 200 \
  --frames 1000
```

The MDV image is copied into a separate run directory and mounted as MDV1; the
original image is not modified. By default, the harness boots the static BASIC
fixture from MDV3, so the mounted image's clock or other changing content does
not affect the comparison. Add `--mdv-reverse` to reverse the mounted image's
sector order. To explicitly boot the supplied image instead, add
`--boot-mdv-image`; that workload may display host time. `--boot-command '...'`
can be used with `--boot-mdv-image` to provide a QDOS BASIC startup command.
Use `--static-text` without `--mdv-file` to run the same clock-free workload
without mounting an image. Non-flash runs use `--warmup-frames` (default 200)
and skip flash-specific assertions.

The frame count is configurable with `--frames` (default: 1000). Use `--timeout`
to set the per-build/run timeout, `--jobs` to set CMake parallelism, and
`--work-dir` to choose a new directory for artifacts. Without `--work-dir`,
the script creates and keeps a temporary workspace and prints its path.

Without `--mdv-file`, the test uses the repository's Minerva and TK236 ROMs,
PAL timing at `SPEED=1`, headless SDL, isolated writable MDV directories, and a
deterministic BASIC program that holds a flashing and a static text row on
screen. A startup gate
waits for eight stable, active Mode 8 frames. Once collection starts, every
frame-start row is kept; frame IDs must be contiguous and every row must still
show the expected Mode 8 flash workload. Runs of 32 frames or more must include
a flash-phase transition and distinct rendered-pixel hashes across the phases.
With `--static-text`, or with `--mdv-file` unless `--boot-mdv-image` is
specified, a separate BASIC fixture prints fixed text in Mode 8 and loops; the
generic warmup gate is used and flash-specific assertions are skipped. The QL
cursor may blink, but the displayed text does not depend on the host clock.
Only the explicit `--boot-mdv-image` mode runs the image's own workload, which
may include time-varying content such as a host-clock display.

Each CSV row records the guest frame counter, completed-snapshot counter,
emulated cycle timestamp and frame length, flash phase, Mode 8 line/flash-bit
counts, a raw-screen hash, and a hash of the decoded pixel buffer. The script
requires exactly the requested number of rows and compares every field. The
emulator exits after writing the requested rows. Artifacts include both build
logs, both emulator logs, both traces, and a JSON summary.

The tracer is injected only into archived source copies under the workspace;
it is not compiled into normal sQLux builds. Refs must be available locally and
CMake, a C compiler, SDL3 development files, Git, and Python 3.10 or later are
required.
