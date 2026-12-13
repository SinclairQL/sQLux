#!/usr/bin/env python3
"""Build and compare deterministic timing/screen traces from two sQLux refs."""

from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path
from typing import Any

TRACE_FIELDS = (
    "capture",
    "frame",
    "snapshot",
    "now",
    "frame_len",
    "flash_phase",
    "mode8_lines",
    "flashbits",
    "raw_fnv64",
    "pixel_fnv64",
)
INTEGER_FIELDS = TRACE_FIELDS[:-2]
COMPARISON_FIELDS = TRACE_FIELDS
FIXTURE_DIR = Path(__file__).resolve().parent / "fixtures"
SUPPORT_FILES = ("differential_trace.h", "differential_trace.inc")


class ComparisonError(RuntimeError):
    """A requested comparison could not be run or validated."""


def parse_trace(path: Path | str, expected_frames: int) -> list[dict[str, Any]]:
    """Load a trace and require exactly N contiguous guest frame IDs."""
    path = Path(path)
    try:
        with path.open(newline="", encoding="ascii") as stream:
            reader = csv.DictReader(stream)
            if tuple(reader.fieldnames or ()) != TRACE_FIELDS:
                raise ComparisonError(f"{path}: unexpected CSV columns")
            rows = []
            for line_number, row in enumerate(reader, start=2):
                try:
                    parsed = dict(row)
                    for field in INTEGER_FIELDS:
                        parsed[field] = int(row[field])
                except (TypeError, ValueError) as error:
                    raise ComparisonError(
                        f"{path}:{line_number}: invalid numeric trace field"
                    ) from error
                rows.append(parsed)
    except OSError as error:
        raise ComparisonError(f"cannot read trace {path}: {error}") from error

    if len(rows) != expected_frames:
        raise ComparisonError(
            f"{path}: expected {expected_frames} rows, found {len(rows)}"
        )
    for index, row in enumerate(rows):
        if row["capture"] != index + 1:
            raise ComparisonError(
                f"{path}: capture IDs are not contiguous at row {index + 1}"
            )
        if index and row["frame"] != rows[index - 1]["frame"] + 1:
            raise ComparisonError(
                f"{path}: guest frame IDs are not contiguous between rows "
                f"{index} and {index + 1}"
            )
    return rows


def compare_traces(
    reference: list[dict[str, Any]], candidate: list[dict[str, Any]]
) -> list[dict[str, Any]]:
    """Return every differing row and field, retaining the first frame."""
    differences = []
    for index in range(max(len(reference), len(candidate))):
        if index >= len(reference) or index >= len(candidate):
            differences.append(
                {
                    "capture": index + 1,
                    "frame": (reference if index < len(reference) else candidate)[index]["frame"],
                    "fields": {
                        "row": (
                            "present" if index < len(reference) else "missing",
                            "present" if index < len(candidate) else "missing",
                        )
                    },
                }
            )
            continue
        left, right = reference[index], candidate[index]
        fields = {
            name: (left[name], right[name])
            for name in COMPARISON_FIELDS
            if left[name] != right[name]
        }
        if fields:
            differences.append(
                {"capture": index + 1, "frame": left["frame"], "fields": fields}
            )
    return differences


def validate_flash_workload(rows: list[dict[str, Any]], label: str) -> None:
    invalid = [
        (row["capture"], row["mode8_lines"], row["flashbits"])
        for row in rows
        if row["mode8_lines"] != 256 or row["flashbits"] == 0
    ]
    if invalid:
        raise ComparisonError(
            f"{label} left the active Mode 8 flash workload at captured rows "
            f"{invalid[:5]} (total {len(invalid)})"
        )
    if len(rows) < 32:
        return

    phases = [row["flash_phase"] for row in rows]
    phase_transitions = sum(
        phases[index] != phases[index - 1] for index in range(1, len(phases))
    )
    if phase_transitions == 0:
        raise ComparisonError(
            f"{label} flash phase did not change in {len(rows)} captured frames"
        )
    pixels_by_phase = {
        phase: {row["pixel_fnv64"] for row in rows if row["flash_phase"] == phase}
        for phase in (0, 1)
    }
    if not pixels_by_phase[0] or not pixels_by_phase[1] or (
        pixels_by_phase[0] == pixels_by_phase[1]
    ):
        raise ComparisonError(
            f"{label} rendered pixel output does not change with flash phase"
        )


