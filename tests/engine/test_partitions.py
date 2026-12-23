#!/usr/bin/env python3
"""Partitions: TestDisk's Analyse (check_partitions), Quick and Deeper Search
(search_partitions), its rules for a partition list, and the table written through the
staging disk (stage_partitions), then committed: all on images.

    python3 -I tests/engine/test_partitions.py path/to/salvor-engine

HandMadeTests build their images byte by byte (FAT16 filesystems from test_files.py and
an MBR), so they run on Windows too. ToolTests need sfdisk, mkfs.vfat and mkfs.ext4, and
sgdisk for GPT; they are skipped without them unless SALVOR_TEST_REQUIRE_TOOLS is set.
"""
import base64
import copy
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_files import Fat16, TOTAL, SECTOR  # noqa: E402  (a FAT16 filesystem made by hand)

ENGINE = None
MIB = 1024 * 1024


def have(*tools):
    return all(shutil.which(t) for t in tools)


def needs(*tools):
    return unittest.skipUnless(have(*tools) or os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"),
                               "needs " + " and ".join(tools))


def digest(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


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

    def job(self, method, **params):
        reply = self.call(method, **params)
        if "error" in reply:
            raise AssertionError(reply)
        return self.until(reply["result"]["job"], "job_finished")

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=60)
        self.proc.stdout.close()


def mbr_entries(data):
    """(status, type, first sector, sectors) for each used entry of an MBR."""
    out = []
    for i in range(4):
        e = data[446 + 16 * i:446 + 16 * (i + 1)]
        status, kind, lba, count = e[0], e[4], struct.unpack_from("<I", e, 8)[0], struct.unpack_from("<I", e, 12)[0]
        if kind != 0:
            out.append((status, kind, lba, count))
    return out


def mbr(entries):
    """An MBR listing (first sector, sectors, type), the first one bootable."""
    data = bytearray(512)
    for i, (lba, count, kind) in enumerate(entries):
        struct.pack_into("<B3sB3sII", data, 446 + 16 * i, 0x80 if i == 0 else 0, b"\xfe\xff\xff", kind,
                         b"\xfe\xff\xff", lba, count)
    data[510:512] = b"\x55\xaa"
    return bytes(data)


