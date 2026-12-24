#!/usr/bin/env python3
"""After a write, the system learns the new partition table even while one of the
drive's partitions is open: one partition at a time (BLKPG), the way partx -u does,
when the whole table can't be re-read (BLKRRPART says the drive is busy).

This needs root and a block device, so it runs only with SALVOR_LOOP_TESTS=1 as root,
which CI sets on a throwaway runner. The block device is a loop device backed by an
image file (losetup -P), never a real drive.

    sudo env SALVOR_LOOP_TESTS=1 python3 -I tests/engine/test_reread_loop.py path/to/salvor-engine
"""
import base64
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ENGINE = None
SECTOR = 512
MIB = 1024 * 1024
IMAGE_SIZE = 64 * MIB

# Partitions, in sectors: (start, count).
FIRST = (2048, 16384)
SECOND = (20480, 16384)
FIRST_MOVED = (4096, 8192)


def wanted():
    return os.environ.get("SALVOR_LOOP_TESTS") == "1" and hasattr(os, "geteuid") and os.geteuid() == 0


def b64(data):
    return base64.b64encode(data).decode()


def entry(start, count, kind=0x83):
    # Boot flag, CHS start, type, CHS end, LBA start, sector count. Linux reads the LBA fields.
    return struct.pack("<B3sB3sII", 0, b"\xfe\xff\xff", kind, b"\xfe\xff\xff", start, count)


def with_entries(sector0, entries):
    new = bytearray(sector0)
    for i in range(4):
        new[446 + 16 * i:462 + 16 * i] = entry(*entries[i]) if i < len(entries) else bytes(16)
    new[510:512] = b"\x55\xaa"
    return bytes(new)


def layout(*parts):
    """The layout commit takes: as Linux numbers the partitions, in bytes."""
    return [{"number": i + 1, "start": start * SECTOR, "size": count * SECTOR}
            for i, (start, count) in enumerate(parts) if count]


def settle():
    subprocess.run(["udevadm", "settle", "--timeout=10"], check=False)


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


@unittest.skipUnless(wanted(), "needs root and SALVOR_LOOP_TESTS=1 (CI only: it attaches a loop device)")
class RereadOnALoopDevice(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("SALVOR_TEST_DIR") or os.environ.get("RUNNER_TEMP") or None
        self.dir = tempfile.mkdtemp(prefix="salvor-loop-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.image = os.path.join(self.dir, "drive.img")
        self.backup = os.path.join(self.dir, "backup.json")
        self.held = []
        self.addCleanup(self.let_go)
        self.engine = Engine()
        self.addCleanup(self.engine.close)

    def attach(self, *parts):
        with open(self.image, "wb") as f:
            f.truncate(IMAGE_SIZE)
        script = "label: dos\n" + "".join(f"start={s}, size={n}, type=83\n" for s, n in parts)
        subprocess.run(["sfdisk", "-q", self.image], input=script.encode(), check=True)
        self.device = subprocess.run(["losetup", "-fP", "--show", self.image], capture_output=True, text=True,
                                     check=True).stdout.strip()
        self.addCleanup(subprocess.run, ["losetup", "-d", self.device], check=False)
        settle()
        self.assertEqual(self.system_layout(), layout(*parts))

    def system_layout(self):
        """The partitions the system knows on the loop device, as commit's layout."""
        name = os.path.basename(self.device)
        found = []
        for child in sorted(os.listdir(f"/sys/block/{name}")):
            folder = f"/sys/block/{name}/{child}"
            if not os.path.exists(f"{folder}/partition"):
                continue

            def read(what):
                with open(f"{folder}/{what}") as f:
                    return int(f.read())
            found.append({"number": read("partition"), "start": read("start") * SECTOR,
                          "size": read("size") * SECTOR})
        return sorted(found, key=lambda p: p["number"])

    def name(self, number):
        """The partition's name as Linux gives it: loop0p1."""
        return f"{os.path.basename(self.device)}p{number}"

    def hold(self, number):
        """Open a partition the way a file manager or udev would: not exclusively."""
        self.held.append(os.open(f"{self.device}p{number}", os.O_RDONLY))

    def let_go(self):
        for fd in self.held:
            os.close(fd)
        self.held = []

    def sector0(self):
        with open(self.device, "rb") as f:
            return f.read(SECTOR)

    def write(self, *parts):
        old = self.sector0()
        new = with_entries(old, parts)
        reply = self.engine.call("commit", path=self.device, backup=self.backup,
                                 changes=[{"offset": 0, "old": b64(old), "new": b64(new)}],
                                 layout=layout(*parts))
        self.assertIn("result", reply, reply)
        settle()
        return reply["result"]

    def test_a_new_partition_is_added_while_another_is_open(self):
        self.attach(FIRST)
        self.hold(1)
        result = self.write(FIRST, SECOND)
        self.assertEqual(result["reread"], "done", result)
        self.assertNotIn("reread_message", result)
        self.assertNotIn("reread_kept", result)
        self.assertEqual(self.system_layout(), layout(FIRST, SECOND))

    def test_a_partition_that_is_open_keeps_its_old_place(self):
        self.attach(FIRST, SECOND)
        self.hold(1)
        # Partition 1 moves (it can't while open) and partition 2 goes (it can).
        result = self.write(FIRST_MOVED)
        self.assertEqual(result["reread"], "partly", result)
        self.assertIn(f"except partition {self.name(1)}:", result["reread_message"])
        self.assertEqual(result["reread_kept"], [{"number": 1, "name": self.name(1)}])
        self.assertEqual(self.system_layout(), layout(FIRST))
        # Undo, with the layout from before: partition 2 comes back the same way.
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        reply = self.engine.call("undo", path=self.device, changes=backup["changes"], layout=layout(FIRST, SECOND))
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["reread"], "done", reply)
        settle()
        self.assertEqual(self.system_layout(), layout(FIRST, SECOND))

    def test_nothing_changes_while_the_only_partition_is_open(self):
        self.attach(FIRST)
        self.hold(1)
        result = self.write(FIRST_MOVED)
        self.assertEqual(result["reread"], "failed", result)
        self.assertIn(f"except partition {self.name(1)}:", result["reread_message"])
        self.assertEqual(result["reread_kept"], [{"number": 1, "name": self.name(1)}])
        self.assertEqual(self.system_layout(), layout(FIRST))

    def test_without_a_layout_the_old_answer_stands(self):
        self.attach(FIRST)
        self.hold(1)
        old = self.sector0()
        new = with_entries(old, [FIRST, SECOND])
        reply = self.engine.call("commit", path=self.device, backup=self.backup,
                                 changes=[{"offset": 0, "old": b64(old), "new": b64(new)}])
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["reread"], "failed", reply)
        self.assertIn("still using a partition", reply["result"]["reread_message"])
        self.assertEqual(self.system_layout(), layout(FIRST))

    def test_with_nothing_open_the_whole_table_is_read_again(self):
        self.attach(FIRST, SECOND)
        result = self.write(FIRST_MOVED)
        self.assertEqual(result["reread"], "done", result)
        self.assertEqual(self.system_layout(), layout(FIRST_MOVED))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_reread_loop.py path/to/salvor-engine")
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