def run_checked(
    command: list[str], *, cwd: Path, log_path: Path, timeout: int
) -> None:
    with log_path.open("w", encoding="utf-8") as log:
        try:
            result = subprocess.run(
                command,
                cwd=cwd,
                stdout=log,
                stderr=subprocess.STDOUT,
                timeout=timeout,
                check=False,
            )
        except subprocess.TimeoutExpired as error:
            raise ComparisonError(
                f"command timed out after {timeout}s; see {log_path}: {command}"
            ) from error
    if result.returncode:
        tail = "\n".join(log_path.read_text(errors="replace").splitlines()[-30:])
        raise ComparisonError(
            f"command exited {result.returncode}; see {log_path}\n{tail}"
        )


def resolve_ref(repo: Path, ref: str) -> str:
    result = subprocess.run(
        ["git", "rev-parse", "--verify", "--end-of-options", f"{ref}^{{commit}}"],
        cwd=repo,
        check=False,
        capture_output=True,
        text=True,
    )
    if result.returncode:
        raise ComparisonError(f"cannot resolve Git ref {ref!r}: {result.stderr.strip()}")
    return result.stdout.strip()


def resolve_mdv_file(value: Path | str) -> Path:
    try:
        path = Path(value).expanduser().resolve(strict=True)
    except OSError as error:
        raise ComparisonError(f"MDV file does not exist: {value}") from error
    if not path.is_file():
        raise ComparisonError(f"MDV path is not a regular file: {path}")
    if path.suffix.lower() != ".mdv":
        raise ComparisonError(f"must be an .mdv file: {path}")
    return path


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def archive_ref(repo: Path, revision: str, destination: Path) -> None:
    destination.mkdir(parents=True)
    archive_path = destination.parent / f"{destination.name}.tar"
    try:
        with archive_path.open("wb") as archive_stream:
            result = subprocess.run(
                ["git", "archive", "--format=tar", revision],
                cwd=repo,
                stdout=archive_stream,
                stderr=subprocess.PIPE,
                check=False,
            )
        if result.returncode:
            raise ComparisonError(
                f"git archive failed for {revision}: "
                f"{result.stderr.decode(errors='replace').strip()}"
            )
        with tarfile.open(archive_path, "r:") as archive:
            if sys.version_info >= (3, 12):
                archive.extractall(destination, filter="data")
            else:
                # The tar stream is generated locally by `git archive`.
                archive.extractall(destination)
    finally:
        archive_path.unlink(missing_ok=True)


def inject_trace(source: Path) -> None:
    path = source / "src" / "SDL3screen.c"
    text = path.read_text(encoding="utf-8")

    def replace_once(old: str, new: str, label: str) -> None:
        nonlocal text
        if text.count(old) != 1:
            raise ComparisonError(
                f"{path}: expected one {label} instrumentation anchor, "
                f"found {text.count(old)}"
            )
        text = text.replace(old, new, 1)

    replace_once(
        '#include "QL_screen.h"\n',
        '#include "QL_screen.h"\n'
        '#ifdef SQLUX_DIFF_TRACE\n'
        '#include "../tests/differential_trace.h"\n'
        '#endif\n',
        "trace header",
    )
    replace_once(
        "\tsnap_front = snap_back;\n\tsnap_back ^= 1;\n\tsnap_active = false;\n",
        "\tsnap_front = snap_back;\n\tsnap_back ^= 1;\n\tsnap_active = false;\n"
        "#ifdef SQLUX_DIFF_TRACE\n\tsqlux_diff_trace_present();\n#endif\n",
        "snapshot callback",
    )
    replace_once(
        "\tsnap_flash[snap_back] = (++snap_frames & BIT(4)) != 0;\n",
        "\tsnap_flash[snap_back] = (++snap_frames & BIT(4)) != 0;\n"
        "#ifdef SQLUX_DIFF_TRACE\n\tsqlux_diff_trace_frame(now, frame_len);\n#endif\n",
        "frame-start callback",
    )
    replace_once(
        "\nstatic void QLSDLUpdatePixelBuffer()\n",
        "\n#ifdef SQLUX_DIFF_TRACE\n"
        '#include "../tests/differential_trace.inc"\n'
        "#endif\n"
        "\nstatic void QLSDLUpdatePixelBuffer()\n",
        "trace implementation",
    )
    path.write_text(text, encoding="utf-8")


def prepare_source(repo: Path, ref: str, side_dir: Path) -> tuple[str, Path]:
    revision = resolve_ref(repo, ref)
    source = side_dir / "src"
    archive_ref(repo, revision, source)
    tests_dir = source / "tests"
    tests_dir.mkdir(exist_ok=True)
    for filename in SUPPORT_FILES:
        shutil.copy2(Path(__file__).resolve().parent / filename, tests_dir / filename)
    inject_trace(source)
    return revision, source


