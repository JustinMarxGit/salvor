#!/usr/bin/env python3
"""Disk tools: the choices a person makes for one drive (geometry, sector size, TestDisk's
/safe and /direct) reach every request that opens it; the sector viewer (TestDisk's hidden
Editor); a partition at an offset given by hand (TestDisk's addpart), browsed and checked
like any other; each partition's header saved to header.log (TestDisk's /saveheader).

    python3 -I tests/engine/test_disk_tools.py path/to/salvor-engine

The test drive is an image file with an MBR written here, so most of it runs on Windows
too. A partition at an offset needs mkfs.vfat; O_DIRECT needs a folder whose filesystem
takes it (not tmpfs), and Linux.
"""
import base64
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
START = 2048
PART_SECTORS = 32 * MIB // SECTOR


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

    def ok(self, method, **params):
        reply = self.call(method, **params)
        if "error" in reply:
            raise AssertionError(reply)
        return reply["result"]

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=60)
        self.proc.stdout.close()


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def chs(lba, heads=16, sectors=63):
    c = lba // (heads * sectors)
    return bytes([(lba // sectors) % heads, ((c >> 2) & 0xC0) | (lba % sectors + 1), c & 0xFF])


def direct_io_works(folder):
    if not hasattr(os, "O_DIRECT"):
        return False
    probe = os.path.join(folder, "direct-probe")
    with open(probe, "wb") as f:
        f.write(b"\0" * 4096)
    try:
        os.close(os.open(probe, os.O_RDONLY | os.O_DIRECT))
        return True
    except OSError:
        return False
    finally:
        os.remove(probe)


class DiskToolsTests(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("SALVOR_TEST_DIR") or None
        self.dir = tempfile.mkdtemp(prefix="salvor-disktools-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.drive = os.path.join(self.dir, "drive.img")
        # Random contents (seeded), an MBR with one FAT32 (LBA) partition whose CHS fields
        # say 16 heads, as an old drive's table would.
        self.data = bytearray(random.Random(11).randbytes(SIZE))
        mbr = bytearray(SECTOR)
        end = START + PART_SECTORS - 1
        mbr[446:462] = struct.pack("<B3sB3sII", 0, chs(START), 0x0C, chs(end), START, PART_SECTORS)
        mbr[510:512] = b"\x55\xaa"
        self.data[0:SECTOR] = mbr
        with open(self.drive, "wb") as f:
            f.write(self.data)
        self.original = sha(self.drive)
        self.engine = Engine()
        self.addCleanup(self.engine.close)

    def tearDown(self):
        self.assertEqual(sha(self.drive), self.original, "the source changed")

    # ---- the drive's own choices -------------------------------------------------------

    def test_a_geometry_chosen_for_the_drive(self):
        plain = self.engine.ok("open_source", path=self.drive)
        chosen = self.engine.ok("open_source", path=self.drive, disk={"geometry": {"heads": 64, "sectors": 32}})
        self.assertEqual((chosen["geometry"]["heads"], chosen["geometry"]["sectors"]), (64, 32), chosen["geometry"])
        # cylinders worked out from the size, as TestDisk does when only heads and sectors change
        self.assertEqual(chosen["geometry"]["cylinders"], SIZE // SECTOR // (64 * 32))
        self.assertEqual([(p["start"], p["size"]) for p in chosen["partitions"]],
                         [(p["start"], p["size"]) for p in plain["partitions"]])
        # all three given: TestDisk takes the drive's size from them
        small = self.engine.ok("open_source", path=self.drive,
                               disk={"geometry": {"cylinders": 10, "heads": 16, "sectors": 63}})
        self.assertEqual(small["geometry"], {"cylinders": 10, "heads": 16, "sectors": 63})
        self.assertEqual(small["source"]["size"], 10 * 16 * 63 * SECTOR)

    def test_a_sector_size_chosen_for_the_drive(self):
        result = self.engine.ok("open_source", path=self.drive, disk={"sector_size": 4096})
        self.assertEqual(result["source"]["sector_size"], 4096)
        # the table's sector numbers are read as 4 KiB sectors, as on a 4Kn drive
        self.assertEqual([(p["start"], p["size"]) for p in result["partitions"]], [(START, PART_SECTORS * 4096)])
        # TestDisk sizes the drive in whole cylinders after a change, rounded up: past the
        # real end there's nothing to read
        g = result["geometry"]
        track = g["heads"] * g["sectors"]
        self.assertEqual(g["cylinders"], -(-(SIZE // 4096) // track))
        self.assertEqual(result["source"]["size"], g["cylinders"] * track * 4096)
        self.assertGreater(result["source"]["size"], SIZE)
        last = self.engine.ok("read_sectors", path=self.drive, lba=SIZE // 4096 - 1, disk={"sector_size": 4096})
        self.assertEqual(base64.b64decode(last["data"]), bytes(self.data[SIZE - 4096:SIZE]))
        self.assertEqual((last["sectors"], last["real_sectors"]), (result["source"]["size"] // 4096, SIZE // 4096))
        past = self.engine.call("read_sectors", path=self.drive, lba=SIZE // 4096, disk={"sector_size": 4096})
        self.assertEqual(past.get("error", {}).get("code"), "read_failed", past)
        self.assertIn("past the drive's real end", past["error"]["message"])

    def test_safe_skips_the_geometry_the_table_suggests(self):
        plain = self.engine.ok("open_source", path=self.drive)
        safe = self.engine.ok("open_source", path=self.drive, disk={"safe": True})
        self.assertNotEqual(plain["geometry"], safe["geometry"])
        self.assertEqual(safe["geometry"]["cylinders"], SIZE // SECTOR // (255 * 63))

    def test_direct_io(self):
        if not direct_io_works(self.dir):
            self.skipTest("O_DIRECT isn't available in " + self.dir)
        plain = self.engine.ok("open_source", path=self.drive)
        direct = self.engine.ok("open_source", path=self.drive, disk={"direct": True})
        self.assertEqual(direct["partitions"], plain["partitions"])
        sector = self.engine.ok("read_sectors", path=self.drive, lba=START, count=3, disk={"direct": True})
        self.assertEqual(base64.b64decode(sector["data"]), bytes(self.data[START * SECTOR:(START + 3) * SECTOR]))

    def test_the_choices_reach_the_other_requests(self):
        checked = self.engine.ok("check_partitions", path=self.drive, disk={"sector_size": 4096})
        self.assertEqual(checked["partitions"][0]["size"], PART_SECTORS * 4096)
        boot = self.engine.call("check_boot", path=self.drive, partition={"start": START, "size": PART_SECTORS * SECTOR},
                                disk={"sector_size": 4096})
        self.assertEqual(boot.get("error", {}).get("code"), "no_partition", boot)

    def test_bad_disk_options(self):
        for disk in ({"geometry": {"heads": 256}}, {"geometry": {"heads": 0}}, {"geometry": {"sectors": 1.5}},
                     {"geometry": 3}, {"sector_size": 777}, {"safe": "yes"}, {"direct": 1}, "fast"):
            for method in ("open_source", "check_partitions", "read_sectors"):
                params = {"path": self.drive, "disk": disk}
                if method == "read_sectors":
                    params["lba"] = 0
                reply = self.engine.call(method, **params)
                self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (method, disk, reply))

    # ---- the sector viewer ---------------------------------------------------------------

    def test_sectors_by_number_and_by_place(self):
        first = self.engine.ok("read_sectors", path=self.drive, lba=0)
        self.assertEqual((first["lba"], first["count"], first["sector_size"], first["sectors"]),
                         (0, 1, SECTOR, SIZE // SECTOR))
        self.assertEqual(first["real_sectors"], SIZE // SECTOR)
        self.assertEqual(base64.b64decode(first["data"]), bytes(self.data[:SECTOR]))
        self.assertEqual(first["chs"], {"cylinder": 0, "head": 0, "sector": 1})
        # sector 2048 by its place in the 16-head geometry chosen for the drive
        disk = {"geometry": {"heads": 16, "sectors": 63}}
        at = self.engine.ok("read_sectors", path=self.drive, chs={"cylinder": 2, "head": 0, "sector": 33}, count=2, disk=disk)
        self.assertEqual((at["lba"], at["count"]), (2 * 16 * 63 + 32, 2))
        self.assertEqual(base64.b64decode(at["data"]), bytes(self.data[START * SECTOR:(START + 2) * SECTOR]))
        self.assertEqual(at["chs"], {"cylinder": 2, "head": 0, "sector": 33})
        # the last sectors: as many as there are
        last = self.engine.ok("read_sectors", path=self.drive, lba=SIZE // SECTOR - 2, count=64)
        self.assertEqual(last["count"], 2)

    def test_sectors_with_pending_changes(self):
        new = bytes(range(256)) * 2
        change = {"offset": 0, "old": base64.b64encode(bytes(self.data[:SECTOR])).decode(),
                  "new": base64.b64encode(new).decode()}
        staged = self.engine.ok("read_sectors", path=self.drive, lba=0, changes=[change])
        self.assertEqual(base64.b64decode(staged["data"]), new)

    def test_sectors_off_the_drive_or_badly_asked(self):
        past = self.engine.call("read_sectors", path=self.drive, lba=SIZE // SECTOR)
        self.assertEqual(past.get("error", {}).get("code"), "out_of_range", past)
        off = self.engine.call("read_sectors", path=self.drive, chs={"cylinder": 0, "head": 255, "sector": 1})
        self.assertEqual(off.get("error", {}).get("code"), "out_of_range", off)
        for params in ({}, {"lba": 0, "chs": {"cylinder": 0, "head": 0, "sector": 1}}, {"lba": -1}, {"lba": 0, "count": 0},
                       {"lba": 0, "count": 65}, {"chs": {"cylinder": 0, "head": 0, "sector": 0}}, {"lba": 0, "log": 1}):
            reply = self.engine.call("read_sectors", path=self.drive, **params)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (params, reply))

    def test_sectors_dumped_to_the_log(self):
        # TestDisk's Editor Dump: the hex goes to the log, which the engine sends as events
        request_id = self.engine.next_id
        self.engine.next_id += 1
        self.engine.proc.stdin.write(json.dumps({"id": request_id, "method": "read_sectors",
                                                 "params": {"path": self.drive, "lba": 0, "log": True}}).encode() + b"\n")
        self.engine.proc.stdin.flush()
        logged = []
        while True:
            msg = json.loads(self.engine.proc.stdout.readline())
            if msg.get("id") == request_id:
                break
            if msg.get("event") == "log":
                logged.append(msg.get("text", ""))
        text = "".join(logged)
        self.assertIn("Sector 0", text)
        self.assertIn("01f0 00000000 00000000 00000000 000055aa", text.lower())

    # ---- a partition at an offset ----------------------------------------------------------

    def fat_drive(self):
        if not shutil.which("mkfs.vfat"):
            self.skipTest("needs mkfs.vfat")
        path = os.path.join(self.dir, "fat.img")
        with open(path, "wb") as f:
            f.truncate(64 * MIB)
        # a FAT32 filesystem at sector 2048 and no partition table: only an offset finds it
        subprocess.run(["mkfs.vfat", "-F", "32", "--offset=2048", "-n", "PROBE", path, str(60 * 1024)],
                       check=True, capture_output=True)
        return path

    def test_a_filesystem_at_an_offset(self):
        fat = self.fat_drive()
        before = sha(fat)
        found = self.engine.ok("look_at_offset", path=fat, start=2048)
        self.assertTrue(found["found"], found)
        part = found["partition"]
        self.assertEqual((part["start"], part["fs"], part["label"], part["size"]), (2048, "fat32", "PROBE", 60 * MIB))
        self.assertIn("td", part)
        # Files and Repair take it as they take a partition a search found
        listing = self.engine.ok("list_dir", path=fat, partition=part, dir="/")
        self.assertEqual(listing["entries"], [])
        boot = self.engine.ok("check_boot", path=fat, partition=part)
        self.assertEqual((boot["kind"], boot["boot"]), ("fat32", "ok"), boot)
        self.assertEqual(sha(fat), before)

    def test_nothing_at_an_offset(self):
        fat = self.fat_drive()
        found = self.engine.ok("look_at_offset", path=fat, start=100, size=MIB)
        self.assertFalse(found["found"])
        self.assertEqual((found["partition"]["start"], found["partition"]["size"], found["partition"]["fs"]),
                         (100, MIB, "unknown"))
        whole = self.engine.ok("look_at_offset", path=fat, start=100)
        self.assertEqual(whole["partition"]["size"], 64 * MIB - 100 * SECTOR)

    def test_an_offset_off_the_drive(self):
        for params in ({"start": SIZE // SECTOR}, {"start": 0, "size": SIZE + SECTOR}):
            reply = self.engine.call("look_at_offset", path=self.drive, **params)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (params, reply))
        for params in ({}, {"start": -1}, {"start": 1.5}, {"start": 0, "size": 0}):
            reply = self.engine.call("look_at_offset", path=self.drive, **params)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (params, reply))

    # ---- header.log ------------------------------------------------------------------------

    def test_headers_saved(self):
        folder = os.path.join(self.dir, "headers")
        os.mkdir(folder)
        result = self.engine.ok("check_partitions", path=self.drive, headers=folder)
        log = os.path.join(folder, "header.log")
        self.assertEqual(result["headers"], folder + "/header.log")
        with open(log, "rb") as f:
            saved = f.read()
        # TestDisk's save_header: a sector of description, then the partition's first 256 sectors
        self.assertEqual(len(saved), SECTOR + 256 * SECTOR)
        self.assertIn(b"Sys=0C", saved[:SECTOR])
        self.assertEqual(saved[SECTOR:], bytes(self.data[START * SECTOR:(START + 256) * SECTOR]))
        # a second check adds to it, as TestDisk appends
        self.engine.ok("check_partitions", path=self.drive, headers=folder)
        self.assertEqual(os.path.getsize(log), 2 * len(saved))

    def test_headers_where_they_cant_go(self):
        reply = self.engine.call("check_partitions", path=self.drive, headers=os.path.join(self.dir, "missing"))
        self.assertEqual(reply.get("error", {}).get("code"), "cannot_write", reply)
        for headers in (5, ""):
            reply = self.engine.call("check_partitions", path=self.drive, headers=headers)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (headers, reply))


if __name__ == "__main__":
    ENGINE = sys.argv.pop(1)
    unittest.main(verbosity=2)
