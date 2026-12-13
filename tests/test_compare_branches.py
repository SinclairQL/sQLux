import csv
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))

from compare_branches import (
    TRACE_FIELDS,
    ComparisonError,
    compare_traces,
    make_run_config,
    parse_trace,
    parse_args,
    resolve_mdv_file,
    validate_flash_workload,
)


class TraceParsingTests(unittest.TestCase):
    def write_trace(self, rows):
        temporary = tempfile.NamedTemporaryFile(mode="w", newline="", delete=False)
        self.addCleanup(Path(temporary.name).unlink, missing_ok=True)
        writer = csv.DictWriter(temporary, fieldnames=TRACE_FIELDS)
        writer.writeheader()
        writer.writerows(rows)
        temporary.close()
        return Path(temporary.name)

    def row(self, capture, frame, now, pixel="abc", phase=0):
        return {
            "capture": capture,
            "frame": frame,
            "snapshot": frame - 1,
            "now": now,
            "frame_len": 1000,
            "flash_phase": phase,
            "mode8_lines": 256,
            "flashbits": 10,
            "raw_fnv64": "1234",
            "pixel_fnv64": pixel,
        }

    def test_parse_trace_requires_exact_contiguous_frame_count(self):
        path = self.write_trace([self.row(1, 20, 100), self.row(2, 22, 200)])

        with self.assertRaisesRegex(ComparisonError, "contiguous"):
            parse_trace(path, expected_frames=2)

    def test_parse_trace_requires_the_requested_number_of_rows(self):
        path = self.write_trace([self.row(1, 20, 100)])

        with self.assertRaisesRegex(ComparisonError, "expected 2 rows"):
            parse_trace(path, expected_frames=2)

    def test_compare_reports_timing_and_screen_mismatches(self):
        reference = [self.row(1, 20, 100), self.row(2, 21, 200)]
        candidate = [self.row(1, 20, 101, "def"), self.row(2, 21, 200)]

        differences = compare_traces(reference, candidate)

        self.assertEqual(len(differences), 1)
        self.assertEqual(differences[0]["frame"], 20)
        self.assertEqual(set(differences[0]["fields"]), {"now", "pixel_fnv64"})

    def test_compare_accepts_identical_traces(self):
        rows = [self.row(1, 20, 100), self.row(2, 21, 200)]

        self.assertEqual(compare_traces(rows, rows), [])

    def test_flash_workload_requires_visible_pixel_change_between_phases(self):
        rows = [
            self.row(index + 1, 100 + index, index * 100, phase=index % 2)
            for index in range(32)
        ]

        with self.assertRaisesRegex(ComparisonError, "pixel output.*flash phase"):
            validate_flash_workload(rows, "fixture")


class MdvImageConfigTests(unittest.TestCase):
    def test_default_fixture_uses_the_mdvs_device_prefix_only_in_boot_command(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            run_dir = root / "run"
            repo = Path(__file__).resolve().parent.parent

            make_run_config(run_dir, repo)

            self.assertEqual(
                (run_dir / "mdv3" / "BOOT").read_text(),
                "100 LRUN mdv3_flash_test_bas\n",
            )
            self.assertTrue((run_dir / "mdv3" / "flash_test_bas").is_file())

    def test_static_text_fixture_is_booted_without_an_mdv_image(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            run_dir = root / "run"
            repo = Path(__file__).resolve().parent.parent

            config = make_run_config(
                run_dir,
                repo,
                static_text=True,
            )

            settings = config.read_text()
            self.assertIn("BOOT_DEVICE = MDV3", settings)
            self.assertIn("DEVICE = MDV3,", settings)
            self.assertNotIn("BOOT_DEVICE = MDV1", settings)
            self.assertEqual(
                (run_dir / "mdv3" / "BOOT").read_text(),
                "100 LRUN mdv3_stxt\n",
            )
            self.assertTrue((run_dir / "mdv3" / "stxt").is_file())

    def test_mdv_file_defaults_to_static_text_fixture(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            image = root / "workload.mdv"
            image.write_bytes(b"fixture image")
            run_dir = root / "run"
            repo = Path(__file__).resolve().parent.parent

            config = make_run_config(
                run_dir,
                repo,
                mdv_file=resolve_mdv_file(image),
                mdv_reverse=True,
            )

            copied_image = run_dir / "mdv1.mdv"
            settings = config.read_text()
            self.assertEqual(copied_image.read_bytes(), image.read_bytes())
            self.assertIn(f"MDV1 = {copied_image}", settings)
            self.assertIn("BOOT_DEVICE = MDV3", settings)
            self.assertIn("MDV_REVERSE = 1", settings)
            self.assertIn("DEVICE = MDV3,", settings)
            self.assertEqual(
                (run_dir / "mdv3" / "BOOT").read_text(),
                "100 LRUN mdv3_stxt\n",
            )
            self.assertTrue((run_dir / "mdv3" / "stxt").is_file())

    def test_explicit_mdv_boot_uses_the_image_as_boot_device(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            image = root / "workload.mdv"
            image.write_bytes(b"fixture image")
            run_dir = root / "run"
            repo = Path(__file__).resolve().parent.parent

            config = make_run_config(
                run_dir,
                repo,
                mdv_file=resolve_mdv_file(image),
                boot_mdv_image=True,
            )

            settings = config.read_text()
            self.assertIn("BOOT_DEVICE = MDV1", settings)
            self.assertNotIn("DEVICE = MDV3,", settings)

    def test_mdv_file_requires_an_existing_mdv_path(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            wrong_extension = root / "workload.img"
            wrong_extension.write_bytes(b"image")

            with self.assertRaisesRegex(ComparisonError, "must be an .mdv file"):
                resolve_mdv_file(wrong_extension)
            with self.assertRaisesRegex(ComparisonError, "does not exist"):
                resolve_mdv_file(root / "missing.mdv")

    def test_static_text_can_be_combined_with_an_mdv_image(self):
        args = parse_args(["--static-text", "--mdv-file", "workload.mdv"])
        self.assertTrue(args.static_text)
        self.assertFalse(args.boot_mdv_image)

    def test_booting_the_mdv_image_requires_an_image_and_conflicts_with_static_text(self):
        with self.assertRaises(SystemExit):
            parse_args(["--boot-mdv-image"])
        with self.assertRaises(SystemExit):
            parse_args(
                ["--mdv-file", "workload.mdv", "--boot-mdv-image", "--static-text"]
            )
        with self.assertRaises(SystemExit):
            parse_args(["--mdv-file", "workload.mdv", "--boot-command", "MODE 8"])


if __name__ == "__main__":
    unittest.main()