def make_run_config(
    run_dir: Path,
    repo: Path,
    *,
    mdv_file: Path | None = None,
    mdv_reverse: bool = False,
    static_text: bool = False,
    boot_mdv_image: bool = False,
) -> Path:
    run_dir.mkdir(parents=True, exist_ok=True)
    if boot_mdv_image and mdv_file is None:
        raise ComparisonError("booting an MDV image requires --mdv-file")
    if boot_mdv_image and static_text:
        raise ComparisonError("static-text mode cannot boot from an MDV image")

    use_static_text = static_text or (mdv_file is not None and not boot_mdv_image)

    if mdv_file is None:
        for name in ("mdv1", "mdv2", "mdv3"):
            (run_dir / name).mkdir(parents=True, exist_ok=True)
        if use_static_text:
            shutil.copy2(
                FIXTURE_DIR / "BOOT_static_text", run_dir / "mdv3" / "BOOT"
            )
            shutil.copy2(
                FIXTURE_DIR / "static_text_bas",
                run_dir / "mdv3" / "stxt",
            )
        else:
            shutil.copy2(FIXTURE_DIR / "BOOT", run_dir / "mdv3" / "BOOT")
            shutil.copy2(
                FIXTURE_DIR / "flash_test_bas",
                run_dir / "mdv3" / "flash_test_bas",
            )
        devices = [
            f"DEVICE = MDV1,{run_dir / 'mdv1'},qdos-like",
            f"DEVICE = MDV2,{run_dir / 'mdv2'},qdos-like",
            f"DEVICE = MDV3,{run_dir / 'mdv3'},qdos-like",
            "BOOT_DEVICE = MDV3",
        ]
    else:
        image_copy = run_dir / "mdv1.mdv"
        shutil.copy2(mdv_file, image_copy)
        devices = [f"MDV1 = {image_copy}", f"MDV_REVERSE = {int(mdv_reverse)}"]
        if use_static_text:
            (run_dir / "mdv3").mkdir(parents=True, exist_ok=True)
            shutil.copy2(FIXTURE_DIR / "BOOT_static_text", run_dir / "mdv3" / "BOOT")
            shutil.copy2(FIXTURE_DIR / "static_text_bas", run_dir / "mdv3" / "stxt")
            devices.extend(
                (
                    f"DEVICE = MDV3,{run_dir / 'mdv3'},qdos-like",
                    "BOOT_DEVICE = MDV3",
                )
            )
        else:
            devices.append("BOOT_DEVICE = MDV1")
    config = run_dir / "sqlux.ini"
    config.write_text(
        "\n".join(
            (
                f"ROMDIR = {repo / 'roms'}/",
                "SYSROM = Minerva_1.98a1.bin",
                "ROMIM = TK236.rom",
                "RAMTOP = 4096",
                "FAST_STARTUP = 1",
                *devices,
                "WIN_SIZE = 2x",
                "FILTER = 0",
                "FIXASPECT = 1",
                "SPEED = 1",
                "ZX8301_CONTENTION = 1",
                "SOUND = 0",
                "",
            )
        ),
        encoding="utf-8",
    )
    return config


