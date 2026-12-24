#!/usr/bin/env python3
"""Create image: create_image copies a partition, or the whole drive, byte for byte to an
image file (TestDisk's Image Creation), carries a stopped one on, and refuses what would
mix two drives in one file or write over the source.

    python3 -I tests/engine/test_image.py path/to/salvor-engine

Needs no other tools: the test drive is an image file with an MBR written here, so it
runs on Windows too. Read errors can't be made on an image file, so the skip-and-fill
path for a failing drive isn't tested here.
"""
import hashlib
import json
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ENGINE = None
MIB = 1024 * 1024
SECTOR = 512
SIZE = 48 * MIB
START = 2048                 # the partition's first sector
PART_SECTORS = 32 * MIB // SECTOR


class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)
        self.next_id = 1
        self.events = []
        assert "result" in self.call("hello", protocol=1)

    def send(self, method, **params):
        request_id = self.next_id
        self.next_id += 1
        self.proc.stdin.write(json.dumps({"id": request_id, "method": method, "params": params}).encode() + b"\n")
        self.proc.stdin.flush()
        return request_id

    def read(self):
        line = self.proc.stdout.readline()
        if not line:
            raise AssertionError("the engine stopped")
        return json.loads(line)

    def call(self, method, **params):
        request_id = self.send(method, **params)
        while True:
            msg = self.read()
            if msg.get("id") == request_id:
                return msg
            self.events.append(msg)

    def until(self, job, event):
        for e in self.events:
            if e.get("job") == job and e.get("event") == event:
                self.events.remove(e)
                return e
        while True:
            msg = self.read()
            if msg.get("job") == job and msg.get("event") == event:
                return msg
            self.events.append(msg)

    def start(self, method, **params):
        reply = self.call(method, **params)
        if "error" in reply:
            raise AssertionError(reply)
        return reply["result"]["job"]

    def job(self, method, **params):
        return self.until(self.start(method, **params), "job_finished")

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=60)
        self.proc.stdout.close()


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def read(path, offset=0, size=None):
    with open(path, "rb") as f:
        f.seek(offset)
        return f.read() if size is None else f.read(size)


