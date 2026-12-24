#!/usr/bin/env python3
"""Writing to a drive on Windows: its volumes are locked and taken offline first, a file
left open on one stops the write, and the volumes come back afterwards.

The drive is a virtual disk: an image file (VHD) that Windows attaches as a drive with
diskpart. It needs admin rights, so it runs only with SALVOR_VHD_TESTS=1, which CI sets
on a throwaway runner. No real drive is written.

    set SALVOR_VHD_TESTS=1
    python -I tests/engine/test_windows_drive.py path/to/salvor-engine.exe
"""
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

ENGINE = None
SECTOR = 512


def wanted():
    if os.name != "nt" or os.environ.get("SALVOR_VHD_TESTS") != "1":
        return False
    import ctypes
    return bool(ctypes.windll.shell32.IsUserAnAdmin())


def system32(*parts):
    return os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", *parts)


def b64(data):
    return base64.b64encode(data).decode()


def flipped(sector, at):
    """The sector with one byte of boot code changed: nothing reads it on this disk."""
    new = bytearray(sector)
    new[at] ^= 0xFF
    return bytes(new)


def read_sector(path, offset=0):
    with open(path, "rb", buffering=0) as f:
        f.seek(offset)
        return f.read(SECTOR)


def diskpart(*commands):
    script = os.path.join(tempfile.gettempdir(), "salvor-diskpart.txt")
    with open(script, "w", encoding="ascii") as f:
        f.write("\n".join(commands) + "\n")
    run = subprocess.run([system32("diskpart.exe"), "/s", script], capture_output=True, text=True)
    os.remove(script)
    if run.returncode != 0:
        raise AssertionError(f"diskpart failed ({run.returncode}):\n{run.stdout}\n{run.stderr}")
    return run.stdout


class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)
        self.next_id = 1
        assert "result" in self.call("hello", protocol=1)

    def call(self, method, **params):
        request_id = self.next_id
        self.next_id += 1
        self.proc.stdin.write(json.dumps({"id": request_id, "method": method, "params": params}).encode() + b"\n")
        self.proc.stdin.flush()
        while True:
            line = self.proc.stdout.readline()
            if not line:
                raise AssertionError("the engine stopped")
            msg = json.loads(line)
            if msg.get("id") == request_id:
                return msg

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=30)
        self.proc.stdout.close()


@unittest.skipUnless(wanted(), "needs Windows, admin rights and SALVOR_VHD_TESTS=1 (CI only: it attaches a VHD)")
class WritingToADrive(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        base = os.environ.get("RUNNER_TEMP") or os.environ.get("SALVOR_TEST_DIR") or None
        cls.dir = tempfile.mkdtemp(prefix="salvor-vhd-", dir=base)
        # diskpart wants a full path with backslashes; MSYS2's Python joins paths with "/".
        cls.vhd = os.path.abspath(os.path.join(cls.dir, "drive.vhd")).replace("/", "\\")
        cls.letter = next(L for L in "STUVWXYZ"[::-1] if not os.path.exists(f"{L}:\\"))
        diskpart(f'create vdisk file="{cls.vhd}" maximum=100 type=fixed',
                 f'select vdisk file="{cls.vhd}"', "attach vdisk", "convert mbr", "create partition primary",
                 "format fs=fat32 quick label=SALVOR", f"assign letter={cls.letter}")
        number = subprocess.run([system32("WindowsPowerShell", "v1.0", "powershell.exe"), "-NoProfile", "-Command",
                                 f"(Get-Partition -DriveLetter {cls.letter}).DiskNumber"],
                                capture_output=True, text=True, check=True).stdout.strip()
        cls.drive = rf"\\.\PhysicalDrive{int(number)}"
        cls.volume = rf"\\.\{cls.letter}:"
        cls.kept = f"{cls.letter}:\\kept.txt"
        with open(cls.kept, "w") as f:
            f.write("kept")

    @classmethod
    def tearDownClass(cls):
        diskpart(f'select vdisk file="{cls.vhd}"', "detach vdisk")
        shutil.rmtree(cls.dir, True)

    def setUp(self):
        self.backup = os.path.join(self.dir, f"{self._testMethodName}.json")
        self.engine = Engine()
        self.addCleanup(self.engine.close)

    def commit(self, path, old, new):
        return self.engine.call("commit", path=path, backup=self.backup,
                                changes=[{"offset": 0, "old": b64(old), "new": b64(new)}])

    def undo(self, path):
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        reply = self.engine.call("undo", path=path, changes=backup["changes"])
        self.assertIn("result", reply, reply)
        return reply["result"]

    def volume_is_back(self):
        # The volume mounts again when something opens it; give Windows a moment.
        for _ in range(50):
            try:
                with open(self.kept) as f:
                    return f.read() == "kept"
            except OSError:
                time.sleep(0.2)
        return False

    def test_a_drive_is_written_with_its_volume_locked(self):
        old = read_sector(self.drive)
        new = flipped(old, 0x100)
        reply = self.commit(self.drive, old, new)
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["reread"], "done", reply)
        self.assertEqual(read_sector(self.drive), new)
        self.assertTrue(self.volume_is_back(), "the volume didn't come back after the write")
        self.assertEqual(self.undo(self.drive)["reread"], "done")
        self.assertEqual(read_sector(self.drive), old)
        self.assertTrue(self.volume_is_back(), "the volume didn't come back after undo")

    def test_a_file_left_open_stops_the_write(self):
        old = read_sector(self.drive)
        with open(f"{self.letter}:\\held.txt", "w") as held:
            held.write("open")
            held.flush()
            reply = self.commit(self.drive, old, flipped(old, 0x100))
        self.assertEqual(reply.get("error", {}).get("code"), "in_use", reply)
        self.assertIn(f"{self.letter}:", reply["error"]["message"])
        self.assertEqual(read_sector(self.drive), old)
        self.assertFalse(os.path.exists(self.backup), "a refused write left a backup")
        self.assertTrue(self.volume_is_back())

    def test_a_volume_is_written_locked(self):
        # The FAT32 boot sector's boot code, on the volume itself.
        old = read_sector(self.volume)
        new = flipped(old, 0x100)
        reply = self.commit(self.volume, old, new)
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["reread"], "not_needed", reply)
        self.assertTrue(self.volume_is_back(), "the volume didn't come back after the write")
        self.assertEqual(read_sector(self.volume), new)
        self.undo(self.volume)
        self.assertTrue(self.volume_is_back(), "the volume didn't come back after undo")
        self.assertEqual(read_sector(self.volume), old)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_windows_drive.py path/to/salvor-engine")
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