def run_snapshot(
    label: str,
    source: Path,
    run_dir: Path,
    repo: Path,
    frames: int,
    jobs: int,
    timeout: int,
    mdv_file: Path | None,
    mdv_reverse: bool,
    static_text: bool,
    boot_mdv_image: bool,
    warmup_frames: int,
    boot_command: str | None,
) -> list[dict[str, Any]]:
    run_dir.mkdir(parents=True, exist_ok=True)
    build = source / "build-differential"
    configure_log = run_dir / "cmake-configure.log"
    build_log = run_dir / "cmake-build.log"
    run_checked(
        [
            "cmake",
            "-S",
            str(source),
            "-B",
            str(build),
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCMAKE_C_FLAGS=-DSQLUX_DIFF_TRACE",
        ],
        cwd=source,
        log_path=configure_log,
        timeout=timeout,
    )
    run_checked(
        ["cmake", "--build", str(build), "--target", "sqlux", "--parallel", str(jobs)],
        cwd=source,
        log_path=build_log,
        timeout=timeout,
    )

    config = make_run_config(
        run_dir,
        repo,
        mdv_file=mdv_file,
        mdv_reverse=mdv_reverse,
        static_text=static_text,
        boot_mdv_image=boot_mdv_image,
    )
    trace = run_dir / "frames.csv"
    stdout_log = run_dir / "sqlux.stdout.log"
    stderr_log = run_dir / "sqlux.stderr.log"
    environment = os.environ.copy()
    environment.update(
        {
            "SDL_VIDEODRIVER": "dummy",
            "SDL_AUDIODRIVER": "dummy",
            "SQLUX_DIFF_TRACE": str(trace),
            "SQLUX_DIFF_FRAMES": str(frames),
            "SQLUX_DIFF_STARTUP_FRAMES": "5000",
            "SQLUX_DIFF_WARMUP_FRAMES": str(warmup_frames),
            "SQLUX_DIFF_REQUIRE_FLASH": "0" if mdv_file or static_text else "1",
        }
    )
    command = [str(build / "sqlux"), "-f", str(config)]
    if boot_command:
        command.extend(("-b", boot_command))
    with stdout_log.open("w", encoding="utf-8") as stdout, stderr_log.open(
        "w", encoding="utf-8"
    ) as stderr:
        try:
            result = subprocess.run(
                command,
                cwd=run_dir,
                env=environment,
                stdout=stdout,
                stderr=stderr,
                timeout=timeout,
                check=False,
            )
        except subprocess.TimeoutExpired as error:
            raise ComparisonError(
                f"{label} emulator timed out after {timeout}s; see {stderr_log}"
            ) from error
    if result.returncode:
        detail = "\n".join(stderr_log.read_text(errors="replace").splitlines()[-30:])
        raise ComparisonError(
            f"{label} emulator exited {result.returncode}; see {stderr_log}\n{detail}"
        )
    marker = f"SQLUX_DIFF_TRACE_COMPLETE frames={frames} "
    if marker not in stderr_log.read_text(errors="replace"):
        raise ComparisonError(f"{label} did not emit the exact completion marker")

    rows = parse_trace(trace, frames)
    if mdv_file is None and not static_text:
        try:
            validate_flash_workload(rows, label)
        except ComparisonError as error:
            raise ComparisonError(f"{error}; see {trace}") from error
    return rows