def changed_sectors(changes):
    out = set()
    for c in changes:
        size = len(base64.b64decode(c["new"]))
        out.update(range(c["offset"] // 512, (c["offset"] + size + 511) // 512))
    return out


class HandMadeTests(unittest.TestCase):
    """A 64 MiB image with two FAT16 filesystems (16 MiB each) at sectors 2048 and 36864."""
    STARTS = (2048, 36864)

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-partitions-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()
        fs = os.path.join(cls.dir, "fat16.img")
        Fat16(fs, {"PHOTO.JPG": b"\xff\xd8 not really a photo " * 100, "notes.txt": b"hello\n"})
        with open(fs, "rb") as f:
            cls.fat = f.read()
        os.remove(fs)

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    def setUp(self):
        self.image = os.path.join(self.dir, f"{self.id().rsplit('.', 1)[-1]}.img")
        data = bytearray(64 * MIB)
        for start in self.STARTS:
            data[start * SECTOR:start * SECTOR + len(self.fat)] = self.fat
        data[0:512] = mbr([(start, TOTAL, 0x06) for start in self.STARTS])
        self.original = bytes(data)
        with open(self.image, "wb") as f:
            f.write(self.original)
        self.backup = self.image + ".backup.json"

    def tearDown(self):
        for path in (self.image, self.backup):
            if os.path.exists(path):
                os.remove(path)

    def wipe_table(self):
        with open(self.image, "r+b") as f:
            f.write(bytes(512))

    def image_bytes(self):
        with open(self.image, "rb") as f:
            return f.read()

    def search(self, **extra):
        done = self.engine.job("search_partitions", path=self.image, table="intel", **extra)
        self.assertEqual(done["result"], "completed", done)
        return done

    def test_check_reads_the_table(self):
        reply = self.engine.call("check_partitions", path=self.image, table="intel")
        self.assertIn("result", reply, reply)
        result = reply["result"]
        self.assertTrue(result["valid"])
        self.assertTrue(result["can_write"])
        self.assertEqual([p["start"] for p in result["partitions"]], list(self.STARTS))
        for p in result["partitions"]:
            self.assertEqual(p["size"], TOTAL * SECTOR)
            self.assertEqual(p["fs"], "fat16")
            self.assertIn("td", p)
            self.assertIn(p["status"], p["statuses"])
            self.assertFalse(p["backup_boot_sector"])
        self.assertFalse(any("endmark" in m for m in result["messages"]), result["messages"])

    def test_search_finds_the_partitions_after_the_table_is_gone(self):
        self.wipe_table()
        reply = self.engine.call("check_partitions", path=self.image, table="intel")
        self.assertEqual(reply["result"]["partitions"], [])
        self.assertTrue(any("0xAA55" in m for m in reply["result"]["messages"]), reply["result"]["messages"])
        done = self.search()
        found = done["partitions"]
        self.assertEqual([(p["start"], p["size"], p["fs"]) for p in found],
                         [(s, TOTAL * SECTOR, "fat16") for s in self.STARTS])
        self.assertEqual([p["label"] for p in found], ["CARD", "CARD"])
        self.assertTrue(done["valid"])
        self.assertEqual(len(done["found"]), 2, done["found"])
        for p in found:
            self.assertIn("deleted", p["statuses"])
            self.assertIn("primary", p["statuses"])
        self.assertEqual(self.image_bytes(), self.original[:0] + bytes(512) + self.original[512:])

    def test_stage_then_commit_puts_the_table_back(self):
        self.wipe_table()
        wiped = self.image_bytes()
        found = self.search()["partitions"]
        reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=found)
        self.assertIn("result", reply, reply)
        staged = reply["result"]
        self.assertEqual(self.image_bytes(), wiped, "staging wrote to the image")
        self.assertEqual(changed_sectors(staged["changes"]), {0})
        self.assertEqual(len(staged["lines"]), 2)
        self.assertEqual([p["start"] for p in staged["table"]], list(self.STARTS))
        self.assertFalse(staged["extended"]["can_choose"])
        reply = self.engine.call("commit", path=self.image, changes=staged["changes"], backup=self.backup)
        self.assertIn("result", reply, reply)
        written = self.image_bytes()
        self.assertEqual([(lba, count) for _, _, lba, count in mbr_entries(written)],
                         [(s, TOTAL) for s in self.STARTS])
        self.assertEqual(written[512:], self.original[512:])
        # The table on the drive now reads back as the one found.
        reply = self.engine.call("check_partitions", path=self.image, table="intel")
        self.assertEqual([p["start"] for p in reply["result"]["partitions"]], list(self.STARTS))
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        self.assertIn("result", self.engine.call("undo", path=self.image, changes=backup["changes"]))
        self.assertEqual(self.image_bytes(), wiped)

    def test_a_found_partition_is_browsed_before_the_table_is_written(self):
        self.wipe_table()
        found = self.search()["partitions"]
        reply = self.engine.call("list_dir", path=self.image, table="intel", partition=found[1])
        self.assertIn("result", reply, reply)
        names = {e["name"] for e in reply["result"]["entries"]}
        self.assertIn("PHOTO.JPG", names)
        self.assertIn("notes.txt", names)
        # Without td, as from open_source: not in the table.
        reply = self.engine.call("list_dir", path=self.image, table="intel",
                                 partition={"start": found[1]["start"], "size": found[1]["size"]})
        self.assertEqual(reply.get("error", {}).get("code"), "no_partition", reply)

    def test_pending_changes_are_seen_before_they_are_written(self):
        self.wipe_table()
        wiped = self.image_bytes()
        found = self.search()["partitions"]
        changes = self.engine.call("stage_partitions", path=self.image, table="intel",
                                   partitions=found)["result"]["changes"]
        reply = self.engine.call("check_partitions", path=self.image, table="intel", changes=changes)
        self.assertEqual([p["start"] for p in reply["result"]["partitions"]], list(self.STARTS))
        reply = self.engine.call("list_dir", path=self.image, table="intel", changes=changes,
                                 partition={"start": self.STARTS[0], "size": TOTAL * SECTOR})
        self.assertIn("result", reply, reply)
        self.assertEqual(self.image_bytes(), wiped)
        # The drive changes under them: refused.
        with open(self.image, "r+b") as f:
            f.write(b"\x01")
        reply = self.engine.call("check_partitions", path=self.image, table="intel", changes=changes)
        self.assertEqual(reply.get("error", {}).get("code"), "drive_changed", reply)

    def test_a_search_sees_pending_changes(self):
        # Pending: the first filesystem's boot sector wiped (as a change, not on the image).
        at = self.STARTS[0] * SECTOR
        wipe = [{"offset": at, "old": base64.b64encode(self.original[at:at + SECTOR]).decode(),
                 "new": base64.b64encode(bytes(SECTOR)).decode()}]
        done = self.search(changes=wipe)
        self.assertEqual([p["start"] for p in done["partitions"]], [self.STARTS[1]])
        self.assertEqual([p["start"] for p in self.search()["partitions"]], list(self.STARTS))
        self.assertEqual(self.image_bytes(), self.original)
        # Changes the image no longer matches: refused.
        stale = [dict(wipe[0], old=base64.b64encode(b"\x01" * SECTOR).decode())]
        done = self.engine.job("search_partitions", path=self.image, table="intel", changes=stale)
        self.assertEqual((done["result"], done.get("code")), ("failed", "drive_changed"), done)

    def test_a_partition_left_deleted_is_not_written(self):
        self.wipe_table()
        found = self.search()["partitions"]
        edited = copy.deepcopy(found)
        edited[1]["status"] = "deleted"
        reply = self.engine.call("check_partitions", path=self.image, table="intel", partitions=edited)
        self.assertTrue(reply["result"]["valid"])
        self.assertEqual([p["status"] for p in reply["result"]["partitions"]], [found[0]["status"], "deleted"])
        reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=edited)
        self.assertEqual(len(reply["result"]["lines"]), 1)
        self.assertEqual([p["start"] for p in reply["result"]["table"]], [self.STARTS[0]])

    def test_a_logical_partition_gets_an_extended_one(self):
        self.wipe_table()
        found = self.search()["partitions"]
        found[1]["status"] = "logical"
        tables = {}
        for largest in (False, True):
            reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=found,
                                     max_extended=largest)
            self.assertIn("result", reply, reply)
            staged = reply["result"]
            self.assertEqual(staged["extended"], {"can_choose": True, "max": largest})
            table = [(p["start"], p["status"]) for p in staged["table"]]
            extended = [p for p in staged["table"] if p["status"] == "extended"]
            self.assertEqual(len(extended), 1, table)
            tables[largest] = extended[0]
            # The extended partition holds the logical one: its table (EBR) comes first.
            self.assertLessEqual(extended[0]["start"], self.STARTS[1] - 1)
            self.assertGreaterEqual(extended[0]["end"], self.STARTS[1] + TOTAL - 1)
            self.assertIn((self.STARTS[1], "logical"), table)
            self.assertEqual(changed_sectors(staged["changes"]), {0, extended[0]["start"]})
            # Read back, without the extended partition TestDisk makes when it writes.
            reply = self.engine.call("check_partitions", path=self.image, table="intel", changes=staged["changes"])
            self.assertEqual([(p["start"], p["status"]) for p in reply["result"]["partitions"]],
                             [entry for entry in table if entry[1] != "extended"])
            self.assertTrue(reply["result"]["valid"])
        self.assertEqual(tables[False]["end"], self.STARTS[1] + TOTAL - 1)
        self.assertGreater(tables[True]["end"], tables[False]["end"])

    def test_logical_partitions_on_the_drive(self):
        # A third filesystem, so the table holds two logical partitions: TestDisk reads it
        # back with an extended partition around each.
        third = 71680
        with open(self.image, "r+b") as f:
            f.seek(third * SECTOR)
            f.write(self.fat)
            f.seek(0)
            f.write(bytes(SECTOR))
        found = self.search()["partitions"]
        self.assertEqual([p["start"] for p in found], [*self.STARTS, third])
        found[1]["status"] = found[2]["status"] = "logical"
        staged = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=found)["result"]
        self.assertIn("result", self.engine.call("commit", path=self.image, changes=staged["changes"],
                                                 backup=self.backup))
        opened = self.engine.call("open_source", path=self.image, table="intel")["result"]
        self.assertIn("extended", [p["status"] for p in opened["partitions"]])
        # As a list to check and edit: the partitions only, valid as they are.
        reply = self.engine.call("check_partitions", path=self.image, table="intel")["result"]
        self.assertEqual([(p["start"], p["status"]) for p in reply["partitions"]],
                         [(self.STARTS[0], found[0]["status"]), (self.STARTS[1], "logical"), (third, "logical")])
        self.assertTrue(reply["valid"], reply)
        again = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=reply["partitions"])
        self.assertIn("result", again, again)
        self.assertEqual([(p["start"], p["status"]) for p in again["result"]["table"]],
                         [(p["start"], p["status"]) for p in staged["table"]])
        # The extended partitions are TestDisk's to make.
        extended = [dict(p) for p in reply["partitions"]] + [dict(reply["partitions"][1], status="extended")]
        reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=extended)
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)

    def test_partitions_that_overlap_are_refused(self):
        self.wipe_table()
        found = self.search()["partitions"]
        overlap = copy.deepcopy(found[0])
        overlap["td"]["offset"] += MIB
        for p in (found[0], overlap):
            p["status"] = "primary"
        reply = self.engine.call("check_partitions", path=self.image, table="intel", partitions=[found[0], overlap])
        self.assertFalse(reply["result"]["valid"])
        reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=[found[0], overlap])
        self.assertEqual(reply.get("error", {}).get("code"), "invalid_structure", reply)

    def test_tables_testdisk_does_not_write(self):
        found = self.engine.call("check_partitions", path=self.image, table="intel")["result"]["partitions"]
        for table in ("none", "mac", "sun", "xbox", "humax"):
            with self.subTest(table):
                reply = self.engine.call("stage_partitions", path=self.image, table=table, partitions=found)
                self.assertEqual(reply.get("error", {}).get("code"), "unsupported", reply)
        self.assertEqual(self.image_bytes(), self.original)

    def test_bad_params(self):
        found = self.engine.call("check_partitions", path=self.image, table="intel")["result"]["partitions"]
        no_td = copy.deepcopy(found)
        del no_td[0]["td"]
        bad_status = copy.deepcopy(found)
        bad_status[0]["status"] = "sideways"
        bad_td = copy.deepcopy(found)
        bad_td[0]["td"]["uuid"] = "AAAA"
        outside = copy.deepcopy(found)
        outside[0]["td"]["offset"] = 1 << 40
        big_type = copy.deepcopy(found)
        big_type[0]["td"]["type_i386"] = 256
        big_order = copy.deepcopy(found)
        big_order[0]["td"]["order"] = 256
        long_name = copy.deepcopy(found)
        long_name[0]["td"]["partname"] = base64.b64encode(b"n" * 128).decode()
        for why, partitions in (("no td", no_td), ("bad status", bad_status), ("bad uuid", bad_td),
                                ("outside the drive", outside), ("type past a byte", big_type),
                                ("order past 255", big_order), ("name too long", long_name)):
            with self.subTest(why):
                reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=partitions)
                self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        # Deleted, it isn't written or checked: sent back as the table on the drive gave it.
        outside[0]["status"] = "deleted"
        reply = self.engine.call("check_partitions", path=self.image, table="intel", partitions=outside)
        self.assertIn("result", reply, reply)
        self.assertEqual([p["status"] for p in reply["result"]["partitions"]], [found[1]["status"], "deleted"])
        # The longest names and largest codes a partition can have fit TestDisk's lines.
        longest = copy.deepcopy(found)
        longest[0]["td"].update(type_i386=255, order=255, partname=base64.b64encode(b"n" * 127).decode(),
                                fsname=base64.b64encode(b"f" * 127).decode())
        for table in ("intel", "gpt"):
            reply = self.engine.call("stage_partitions", path=self.image, table=table, partitions=longest)
            self.assertIn("result", reply, reply)
        reply = self.engine.call("search_partitions", path=self.image, depth=5)
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        reply = self.engine.call("stage_partitions", path=self.image)
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        self.assertEqual(self.image_bytes(), self.original)


