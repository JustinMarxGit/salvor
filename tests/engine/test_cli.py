#!/usr/bin/env python3
"""Command-line mode: salvor-engine testdisk and salvor-engine photorec.

    python3 -I tests/engine/test_cli.py path/to/salvor-engine

TestDisk's and PhotoRec's own command lines, built into the engine without a terminal
interface (testdisk.c and phmain.c with main renamed). They behave as stock TestDisk
built without ncurses: /list and /cmd work, and a write happens only when the commands
say noconfirm. The drives here are image files made in the test; most need mkfs.vfat
(and mtools to put a photo in and delete it).
"""
import hashlib
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest

ENGINE = None
SECTOR = 512
START = 2048                 # the partition's first sector
PART_SECTORS = 40960         # 20 MiB
SIZE = 24 * 1024 * 1024      # the drive
HERE = os.path.dirname(os.path.abspath(__file__))
PHOTO = os.path.join(HERE, "photos", "cat.jpg")   # CC0, see its .license


def have(*tools):
    return all(shutil.which(t) for t in tools)


def needs(*tools):
    return unittest.skipUnless(have(*tools) or os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"),
                               "needs " + " and ".join(tools))


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def entry(start, size, kind=0x06, boot=0x80):
    # CHS fields left as LBA-only markers (0xFE 0xFF 0xFF): TestDisk reads the LBA ones.
    return struct.pack("<B3sB3sII", boot, b"\xfe\xff\xff", kind, b"\xfe\xff\xff", start, size)


class CliTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="salvor-cli-", dir=os.environ.get("SALVOR_TEST_DIR"))
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.drive = os.path.join(self.dir, "drive.img")

    def run_engine(self, *args, timeout=120):
        run = subprocess.run([ENGINE, *args], cwd=self.dir, capture_output=True, timeout=timeout)
        return run.returncode, run.stdout.decode(errors="replace"), run.stderr.decode(errors="replace")

    def make_drive(self, photo=False):
        """An MBR with one FAT16 partition labelled SDCARD at sector 2048. With photo, a
        CC0 photo is copied in and deleted, so only a carver can bring it back."""
        fs = os.path.join(self.dir, "part.img")
        with open(fs, "wb") as f:
            f.truncate(PART_SECTORS * SECTOR)
        subprocess.run(["mkfs.vfat", "-F", "16", "-n", "SDCARD", fs], check=True, capture_output=True)
        if photo:
            env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
            subprocess.run(["mcopy", "-i", fs, PHOTO, "::/cat.jpg"], check=True, capture_output=True, env=env)
            subprocess.run(["mdel", "-i", fs, "::/cat.jpg"], check=True, capture_output=True, env=env)
        mbr = bytearray(SECTOR)
        mbr[446:462] = entry(START, PART_SECTORS)
        mbr[510:512] = b"\x55\xaa"
        with open(self.drive, "wb") as f:
            f.truncate(SIZE)
            f.write(mbr)
            f.seek(START * SECTOR)
            with open(fs, "rb") as src:
                shutil.copyfileobj(src, f)
        os.remove(fs)

    def table(self):
        with open(self.drive, "rb") as f:
            mbr = f.read(SECTOR)
        return [struct.unpack_from("<II", mbr, 446 + 16 * i + 8) for i in range(4)]

    # ---- the basics ---------------------------------------------------------------------

    def test_versions(self):
        code, out, _ = self.run_engine("testdisk", "/version")
        self.assertEqual(code, 0)
        self.assertIn("TestDisk", out)
        code, out, _ = self.run_engine("photorec", "/version")
        self.assertEqual(code, 0)
        self.assertIn("PhotoRec", out)

    def test_usage_names_the_command_lines(self):
        code, _, err = self.run_engine("no-such-thing")
        self.assertEqual(code, 2)
        for name in ("testdisk", "photorec", "fidentify"):
            self.assertIn(name, err)

    @needs("mkfs.vfat")
    def test_list_shows_the_partition(self):
        self.make_drive()
        before = sha(self.drive)
        code, out, _ = self.run_engine("testdisk", "/list", self.drive)
        self.assertEqual(code, 0)
        self.assertIn("FAT16", out)
        self.assertIn("SDCARD", out)
        self.assertEqual(sha(self.drive), before)

    # ---- /cmd: reading, and writing only when told noconfirm ----------------------------

    @needs("mkfs.vfat")
    def test_analyse_and_search_change_nothing(self):
        self.make_drive()
        before = sha(self.drive)
        code, _, _ = self.run_engine("testdisk", "/log", "/cmd", self.drive, "partition_i386,analyze,search")
        self.assertEqual(code, 0)
        with open(os.path.join(self.dir, "testdisk.log"), errors="replace") as f:
            log = f.read()
        self.assertIn("Analyse", log)
        self.assertIn("SDCARD", log)
        self.assertEqual(sha(self.drive), before)

    @needs("mkfs.vfat")
    def test_write_needs_noconfirm(self):
        self.make_drive()
        with open(self.drive, "r+b") as f:     # the partition table goes
            f.seek(446)
            f.write(bytes(64))
        wiped = sha(self.drive)

        code, _, _ = self.run_engine("testdisk", "/cmd", self.drive, "partition_i386,analyze,search,write")
        self.assertEqual(code, 0)
        self.assertEqual(sha(self.drive), wiped, "wrote without noconfirm")

        code, _, _ = self.run_engine("testdisk", "/cmd", self.drive, "partition_i386,analyze,search,noconfirm,write")
        self.assertEqual(code, 0)
        self.assertIn((START, PART_SECTORS), self.table())

    # ---- PhotoRec ----------------------------------------------------------------------

    @needs("mkfs.vfat", "mcopy", "mdel")
    def test_photorec_brings_back_a_deleted_photo(self):
        self.make_drive(photo=True)
        before = sha(self.drive)
        os.mkdir(os.path.join(self.dir, "out"))   # PhotoRec makes recup.1 but not the folder above it
        code, _, err = self.run_engine("photorec", "/log", "/d", os.path.join(self.dir, "out", "recup"), "/cmd",
                                       self.drive, "partition_i386,1,options,paranoid,"
                                       "fileopt,everything,disable,jpg,enable,search")
        self.assertEqual(code, 0, err)
        with open(PHOTO, "rb") as f:
            photo = f.read()
        found = []
        for root, _, files in os.walk(os.path.join(self.dir, "out")):
            for name in files:
                with open(os.path.join(root, name), "rb") as f:
                    found.append(f.read())
        self.assertIn(photo, found)
        self.assertTrue(os.path.exists(os.path.join(self.dir, "photorec.log")))
        self.assertEqual(sha(self.drive), before)

    @unittest.skipIf(os.name == "nt", "signals as on Linux")
    def test_photorec_stops_on_ctrl_c_and_keeps_a_session(self):
        # A large sparse drive, so the search is still running when it's told to stop.
        # Its own process group: PhotoRec's handler signals the whole group the second time.
        big = os.path.join(self.dir, "big.img")
        with open(big, "wb") as f:
            f.truncate(64 * 1024 ** 3)
        os.mkdir(os.path.join(self.dir, "out"))
        proc = subprocess.Popen([ENGINE, "photorec", "/log", "/d", os.path.join(self.dir, "out", "recup"),
                                 "/cmd", big, "partition_none,search"],
                                cwd=self.dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                start_new_session=True)
        try:
            time.sleep(2)
            self.assertIsNone(proc.poll(), "the search ended before it could be stopped")
            proc.send_signal(signal.SIGINT)
            self.assertEqual(proc.wait(timeout=60), 0)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        with open(os.path.join(self.dir, "photorec.log"), errors="replace") as f:
            self.assertIn("SIGINT detected", f.read())
        self.assertTrue(os.path.exists(os.path.join(self.dir, "photorec.ses")))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main()