def summarize(rows: list[dict[str, Any]]) -> dict[str, Any]:
    deltas = [rows[i]["now"] - rows[i - 1]["now"] for i in range(1, len(rows))]
    snapshot_steps = [
        rows[i]["snapshot"] - rows[i - 1]["snapshot"]
        for i in range(1, len(rows))
    ]
    return {
        "frames": len(rows),
        "frame_range": [rows[0]["frame"], rows[-1]["frame"]],
        "frame_step_values": sorted(
            {rows[i]["frame"] - rows[i - 1]["frame"] for i in range(1, len(rows))}
        ),
        "cycle_delta_range": [min(deltas), max(deltas)] if deltas else None,
        "flash_phases": sorted({row["flash_phase"] for row in rows}),
        "phase_transitions": sum(
            rows[index]["flash_phase"] != rows[index - 1]["flash_phase"]
            for index in range(1, len(rows))
        ),
        "snapshot_step_values": sorted(set(snapshot_steps)),
        "unique_pixel_hashes": len({row["pixel_fnv64"] for row in rows}),
    }


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", default="origin/master", help="baseline Git ref")
    parser.add_argument("--candidate", default="HEAD", help="candidate Git ref")
    parser.add_argument("--frames", type=int, default=1000, help="consecutive frames to compare")
    parser.add_argument("--mdv-file", type=Path, help="MDV image to mount as MDV1")
    parser.add_argument(
        "--static-text",
        action="store_true",
        help="run a deterministic static-text BASIC fixture instead of the default flash fixture",
    )
    parser.add_argument(
        "--boot-mdv-image",
        action="store_true",
        help="boot the supplied MDV image instead of the default static-text fixture",
    )
    parser.add_argument("--mdv-reverse", action="store_true", help="reverse MDV sector order")
    parser.add_argument("--boot-command", help="QDOS BASIC command for --boot-mdv-image")
    parser.add_argument(
        "--warmup-frames", type=int, default=200,
        help="frames to skip before sampling the non-flash workload",
    )
    parser.add_argument("--timeout", type=int, default=240, help="timeout per build/run in seconds")
    parser.add_argument(
        "--jobs", type=int, default=min(os.cpu_count() or 1, 8),
        help="parallel build jobs",
    )
    parser.add_argument("--work-dir", type=Path, help="new directory for build and trace artifacts")
    args = parser.parse_args(argv)
    if args.frames < 1 or args.frames > 0xFFFFFFFF:
        parser.error("--frames must be between 1 and 4294967295")
    if args.warmup_frames < 0 or args.warmup_frames > 0xFFFFFFFF:
        parser.error("--warmup-frames must be between 0 and 4294967295")
    if args.timeout < 1 or args.jobs < 1:
        parser.error("--timeout and --jobs must be positive integers")
    if args.mdv_reverse and not args.mdv_file:
        parser.error("--mdv-reverse requires --mdv-file")
    if args.boot_mdv_image and not args.mdv_file:
        parser.error("--boot-mdv-image requires --mdv-file")
    if args.boot_mdv_image and args.static_text:
        parser.error("--boot-mdv-image cannot be combined with --static-text")
    if args.boot_command and not args.boot_mdv_image:
        parser.error("--boot-command requires --boot-mdv-image")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        mdv_file = resolve_mdv_file(args.mdv_file) if args.mdv_file else None
        static_text = args.static_text or (
            mdv_file is not None and not args.boot_mdv_image
        )
        repo = Path(
            subprocess.run(
                ["git", "rev-parse", "--show-toplevel"],
                cwd=Path(__file__).resolve().parent.parent,
                check=True,
                capture_output=True,
                text=True,
            ).stdout.strip()
        )
        if args.work_dir:
            work_dir = args.work_dir.resolve()
            if work_dir.exists() and any(work_dir.iterdir()):
                raise ComparisonError(f"work directory is not empty: {work_dir}")
            work_dir.mkdir(parents=True, exist_ok=True)
        else:
            work_dir = Path(tempfile.mkdtemp(prefix="sqlux-differential-"))
        baseline_dir = work_dir / "baseline"
        candidate_dir = work_dir / "candidate"
        baseline_sha, baseline_src = prepare_source(repo, args.baseline, baseline_dir)
        candidate_sha, candidate_src = prepare_source(repo, args.candidate, candidate_dir)
        print(f"Artifacts: {work_dir}")
        print(f"Baseline:  {args.baseline} ({baseline_sha})")
        print(f"Candidate: {args.candidate} ({candidate_sha})")
        print(f"Frames:    {args.frames}")
        if mdv_file:
            print(f"MDV1:      {mdv_file} (SHA-256 {sha256_file(mdv_file)})")
            print(f"Warmup:    {args.warmup_frames} frames")
        if static_text:
            print("Workload:  static text fixture")

        baseline_rows = run_snapshot(
            "baseline",
            baseline_src,
            baseline_dir / "run",
            repo,
            args.frames,
            args.jobs,
            args.timeout,
            mdv_file,
            args.mdv_reverse,
            static_text,
            args.boot_mdv_image,
            args.warmup_frames,
            args.boot_command,
        )
        candidate_rows = run_snapshot(
            "candidate",
            candidate_src,
            candidate_dir / "run",
            repo,
            args.frames,
            args.jobs,
            args.timeout,
            mdv_file,
            args.mdv_reverse,
            static_text,
            args.boot_mdv_image,
            args.warmup_frames,
            args.boot_command,
        )
        differences = compare_traces(baseline_rows, candidate_rows)
        summary = {
            "workload": (
                {
                    "type": "static-text-fixture",
                    "warmup_frames": args.warmup_frames,
                    **(
                        {
                            "mdv_image": str(mdv_file),
                            "mdv_sha256": sha256_file(mdv_file),
                            "mdv_reverse": args.mdv_reverse,
                        }
                        if mdv_file
                        else {}
                    ),
                }
                if static_text
                else (
                    {"type": "flash-fixture"}
                    if mdv_file is None
                    else {
                        "type": "mdv-image",
                        "path": str(mdv_file),
                        "sha256": sha256_file(mdv_file),
                        "reverse": args.mdv_reverse,
                        "warmup_frames": args.warmup_frames,
                        "boot_command": args.boot_command,
                    }
                )
            ),
            "baseline": {"ref": args.baseline, "commit": baseline_sha, **summarize(baseline_rows)},
            "candidate": {"ref": args.candidate, "commit": candidate_sha, **summarize(candidate_rows)},
            "differences": len(differences),
            "first_difference": differences[0] if differences else None,
        }
        (work_dir / "summary.json").write_text(
            json.dumps(summary, indent=2) + "\n", encoding="utf-8"
        )
        print(json.dumps(summary, indent=2))
        if differences:
            return 1
        print("Result: identical timing and screen traces for all captured frames.")
        return 0
    except (ComparisonError, OSError, subprocess.CalledProcessError) as error:
        print(f"comparison failed: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