def sparse_file(path, size):
    """An empty file of size bytes that takes no room: sparse on NTFS too."""
    with open(path, "wb") as f:
        if os.name == "nt":
            import ctypes
            import msvcrt
            from ctypes import wintypes
            returned = wintypes.DWORD()
            FSCTL_SET_SPARSE = 0x900C4
            if not ctypes.windll.kernel32.DeviceIoControl(wintypes.HANDLE(msvcrt.get_osfhandle(f.fileno())),
                                                          FSCTL_SET_SPARSE, None, 0, None, 0,
                                                          ctypes.byref(returned), None):
                raise ctypes.WinError()
        f.truncate(size)


class StopTests(unittest.TestCase):
    """Stop, skip and jump in a Deeper Search of a 1 TiB empty (sparse) image whose table
    lists a partition at 60% of it, where there is nothing: the place Skip goes to."""
    SIZE = 1 << 40
    LISTED = (SIZE // 512) * 6 // 10

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-partitions-stop-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.image = os.path.join(cls.dir, "empty.img")
        sparse_file(cls.image, cls.SIZE)
        with open(cls.image, "r+b") as f:
            f.write(mbr([(cls.LISTED, 2048, 0x83)]))
        cls.engine = Engine()

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    def progress_until(self, job, reached, most=3):
        """Waits for a progress event at or past reached bytes, among the next most."""
        seen = []
        for _ in range(most):
            event = self.engine.until(job, "job_progress")
            seen.append(event["done"])
            if event["done"] >= reached:
                return event
        self.fail(f"progress {seen} never reached {reached}")

    def test_jump_skip_and_stop(self):
        reply = self.engine.call("search_partitions", path=self.image, table="intel", depth=2)
        job = reply["result"]["job"]
        first = self.engine.until(job, "job_progress")
        self.assertEqual(first["phase"], "deeper")
        self.assertGreaterEqual(first["total"], self.SIZE)
        # Jump: about 5% further on, far more than a second of reading.
        self.assertNotIn("error", self.engine.call("job_control", job=job, action="jump"))
        jumped = self.progress_until(job, first["done"] + self.SIZE * 45 // 1000)
        self.assertLess(jumped["done"], self.LISTED * 512)
        # Skip: on to the next place the table points at.
        self.assertNotIn("error", self.engine.call("job_control", job=job, action="skip"))
        self.progress_until(job, self.LISTED * 512)
        # Stop, then a skip straight after it: the stop holds.
        self.assertNotIn("error", self.engine.call("job_stop", job=job))
        self.assertNotIn("error", self.engine.call("job_control", job=job, action="skip"))
        done = self.engine.until(job, "job_finished")
        self.assertEqual(done["result"], "stopped", done)
        self.assertEqual(done["partitions"], [])
        reply = self.engine.call("job_control", job=job, action="jump")
        self.assertEqual(reply.get("error", {}).get("code"), "unknown_job", reply)
        reply = self.engine.call("job_stop", job=job)
        self.assertEqual(reply.get("error", {}).get("code"), "unknown_job", reply)
        reply = self.engine.call("job_control", job=job, action="sideways")
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)


@needs("sfdisk", "mkfs.vfat", "mkfs.ext4")
class ToolTests(unittest.TestCase):
    """Partitions made by sfdisk and the usual mkfs tools, their table wiped, found and
    written back."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-partitions-tools-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    def make(self, label):
        """FAT32 (64 MiB) at sector 2048 and ext4 (32 MiB) at 133120, in an MBR or GPT."""
        image = os.path.join(self.dir, f"{self.id().rsplit('.', 1)[-1]}.img")
        with open(image, "wb") as f:
            f.truncate(160 * MIB)
        layout = (f"label: {label}\nstart=2048, size=131072, type={'c' if label == 'dos' else 'EBD0A0A2-B9E5-4433-87C0-68B6B72699C7'}\n"
                  f"start=133120, size=65536, type={'83' if label == 'dos' else '0FC63DAF-8483-4772-8E79-3D69D8477DE4'}\n")
        subprocess.run(["sfdisk", "-q", image], input=layout.encode(), check=True)
        subprocess.run(["mkfs.vfat", "-F", "32", "-s", "1", "-n", "CARD", "--offset", "2048", image, "65536"],
                       check=True, capture_output=True)
        subprocess.run(["mkfs.ext4", "-q", "-F", "-L", "linuxdata", "-E", f"offset={133120 * 512}", image, "32768k"],
                       check=True, capture_output=True)
        return image

    def layout(self, image):
        dump = json.loads(subprocess.run(["sfdisk", "-J", image], capture_output=True, text=True, check=True).stdout)
        table = dump["partitiontable"]
        return table["label"], [(p["start"], p["size"]) for p in table["partitions"]]

    def test_fat32_and_ext4_in_an_mbr(self):
        image = self.make("dos")
        with open(image, "r+b") as f:
            f.write(bytes(512))
        found = self.engine.job("search_partitions", path=image, table="intel")["partitions"]
        self.assertEqual([(p["start"], p["fs"], p["label"]) for p in found],
                         [(2048, "fat32", "CARD"), (133120, "ext4", "linuxdata")])
        staged = self.engine.call("stage_partitions", path=image, table="intel", partitions=found)["result"]
        self.assertEqual(changed_sectors(staged["changes"]), {0})
        backup = image + ".backup.json"
        self.assertIn("result", self.engine.call("commit", path=image, changes=staged["changes"], backup=backup))
        self.assertEqual(self.layout(image), ("dos", [(2048, 131072), (133120, 65536)]))
        os.remove(backup)
        os.remove(image)

    @needs("sgdisk")
    def test_fat32_and_ext4_in_a_gpt(self):
        image = self.make("gpt")
        size = os.path.getsize(image)
        with open(image, "r+b") as f:
            f.write(bytes(34 * 512))            # protective MBR, header and entries
            f.seek(size - 33 * 512)
            f.write(bytes(33 * 512))            # the backup entries and header
        wiped = digest(image)
        found = self.engine.job("search_partitions", path=image, table="gpt")["partitions"]
        self.assertEqual([(p["start"], p["fs"]) for p in found], [(2048, "fat32"), (133120, "ext4")])
        staged = self.engine.call("stage_partitions", path=image, table="gpt", partitions=found)
        self.assertIn("result", staged, staged)
        staged = staged["result"]
        self.assertEqual(digest(image), wiped)
        sectors = changed_sectors(staged["changes"])
        last = size // 512 - 1
        self.assertIn(0, sectors)
        self.assertIn(1, sectors)
        self.assertIn(last, sectors)
        self.assertTrue(all(s < 34 or s > last - 33 for s in sectors), sorted(sectors))
        backup = image + ".backup.json"
        self.assertIn("result", self.engine.call("commit", path=image, changes=staged["changes"], backup=backup))
        self.assertEqual(self.layout(image), ("gpt", [(2048, 131072), (133120, 65536)]))
        verify = subprocess.run(["sgdisk", "-v", image], capture_output=True, text=True)
        self.assertIn("No problems found", verify.stdout, verify.stdout)
        os.remove(backup)
        os.remove(image)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
