#!/usr/bin/env python3
"""Identify files: salvor-engine fidentify, PhotoRec's fidentify built into the engine.

    python3 -I tests/engine/test_identify.py path/to/salvor-engine

The files are made here, from the deep-scan tests' samples, with the wrong extensions:
fidentify must tell each by what's inside it, check whole files (--check), read the
date inside them (--time), keep to the formats asked for (+ext), and walk folders.
--json is Salvor's addition (docs/testdisk-fork.md): one JSON object per file.
"""
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_deepscan import SAMPLES  # noqa: E402  (the same sample files)

ENGINE = None


def fidentify(*args, cwd):
    run = subprocess.run([ENGINE, "fidentify", *args], cwd=cwd, capture_output=True, timeout=60)
    if run.returncode != 0:
        raise AssertionError(f"fidentify failed ({run.returncode}): {run.stderr.decode(errors='replace')}")
    return run.stdout.decode()


def by_name(output):
    rows = [json.loads(line) for line in output.splitlines() if line.strip()]
    return {os.path.basename(r["file"]): r for r in rows}


class IdentifyTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="salvor-identify-", dir=os.environ.get("SALVOR_TEST_DIR"))
        self.files = os.path.join(self.dir, "files")
        os.makedirs(os.path.join(self.files, "deeper"))
        # Each sample under a name that says nothing about it.
        for i, (name, data) in enumerate(SAMPLES.items()):
            sub = "deeper" if i % 2 else ""
            with open(os.path.join(self.files, sub, f"file{i}.dat"), "wb") as f:
                f.write(data)
        with open(os.path.join(self.files, "words.dat"), "wb") as f:
            f.write(b"\x01\x02\x03 not any known format \xfe\xff" * 10)
        open(os.path.join(self.files, "nothing.dat"), "wb").close()

    def tearDown(self):
        import shutil
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_tells_each_file_by_its_contents(self):
        found = by_name(fidentify("--json", self.files, cwd=self.dir))
        expected = {f"file{i}.dat": name.rsplit(".", 1)[1] for i, name in enumerate(SAMPLES)}
        for name, extension in expected.items():
            self.assertEqual(found[name]["extension"], extension, name)
            self.assertTrue(found[name]["description"], name)
            self.assertNotIn("size", found[name])
        self.assertIsNone(found["words.dat"]["extension"])
        self.assertIsNone(found["nothing.dat"]["extension"])
        self.assertTrue(found["nothing.dat"]["empty"])
        # Folders are walked; the JSON run leaves no fidentify.log behind.
        self.assertEqual(len(found), len(SAMPLES) + 2)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "fidentify.log")))

    def test_check_finds_where_each_file_ends(self):
        png = SAMPLES["photo.png"]
        with open(os.path.join(self.files, "cut.dat"), "wb") as f:
            f.write(png[: len(png) // 2])
        with open(os.path.join(self.files, "padded.dat"), "wb") as f:
            f.write(png + b"\0" * 4096)
        found = by_name(fidentify("--json", "--check", self.files, cwd=self.dir))
        for i, (name, data) in enumerate(SAMPLES.items()):
            row = found[f"file{i}.dat"]
            self.assertEqual((row["size"], row["file_size"]), (len(data), len(data)), name)
        # Cut short: the format's own end is missing, so the file is no good.
        self.assertEqual(found["cut.dat"]["size"], 0)
        # With more after it: the file ends where PNG's IEND says.
        self.assertEqual((found["padded.dat"]["size"], found["padded.dat"]["file_size"]), (len(png), len(png) + 4096))

    def test_time_is_the_date_inside_the_file(self):
        found = by_name(fidentify("--json", "--time", self.files, cwd=self.dir))
        zip_name = f"file{list(SAMPLES).index('notes.zip')}.dat"
        # The ZIP's entries were written moments ago, dated in local time.
        self.assertIn("time", found[zip_name])
        self.assertLess(abs(found[zip_name]["time"] - time.time()), 2 * 86400)

    def test_only_the_formats_asked_for(self):
        found = by_name(fidentify("--json", "+png", self.files, cwd=self.dir))
        for i, name in enumerate(SAMPLES):
            row = found[f"file{i}.dat"]
            self.assertEqual(row["extension"], "png" if name.endswith(".png") else None, name)

    def test_names_that_need_escaping(self):
        odd = os.path.join(self.files, 'say "hi"\\there.dat') if os.name != "nt" else os.path.join(self.files, "say hi.dat")
        with open(odd, "wb") as f:
            f.write(SAMPLES["chart.png"])
        found = by_name(fidentify("--json", self.files, cwd=self.dir))
        self.assertEqual(found[os.path.basename(odd)]["extension"], "png")

    def test_upstreams_own_output(self):
        # Without --json, fidentify prints as upstream does, and writes its log where
        # it's run.
        out = fidentify("--check", os.path.join(self.files, "file0.dat"), cwd=self.dir)
        self.assertRegex(out.strip(), r"file0\.dat: png file_size=%d$" % len(SAMPLES["photo.png"]))
        self.assertTrue(os.path.exists(os.path.join(self.dir, "fidentify.log")))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
