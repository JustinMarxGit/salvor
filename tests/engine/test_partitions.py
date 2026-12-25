#!/usr/bin/env python3
"""Partitions: TestDisk's Analyse (check_partitions), Quick and Deeper Search
(search_partitions), its rules for a partition list, and the table written through the
staging disk (stage_partitions), then committed: all on images.

    python3 -I tests/engine/test_partitions.py path/to/salvor-engine

HandMadeTests build their images byte by byte (FAT16 filesystems from test_files.py and
an MBR), so they run on Windows too. ToolTests need sfdisk, mkfs.vfat and mkfs.ext4, and
sgdisk for GPT; they are skipped without them unless SALVOR_TEST_REQUIRE_TOOLS is set.
HeaderTests lay out UFS and ReFS headers by hand and run everywhere; XfsTests need
mkfs.xfs, and EwfTests libewf's ewfacquire and an engine built with libewf.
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
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_files import Fat16, TOTAL, SECTOR  # noqa: E402  (a FAT16 filesystem made by hand)
from test_files import make_e01, skip_unless_e01  # noqa: E402  (EnCase images)

ENGINE = None
MIB = 1024 * 1024
BASIC_DATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"     # GPT: Microsoft basic data
LINUX_DATA = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"
UNUSED = "00000000-0000-0000-0000-000000000000"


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
        hello = self.call("hello", protocol=1)
        assert "result" in hello
        self.libraries = hello["result"]["libraries"]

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


def numbered(image):
    """{number: (start, size)} in bytes, as Linux numbers the partitions (sfdisk's nodes)."""
    dump = json.loads(subprocess.run(["sfdisk", "-J", image], capture_output=True, text=True, check=True).stdout)
    table = dump["partitiontable"]
    unit = table.get("sectorsize", 512)
    return {int(p["node"][len(image):]): (p["start"] * unit, p["size"] * unit) for p in table["partitions"]}


def as_numbered(layout):
    return {p["number"]: (p["start"], p["size"]) for p in layout}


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


def applied(data, changes):
    """data with the changes' new bytes in place: what commit would leave."""
    out = bytearray(data)
    for c in changes:
        new = base64.b64decode(c["new"])
        out[c["offset"]:c["offset"] + len(new)] = new
    return bytes(out)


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

    def test_dump_logs_the_sectors_the_search_tests(self):
        self.wipe_table()
        self.engine.events.clear()
        self.search()
        self.assertFalse([e for e in self.engine.events if e.get("keep")], "kept log lines without Dump")
        self.engine.events.clear()
        done = self.search(dump=True)
        self.assertEqual(len(done["partitions"]), 2, done)
        kept = [e["text"] for e in self.engine.events if e.get("event") == "log" and e.get("keep")]
        # A boot sector's first row, as TestDisk dumps it: offset, then the bytes (a FAT
        # boot sector starts with a jump, eb).
        self.assertTrue(any(t.startswith("0000 eb") for t in kept), kept[:20])
        self.assertTrue(any("Dump" in t for t in kept), kept[:5])
        reply = self.engine.call("search_partitions", path=self.image, table="intel", dump="yes")
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)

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

    def test_finds_come_as_entries_too(self):
        """Each find comes as an entry as well as TestDisk's line, marked when the table on
        the drive lists it already: the app's plain list while a search runs."""
        with open(self.image, "r+b") as f:
            f.write(mbr([(self.STARTS[0], TOTAL, 0x06)]))
        done = self.search()
        parts = done["found_parts"]
        self.assertEqual(len(parts), len(done["found"]), parts)
        self.assertEqual([(p["start"], p["size"], p["fs"], p["label"], p["in_table"]) for p in parts],
                         [(self.STARTS[0], TOTAL * SECTOR, "fat16", "CARD", True),
                          (self.STARTS[1], TOTAL * SECTOR, "fat16", "CARD", False)])
        self.assertFalse(any("td" in p for p in parts))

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
        # As the system will number them, and as it had them before: none.
        self.assertEqual(staged["layout"], [{"number": i + 1, "start": s * SECTOR, "size": TOTAL * SECTOR}
                                            for i, s in enumerate(self.STARTS)])
        self.assertEqual(staged["layout_before"], [])
        # A layout that isn't one writes nothing.
        for bad in ([{"number": 0, "start": 0, "size": 512}], [{"number": 1, "start": 0}], {"number": 1}):
            reply = self.engine.call("commit", path=self.image, changes=staged["changes"], backup=self.backup,
                                     layout=bad)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (bad, reply))
        self.assertEqual(self.image_bytes(), wiped)
        reply = self.engine.call("commit", path=self.image, changes=staged["changes"], backup=self.backup,
                                 layout=staged["layout"], layout_before=staged["layout_before"])
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["reread"], "not_needed")
        self.assertEqual(numbered(self.image), as_numbered(staged["layout"]))
        written = self.image_bytes()
        self.assertEqual([(lba, count) for _, _, lba, count in mbr_entries(written)],
                         [(s, TOTAL) for s in self.STARTS])
        self.assertEqual(written[512:], self.original[512:])
        # The table on the drive now reads back as the one found.
        reply = self.engine.call("check_partitions", path=self.image, table="intel")
        self.assertEqual([p["start"] for p in reply["result"]["partitions"]], list(self.STARTS))
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        # Undo's layout: the table before, kept in the backup.
        self.assertEqual(backup["layout_before"], [])
        self.assertIn("result", self.engine.call("undo", path=self.image, changes=backup["changes"],
                                                 layout=backup["layout_before"]))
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
        # Numbered as Linux numbers them: logical partitions from 5, one extended stub.
        self.assertEqual(numbered(self.image), as_numbered(staged["layout"]))
        self.assertEqual(sorted(p["number"] for p in staged["layout"] if not p.get("extended")),
                         [1, 5, 6])
        self.assertEqual(len([p for p in staged["layout"] if p.get("extended")]), 1)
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
        reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=longest)
        self.assertIn("result", reply, reply)
        for p in longest:                       # read as Intel: written as GPT they need a GPT type
            p["set_type"] = BASIC_DATA
        reply = self.engine.call("stage_partitions", path=self.image, table="gpt", partitions=longest)
        self.assertIn("result", reply, reply)
        reply = self.engine.call("search_partitions", path=self.image, depth=5)
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        reply = self.engine.call("stage_partitions", path=self.image)
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        self.assertEqual(self.image_bytes(), self.original)

    def error_code(self, method, **params):
        return self.engine.call(method, **params).get("error", {}).get("code")

    def fs_codes(self):
        listed = self.engine.call("partition_types", table="intel")["result"]["filesystems"]
        return {f["name"]: f["code"] for f in listed}

    def test_the_types_a_partition_can_have(self):
        intel = self.engine.call("partition_types", table="intel")
        self.assertIn("result", intel, intel)
        intel = intel["result"]
        codes = {c["code"]: c["name"] for c in intel["codes"]}
        self.assertEqual((codes[0x06], codes[0x0c], codes[0x83]), ("FAT16 >32M", "FAT32 LBA", "Linux"))
        for own in (0x00, 0x05, 0x0f, 0x85):        # TestDisk sets these itself
            self.assertNotIn(own, codes)
        self.assertTrue(intel["any_code"])
        names = {f["name"] for f in intel["filesystems"]}
        self.assertTrue({"FAT16", "FAT32", "NTFS", "ext4", "exFAT"} <= names, names)
        gpt = self.engine.call("partition_types", table="gpt")["result"]
        codes = {c["code"]: c["name"] for c in gpt["codes"]}
        # As GUIDs are written everywhere: TestDisk keeps them in the table's byte order.
        self.assertEqual(codes["C12A7328-F81F-11D2-BA4B-00A0C93EC93B"], "EFI System")
        self.assertIn(BASIC_DATA, codes)
        self.assertIn(LINUX_DATA, codes)
        self.assertNotIn(UNUSED, codes)
        self.assertTrue(gpt["any_code"])
        for table in ("mac", "sun", "xbox"):
            reply = self.engine.call("partition_types", table=table)["result"]
            self.assertTrue(reply["codes"], table)
            self.assertFalse(reply["any_code"], table)
        self.assertEqual(self.engine.call("partition_types", table="humax")["result"]["codes"], [])
        self.assertEqual(self.error_code("partition_types", table="bogus"), "bad_params")
        self.assertEqual(self.error_code("partition_types"), "bad_params")

    def test_changing_a_type(self):
        listed = self.engine.call("check_partitions", path=self.image, table="intel")["result"]["partitions"]
        fs = self.fs_codes()
        self.assertEqual([(p["type_code"], p["fs_code"]) for p in listed], [(0x06, fs["FAT16"])] * 2)
        changed = copy.deepcopy(listed)
        changed[0]["set_type"] = 0x0c
        changed[1]["set_fs"] = fs["FAT32"]
        reply = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=changed)
        self.assertIn("result", reply, reply)
        staged = reply["result"]
        self.assertEqual([(p["type_code"], p["fs"]) for p in staged["table"]], [(0x0c, "fat16"), (0x06, "fat32")])
        self.assertEqual([kind for _, kind, _, _ in mbr_entries(applied(self.original, staged["changes"]))],
                         [0x0c, 0x06])
        for why, change in (("extended", {"set_type": 0x05}), ("zero", {"set_type": 0}),
                            ("past a byte", {"set_type": 256}), ("as text", {"set_type": "6"}),
                            ("a GUID on Intel", {"set_type": BASIC_DATA}),
                            ("a filesystem TestDisk has no name for", {"set_fs": 9}),
                            ("fs past a byte", {"set_fs": 256})):
            with self.subTest(why):
                bad = copy.deepcopy(listed)
                bad[0].update(change)
                self.assertEqual(self.error_code("stage_partitions", path=self.image, table="intel",
                                                 partitions=bad), "bad_params")
        # GPT: a type GUID, never all zeros. A partition without one would be left out.
        self.assertEqual(self.error_code("stage_partitions", path=self.image, table="gpt", partitions=listed),
                         "no_type")
        for why, guid in (("unused", UNUSED), ("short", BASIC_DATA[:23]), ("not hex", BASIC_DATA.replace("E", "G")),
                          ("a number", 6)):
            with self.subTest(why):
                bad = copy.deepcopy(listed)
                for p in bad:
                    p["set_type"] = guid
                self.assertEqual(self.error_code("stage_partitions", path=self.image, table="gpt", partitions=bad),
                                 "bad_params")
        typed = copy.deepcopy(listed)
        typed[0]["set_type"] = BASIC_DATA
        typed[1]["set_type"] = LINUX_DATA.lower()
        reply = self.engine.call("stage_partitions", path=self.image, table="gpt", partitions=typed)
        self.assertIn("result", reply, reply)
        self.assertEqual([p["type_code"] for p in reply["result"]["table"]], [BASIC_DATA, LINUX_DATA])
        entries = applied(self.original, reply["result"]["changes"])[2 * SECTOR:2 * SECTOR + 256]
        self.assertEqual((entries[0:16], entries[128:144]),
                         (uuid.UUID(BASIC_DATA).bytes_le, uuid.UUID(LINUX_DATA).bytes_le))
        self.assertEqual(self.image_bytes(), self.original)

    def test_adding_a_partition(self):
        self.wipe_table()
        wiped = self.image_bytes()
        first, second = self.STARTS

        def add(start, **extra):
            extra.setdefault("type", 0x06)
            return self.engine.call("add_partition", path=self.image, table="intel", start=start,
                                    end=start + TOTAL - 1, **extra)

        reply = add(first)
        self.assertIn("result", reply, reply)
        result = reply["result"]
        self.assertEqual(result["added"], 0)
        p = result["partitions"][0]
        self.assertEqual((p["start"], p["size"], p["fs"], p["label"], p["type_code"]),
                         (first, TOTAL * SECTOR, "fat16", "CARD", 0x06))
        # TestDisk's rule for one added by hand: logical where it can be.
        self.assertEqual(p["status"], "logical")
        self.assertTrue(result["valid"])
        reply = add(second, partitions=result["partitions"])
        self.assertIn("result", reply, reply)
        both = reply["result"]
        self.assertEqual(both["added"], 1)
        self.assertEqual([(q["start"], q["status"]) for q in both["partitions"]],
                         [(first, "logical"), (second, "logical")])
        self.assertEqual(add(first, partitions=both["partitions"]).get("error", {}).get("code"), "already_listed")
        # Over one already listed it can't be anything but deleted, and the list stays valid.
        reply = add(first + 64, partitions=both["partitions"])
        self.assertEqual(reply["result"]["partitions"][reply["result"]["added"]]["status"], "deleted")
        self.assertTrue(reply["result"]["valid"])
        # fs: what TestDisk takes it for, when what is there isn't what it should be.
        reply = add(first, fs=self.fs_codes()["FAT32"])
        self.assertEqual(reply["result"]["partitions"][0]["fs"], "fat32")
        last = len(wiped) // SECTOR - 1
        for why, params in (("first sector", {"start": 0, "end": 100, "type": 6}),
                            ("ends before it starts", {"start": 4096, "end": 4095, "type": 6}),
                            ("past the end", {"start": 4096, "end": last + 1, "type": 6}),
                            ("no type", {"start": 4096, "end": 8191}),
                            ("extended", {"start": 4096, "end": 8191, "type": 5}),
                            ("no end", {"start": 4096, "type": 6}),
                            ("half a sector", {"start": 4096.5, "end": 8191, "type": 6})):
            with self.subTest(why):
                self.assertEqual(self.error_code("add_partition", path=self.image, table="intel", **params),
                                 "bad_params")
        self.assertEqual(self.error_code("add_partition", path=self.image, table="none", start=4096, end=8191),
                         "bad_params")
        reply = self.engine.call("add_partition", path=self.image, table="intel", start=4096, end=last, type=0x83)
        self.assertIn("result", reply, reply)
        # Written, the two read back from the drive as they were added.
        staged = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=both["partitions"])
        self.assertIn("result", staged, staged)
        self.assertIn("result", self.engine.call("commit", path=self.image, changes=staged["result"]["changes"],
                                                 backup=self.backup))
        reply = self.engine.call("check_partitions", path=self.image, table="intel")["result"]
        self.assertTrue(reply["valid"])
        self.assertEqual([(q["start"], q["fs"], q["status"]) for q in reply["partitions"]],
                         [(first, "fat16", "logical"), (second, "fat16", "logical")])
        with open(self.backup, encoding="utf-8") as f:
            self.assertIn("result", self.engine.call("undo", path=self.image, changes=json.load(f)["changes"]))
        self.assertEqual(self.image_bytes(), wiped)

    def workers(self):
        """The engine's worker processes still running or not yet reaped (Linux): each
        thread's children, read straight after the reply."""
        pids = []
        tasks = f"/proc/{self.engine.proc.pid}/task"
        for task in os.listdir(tasks):
            try:
                with open(f"{tasks}/{task}/children") as f:
                    pids += f.read().split()
            except OSError:
                pass
        return pids

    @unittest.skipUnless(sys.platform.startswith("linux"), "reads /proc")
    def test_a_reply_after_the_worker_ends(self):
        """A reply comes once its worker has exited, so nothing holds the drive open after it
        (on Windows an open file can't be deleted, nor a volume locked)."""
        for _ in range(40):
            self.assertIn("result", self.engine.call("check_partitions", path=self.image, table="intel"))
            self.assertEqual(self.workers(), [])

    def test_a_backup_saved_and_loaded(self):
        listed = self.engine.call("check_partitions", path=self.image, table="intel")["result"]["partitions"]
        log = os.path.join(self.dir, "backup.log")
        self.addCleanup(lambda: os.path.exists(log) and os.remove(log))
        reply = self.engine.call("save_partitions", path=self.image, table="intel", file=log, partitions=listed)
        self.assertEqual(reply.get("result"), {"file": log, "partitions": 2}, reply)
        one = copy.deepcopy(listed[:1])
        one[0]["status"] = "deleted"
        self.assertIn("result", self.engine.call("save_partitions", path=self.image, table="intel", file=log,
                                                 partitions=one))
        with open(log, encoding="ascii") as f:
            lines = f.read().splitlines()
        # TestDisk's own lines (savehdr.c), so TestDisk reads the file too.
        self.assertEqual(len(lines), 5, lines)
        self.assertRegex(lines[0], r"^#\d+ \S")
        self.assertEqual(lines[1:3], [" 1 : start=     2048, size=    32768, Id=06, *",
                                      " 2 : start=    36864, size=    32768, Id=06, P"])
        self.assertRegex(lines[3], r"^#\d+ \S")
        self.assertEqual(lines[4], " 1 : start=     2048, size=    32768, Id=06, D")
        reply = self.engine.call("load_partitions", path=self.image, table="intel", file=log)
        self.assertIn("result", reply, reply)
        backups = reply["result"]["backups"]
        self.assertEqual([[(p["start"], p["status"]) for p in b["partitions"]] for b in backups],
                         [[(2048, "bootable"), (36864, "primary")], [(2048, "deleted")]])
        for b in backups:
            self.assertRegex(b["made"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
            self.assertTrue(b["description"])
            self.assertEqual({p["fs"] for p in b["partitions"]}, {"fat16"})   # as checked now
        # Loaded into an empty list after the table is gone, then written back.
        self.wipe_table()
        reply = self.engine.call("load_partitions", path=self.image, table="intel", file=log, choose=0)
        self.assertIn("result", reply, reply)
        loaded = reply["result"]
        self.assertTrue(loaded["valid"])
        self.assertEqual([(p["start"], p["status"]) for p in loaded["partitions"]],
                         [(2048, "bootable"), (36864, "primary")])
        # Merged: partitions the list has already aren't added twice.
        again = self.engine.call("load_partitions", path=self.image, table="intel", file=log, choose=0,
                                 partitions=loaded["partitions"])["result"]
        self.assertEqual(len(again["partitions"]), 2)
        staged = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=loaded["partitions"])
        self.assertIn("result", self.engine.call("commit", path=self.image, changes=staged["result"]["changes"],
                                                 backup=self.backup))
        self.assertEqual([(status, lba, count) for status, _, lba, count in mbr_entries(self.image_bytes())],
                         [(0x80, 2048, TOTAL), (0, 36864, TOTAL)])
        for why, params, code in (("no such backup", {"file": log, "choose": 2}, "bad_params"),
                                  ("choose as text", {"file": log, "choose": "0"}, "bad_params"),
                                  ("no file", {}, "bad_params"),
                                  ("no such file", {"file": log + ".missing"}, "read_failed")):
            with self.subTest(why):
                self.assertEqual(self.error_code("load_partitions", path=self.image, table="intel", **params), code)
        self.assertEqual(self.error_code("save_partitions", path=self.image, table="intel", file=log), "bad_params")
        self.assertEqual(self.error_code("save_partitions", path=self.image, table="intel", partitions=listed),
                         "bad_params")
        self.assertEqual(self.error_code("save_partitions", path=self.image, table="intel", partitions=listed,
                                         file=os.path.join(self.dir, "no such folder", "backup.log")), "write_failed")

    def test_a_long_backup_file(self):
        """TestDisk reads the first 5 KiB of backup.log and 32-bit sector numbers on Windows:
        Salvor reads all of it, and 64-bit numbers."""
        log = os.path.join(self.dir, "long.log")
        self.addCleanup(lambda: os.path.exists(log) and os.remove(log))
        with open(log, "w", encoding="ascii", newline="\n") as f:
            for i in range(100):
                f.write(f"#{1700000000 + i} backup {i}\n 1 : start=     2048, size=    32768, Id=06, P\n")
            f.write("#1800000000 far out\n 1 : start=5000000000, size=    32768, Id=83, P\n")
        self.assertGreater(os.path.getsize(log), 5 * 1024)
        backups = self.engine.call("load_partitions", path=self.image, table="intel", file=log)["result"]["backups"]
        self.assertEqual(len(backups), 101)
        self.assertEqual(backups[99]["description"], "backup 99")
        self.assertEqual(backups[99]["made"], "2023-11-14T22:14:59Z")
        self.assertEqual(backups[100]["partitions"][0]["start"], 5000000000)
        with open(log, "ab") as f:
            f.write(b"\n" * MIB)
        self.assertEqual(self.error_code("load_partitions", path=self.image, table="intel", file=log), "read_failed")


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
        # Not truncate: on Windows it writes the zeros (the C runtime's _chsize), sparse
        # or not. A byte at the end leaves the rest a hole.
        f.seek(size - 1)
        f.write(b"\0")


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
        # Stop, then a skip straight after it: the stop holds. The search can end before the
        # skip arrives (seen on a busy machine); then there is no job left to take it.
        self.assertNotIn("error", self.engine.call("job_stop", job=job))
        reply = self.engine.call("job_control", job=job, action="skip")
        if "error" in reply:
            self.assertEqual(reply["error"]["code"], "unknown_job", reply)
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
        self.assertEqual(numbered(image), as_numbered(staged["layout"]))
        self.assertEqual(staged["layout_before"], [])
        verify = subprocess.run(["sgdisk", "-v", image], capture_output=True, text=True)
        self.assertIn("No problems found", verify.stdout, verify.stdout)
        os.remove(backup)
        os.remove(image)

    def test_type_codes_as_other_tools_write_them(self):
        for label, table, codes in (("dos", "intel", [0x0c, 0x83]), ("gpt", "gpt", [BASIC_DATA, LINUX_DATA])):
            with self.subTest(table):
                image = self.make(label)
                reply = self.engine.call("check_partitions", path=image, table=table)
                self.assertIn("result", reply, reply)
                self.assertEqual([p["type_code"] for p in reply["result"]["partitions"]], codes)
                # Linux's own GPT type too (upstream checks Linux filesystems only under
                # Microsoft's basic data type).
                self.assertEqual([p["fs"] for p in reply["result"]["partitions"]], ["fat32", "ext4"])
                os.remove(image)

    @needs("sgdisk")
    def test_a_gpt_backup_and_a_partition_added_by_hand(self):
        image = self.make("gpt")
        self.addCleanup(os.remove, image)
        log = image + ".backup.log"
        self.addCleanup(lambda: os.path.exists(log) and os.remove(log))
        listed = self.engine.call("check_partitions", path=image, table="gpt")["result"]["partitions"]
        self.assertIn("result", self.engine.call("save_partitions", path=image, table="gpt", file=log,
                                                 partitions=listed))
        with open(image, "r+b") as f:
            f.write(bytes(34 * 512))
        loaded = self.engine.call("load_partitions", path=image, table="gpt", file=log, choose=0)["result"]
        # TestDisk's backup.log has no room for a GPT type: the partitions come back without
        # one, and TestDisk can't tell what is in them.
        self.assertEqual([(p["start"], p["fs"], p["type_code"]) for p in loaded["partitions"]],
                         [(2048, "unknown", UNUSED), (133120, "unknown", UNUSED)])
        self.assertEqual(self.engine.call("stage_partitions", path=image, table="gpt", partitions=loaded["partitions"])
                         .get("error", {}).get("code"), "no_type")
        for p, code in zip(loaded["partitions"], (BASIC_DATA, LINUX_DATA)):
            p["set_type"] = code
        # Typed, they are checked again.
        typed = self.engine.call("check_partitions", path=image, table="gpt", partitions=loaded["partitions"])
        self.assertIn("result", typed, typed)
        self.assertEqual([(p["fs"], p["label"], p["type_code"]) for p in typed["result"]["partitions"]],
                         [("fat32", "CARD", BASIC_DATA), ("ext4", "linuxdata", LINUX_DATA)])
        reply = self.engine.call("stage_partitions", path=image, table="gpt", partitions=typed["result"]["partitions"])
        self.assertIn("result", reply, reply)
        # Added by hand instead: GPT partitions are primary, and need a type GUID.
        self.assertEqual(self.engine.call("add_partition", path=image, table="gpt", start=2048, end=133119)
                         .get("error", {}).get("code"), "bad_params")
        self.assertEqual(self.engine.call("add_partition", path=image, table="gpt", start=2048, end=133119, type=6)
                         .get("error", {}).get("code"), "bad_params")
        reply = self.engine.call("add_partition", path=image, table="gpt", start=2048, end=133119, type=BASIC_DATA)
        self.assertIn("result", reply, reply)
        added = reply["result"]["partitions"]
        self.assertEqual([(p["start"], p["fs"], p["label"], p["status"], p["type_code"]) for p in added],
                         [(2048, "fat32", "CARD", "primary", BASIC_DATA)])
        reply = self.engine.call("stage_partitions", path=image, table="gpt", partitions=added)
        self.assertIn("result", reply, reply)
        backup = image + ".backup.json"
        self.addCleanup(os.remove, backup)
        self.assertIn("result", self.engine.call("commit", path=image, changes=reply["result"]["changes"],
                                                 backup=backup))
        self.assertEqual(self.layout(image), ("gpt", [(2048, 131072)]))


class HeaderTests(unittest.TestCase):
    """The headers the fork rewrote from public descriptions (docs/testdisk-fork.md), read
    by TestDisk's own checks: UFS superblocks laid out by hand as FreeBSD's
    sys/ufs/ffs/fs.h describes them, and a ReFS boot sector as libfsrefs' notes do. Only
    the fields TestDisk reads are filled in."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-headers-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    @staticmethod
    def ufs(version, size, mount, fsize=2048):
        """Little-endian, as FreeBSD on x86 writes it: fs_size at 0x24 (UFS1, in
        fragments) or 0x438 (UFS2, 64-bit), fs_fsize at 0x34, the last mount point
        (fs_fsmnt) at 0xd4, fs_magic at 0x55c; 1376 bytes in all."""
        sb = bytearray(1376)
        struct.pack_into("<I", sb, 0x34, fsize)
        if version == 1:
            struct.pack_into("<I", sb, 0x24, size // fsize)
            struct.pack_into("<I", sb, 0x55c, 0x00011954)
        else:
            struct.pack_into("<Q", sb, 0x3e8, 65536)            # fs_sblockloc
            struct.pack_into("<Q", sb, 0x438, size // fsize)
            struct.pack_into("<I", sb, 0x55c, 0x19540119)
        sb[0xd4:0xd4 + len(mount)] = mount
        return bytes(sb)

    @staticmethod
    def refs(sectors):
        """"ReFS" at 3, "FSRS" at 16, then the volume's sectors, sector size and sectors
        per cluster, and version 3.4."""
        bs = bytearray(512)
        bs[3:11] = b"ReFS\0\0\0\0"
        bs[16:20] = b"FSRS"
        struct.pack_into("<HH", bs, 20, 0x200, 0)
        struct.pack_into("<QIIBB", bs, 24, sectors, 512, 8, 3, 4)
        return bytes(bs)

    def image(self, places):
        """A 128 MiB image, all zeros but for (byte offset, bytes)."""
        path = os.path.join(self.dir, f"{self.id().rsplit('.', 1)[-1]}.img")
        with open(path, "wb") as f:
            f.truncate(128 * MIB)
            for at, data in places:
                f.seek(at)
                f.write(data)
        self.addCleanup(os.remove, path)
        return path

    def test_ufs2_and_refs_found_by_a_search(self):
        # UFS2's superblock is 64 KiB in; TestDisk keeps UFS in GPT and Sun tables (it
        # gives UFS no Intel type). ReFS has no size TestDisk reads: it takes one sector.
        image = self.image([(67584 * SECTOR + 65536, self.ufs(2, 32 * MIB, b"/home")),
                            (133120 * SECTOR, self.refs(65536))])
        found = self.engine.job("search_partitions", path=image, table="gpt")["partitions"]
        self.assertEqual([(p["start"], p["size"], p["fs"], p["label"]) for p in found],
                         [(67584, 32 * MIB, "ufs2littleendian", "/home"), (133120, SECTOR, "refs", None)])
        self.assertEqual(found[1]["type_code"], BASIC_DATA)

    def test_ufs1_at_a_sector(self):
        # UFS1's superblock is 8 KiB in.
        image = self.image([(2048 * SECTOR + 8192, self.ufs(1, 32 * MIB, b"/usr"))])
        reply = self.engine.call("look_at_offset", path=image, start=2048)
        self.assertIn("result", reply, reply)
        part = reply["result"]["partition"]
        self.assertTrue(reply["result"]["found"])
        self.assertEqual((part["start"], part["size"], part["fs"], part["label"]),
                         (2048, 32 * MIB, "ufslittleendian", "/usr"))


@needs("mkfs.xfs")
class XfsTests(unittest.TestCase):
    """XFS made by mkfs.xfs (version 5, the default since xfsprogs 3.2.3), at sector 2048
    of an image with no table: found by a search for either table type, with its label."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-xfs-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()
        # mkfs.xfs can't start at an offset: make it in a file of its own (300 MiB is the
        # smallest it makes), then copy what isn't zeros into place. Both stay sparse.
        fs = os.path.join(cls.dir, "fs.img")
        with open(fs, "wb") as f:
            f.truncate(320 * MIB)
        subprocess.run(["mkfs.xfs", "-q", "-f", "-L", "salvorxfs", fs], check=True, capture_output=True)
        cls.image = os.path.join(cls.dir, "xfs.img")
        with open(fs, "rb") as src, open(cls.image, "wb") as out:
            out.truncate(2048 * SECTOR + 321 * MIB)
            at = 0
            while True:
                chunk = src.read(MIB)
                if not chunk:
                    break
                if chunk.count(0) != len(chunk):
                    out.seek(2048 * SECTOR + at)
                    out.write(chunk)
                at += len(chunk)
        os.remove(fs)

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    def test_found_by_a_search(self):
        for table, kind in (("intel", 0x83), ("gpt", LINUX_DATA)):
            with self.subTest(table):
                found = self.engine.job("search_partitions", path=self.image, table=table)["partitions"]
                self.assertEqual([(p["start"], p["size"], p["fs"], p["label"], p["type_code"]) for p in found],
                                 [(2048, 320 * MIB, "xfs5", "salvorxfs", kind)])


class EwfTests(unittest.TestCase):
    """HandMadeTests' two FAT16 partitions with the table wiped, as an EnCase image: found
    by a search through libewf, and the table staged, but never written into the E01."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-partitions-e01-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()
        try:
            skip_unless_e01(cls.engine)
        except BaseException:
            cls.engine.close()
            shutil.rmtree(cls.dir, ignore_errors=True)
            raise
        fs = os.path.join(cls.dir, "fat16.img")
        Fat16(fs, {"PHOTO.JPG": b"\xff\xd8 not really a photo " * 100, "notes.txt": b"hello\n"})
        with open(fs, "rb") as f:
            fat = f.read()
        os.remove(fs)
        raw = os.path.join(cls.dir, "drive.img")
        data = bytearray(64 * MIB)
        for start in HandMadeTests.STARTS:
            data[start * SECTOR:start * SECTOR + len(fat)] = fat
        with open(raw, "wb") as f:
            f.write(data)
        cls.image = make_e01(raw, os.path.join(cls.dir, "drive"))
        os.remove(raw)

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    def test_a_lost_table_found_and_staged_but_not_written(self):
        before = digest(self.image)
        found = self.engine.job("search_partitions", path=self.image, table="intel")["partitions"]
        self.assertEqual([(p["start"], p["size"], p["fs"]) for p in found],
                         [(s, TOTAL * SECTOR, "fat16") for s in HandMadeTests.STARTS])
        staged = self.engine.call("stage_partitions", path=self.image, table="intel", partitions=found)
        self.assertIn("result", staged, staged)
        self.assertEqual(changed_sectors(staged["result"]["changes"]), {0})
        backup = os.path.join(self.dir, "backup.json")
        reply = self.engine.call("commit", path=self.image, changes=staged["result"]["changes"], backup=backup)
        self.assertEqual(reply.get("error", {}).get("code"), "ewf_image", reply)
        self.assertFalse(os.path.exists(backup))
        self.assertEqual(digest(self.image), before)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