class ImageTests(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("SALVOR_TEST_DIR") or None
        self.dir = tempfile.mkdtemp(prefix="salvor-image-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.drive = os.path.join(self.dir, "drive.img")
        # Random contents (seeded), so a byte out of place shows; an MBR with one FAT32
        # (LBA) partition, CHS fields marked unused as on any modern drive.
        data = bytearray(random.Random(7).randbytes(SIZE))
        mbr = bytearray(SECTOR)
        mbr[446:462] = struct.pack("<B3sB3sII", 0, b"\xfe\xff\xff", 0x0C, b"\xfe\xff\xff", START, PART_SECTORS)
        mbr[510:512] = b"\x55\xaa"
        data[0:SECTOR] = mbr
        with open(self.drive, "wb") as f:
            f.write(data)
        self.original = sha(self.drive)
        self.engine = Engine()
        self.addCleanup(self.engine.close)
        self.part = {"start": START, "size": PART_SECTORS * SECTOR}

    def tearDown(self):
        self.assertEqual(sha(self.drive), self.original, "the source changed")

    def out(self, name="copy.img"):
        return os.path.join(self.dir, name)

    def test_the_whole_drive(self):
        done = self.engine.job("create_image", path=self.drive, destination=self.out())
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual((done["bytes"], done["total"], done["read_errors"]), (SIZE, SIZE, 0), done)
        self.assertEqual(done["carried_on_from"], 0)
        self.assertEqual(sha(self.out()), self.original)
        self.assertIn("Image created successfully.", " ".join(done["messages"]))

    def test_a_partition_by_its_place_in_the_table(self):
        done = self.engine.job("create_image", path=self.drive, partition=self.part, destination=self.out())
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual(done["bytes"], PART_SECTORS * SECTOR)
        self.assertEqual(read(self.out()), read(self.drive, START * SECTOR, PART_SECTORS * SECTOR))

    def test_a_stopped_image_carried_on(self):
        # As a stop leaves it: the first part of the partition, an odd size.
        part = read(self.drive, START * SECTOR, PART_SECTORS * SECTOR)
        with open(self.out(), "wb") as f:
            f.write(part[:5 * MIB + 3 * SECTOR])
        done = self.engine.job("create_image", path=self.drive, partition=self.part, destination=self.out(),
                               resume=True)
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual(done["carried_on_from"], 5 * MIB + 3 * SECTOR)
        self.assertEqual(read(self.out()), part)

    def test_stop(self):
        job = self.engine.start("create_image", path=self.drive, destination=self.out())
        self.engine.call("job_stop", job=job)
        done = self.engine.until(job, "job_finished")
        # A small image may be done before Stop arrives; either way what's there is right,
        # and a stopped one carries on to the whole drive.
        self.assertIn(done["result"], ("stopped", "completed"), done)
        self.assertEqual(read(self.out()), read(self.drive, 0, done["bytes"]))
        if done["result"] == "stopped":
            done = self.engine.job("create_image", path=self.drive, destination=self.out(), resume=True)
            self.assertEqual(done["result"], "completed", done)
        self.assertEqual(sha(self.out()), self.original)

    def test_an_existing_file_is_not_written_over(self):
        with open(self.out(), "wb") as f:
            f.write(b"someone's file")
        done = self.engine.job("create_image", path=self.drive, destination=self.out())
        self.assertEqual((done["result"], done["code"]), ("failed", "exists"), done)
        self.assertEqual(read(self.out()), b"someone's file")

    def test_another_file_is_not_carried_on(self):
        with open(self.out(), "wb") as f:
            f.write(b"\x01" * MIB)
        done = self.engine.job("create_image", path=self.drive, partition=self.part, destination=self.out(),
                               resume=True)
        self.assertEqual((done["result"], done["code"]), ("failed", "not_this_image"), done)
        self.assertEqual(read(self.out()), b"\x01" * MIB)

    def test_a_finished_image_has_nothing_left(self):
        shutil.copyfile(self.drive, self.out())
        done = self.engine.job("create_image", path=self.drive, destination=self.out(), resume=True)
        self.assertEqual((done["result"], done["code"]), ("failed", "exists"), done)

    @unittest.skipIf(os.name == "nt", "Windows has no inode numbers to tell the same file by")
    def test_not_onto_itself(self):
        done = self.engine.job("create_image", path=self.drive, destination=self.drive, resume=True)
        self.assertEqual((done["result"], done["code"]), ("failed", "same_file"), done)

    def test_places_it_cannot_write(self):
        done = self.engine.job("create_image", path=self.drive, destination=self.dir)
        self.assertEqual((done["result"], done["code"]), ("failed", "bad_params"), done)
        done = self.engine.job("create_image", path=self.drive, destination=os.path.join(self.dir, "no", "copy.img"))
        self.assertEqual((done["result"], done["code"]), ("failed", "cannot_write"), done)

    def test_bad_params(self):
        for params in ({"path": self.drive},
                       {"destination": self.out()},
                       {"path": self.drive, "destination": self.out(), "resume": "yes"},
                       {"path": self.drive, "destination": self.out(), "partition": 3},
                       {"path": self.drive, "destination": self.out(), "changes": []}):
            reply = self.engine.call("create_image", **params)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (params, reply))
        done = self.engine.job("create_image", path=self.drive, destination=self.out(),
                               partition={"start": START + 8, "size": PART_SECTORS * SECTOR})
        self.assertEqual((done["result"], done["code"]), ("failed", "no_partition"), done)
        self.assertFalse(os.path.exists(self.out()))


if __name__ == "__main__":
    ENGINE = sys.argv.pop(1)
    unittest.main(verbosity=2)
