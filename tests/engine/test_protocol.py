#!/usr/bin/env python3
"""Drives a real salvor-engine over its JSON Lines protocol (docs/protocol.md).

    python3 -I tests/engine/test_protocol.py path/to/salvor-engine

Disk images are made on the fly in a temporary folder with sfdisk, mkfs.vfat,
mkfs.ext4 and mkntfs; tests whose tools are missing are skipped. Every test that
opens an image checks the image is byte-for-byte unchanged afterwards.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ENGINE = None
MIB = 1024 * 1024


def have(*tools):
    return all(shutil.which(t) for t in tools)


def run(*args, **kwargs):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kwargs)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(MIB), b""):
            h.update(block)
    return h.hexdigest()


def put(image, fs_image, start_sector):
    """Copies a filesystem image into a disk image at a sector, like dd conv=notrunc."""
    with open(fs_image, "rb") as src, open(image, "r+b") as dst:
        dst.seek(start_sector * 512)
        shutil.copyfileobj(src, dst)


class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.next_id = 1
        self.events = []  # events that arrived before each reply, oldest first

    def raw(self, line):
        """Sends a line and returns the reply; events on the way go to self.events."""
        self.proc.stdin.write(line.encode() + b"\n")
        self.proc.stdin.flush()
        while True:
            message = json.loads(self.proc.stdout.readline())
            if "event" not in message:
                return message
            self.events.append(message)

    def call(self, method, **params):
        request = {"id": self.next_id, "method": method, "params": params}
        self.next_id += 1
        reply = self.raw(json.dumps(request))
        assert reply["id"] == request["id"], reply
        return reply

    def hello(self):
        reply = self.call("hello", protocol=1)
        assert "result" in reply, reply
        return reply["result"]

    def close(self):
        if self.proc.poll() is None:
            try:
                self.call("shutdown")
            except (BrokenPipeError, ValueError):
                pass
        self.proc.stdin.close()
        self.proc.wait(timeout=10)
        self.proc.stdout.close()


class ProtocolTests(unittest.TestCase):
    def setUp(self):
        self.engine = Engine()

    def tearDown(self):
        self.engine.close()

    def test_requests_wait_for_hello(self):
        reply = self.engine.call("list_sources")
        self.assertEqual(reply["error"]["code"], "not_greeted")

    def test_hello(self):
        result = self.engine.hello()
        self.assertEqual(result["protocol"], 1)
        self.assertTrue(result["build_id"].startswith(result["version"]))
        self.assertIn("version", result["core"])
        self.assertIn(result["platform"], ("linux", "windows"))
        self.assertIsInstance(result["admin"], bool)
        self.assertIs(result["read_only"], False)

    def test_other_build_is_refused(self):
        reply = self.engine.call("hello", protocol=1, build_id="0.0.0+other")
        self.assertEqual(reply["error"]["code"], "build_mismatch")

    def test_other_protocol_is_refused(self):
        reply = self.engine.call("hello", protocol=99)
        self.assertEqual(reply["error"]["code"], "protocol_mismatch")

    def test_bad_lines_get_an_error_and_the_engine_carries_on(self):
        reply = self.engine.raw("this is not json")
        self.assertEqual(reply["error"]["code"], "bad_request")
        self.assertIsNone(reply["id"])
        self.assertEqual(self.engine.hello()["protocol"], 1)

    def test_unknown_method(self):
        self.engine.hello()
        self.assertEqual(self.engine.call("format_everything")["error"]["code"], "unknown_method")

    def test_list_sources(self):
        self.engine.hello()
        result = self.engine.call("list_sources")["result"]
        self.assertIsInstance(result["drives"], list)
        self.assertIsInstance(result["volumes"], list)
        for drive in result["drives"]:
            self.assertGreater(drive["size"], 0)
            self.assertIn(drive["table"]["type"],
                          ("intel", "gpt", "none", "mac", "sun", "xbox", "humax", "unknown"))

    def test_missing_image(self):
        self.engine.hello()
        reply = self.engine.call("open_source", path="/nonexistent/salvor-test.img")
        self.assertEqual(reply["error"]["code"], "open_failed")


@unittest.skipUnless(have("sfdisk", "mkfs.vfat", "mkfs.ext4"), "needs sfdisk, mkfs.vfat and mkfs.ext4")
class ImageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-test-")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.engine.hello()

    def tearDown(self):
        self.engine.close()

    def path(self, name):
        return os.path.join(self.dir, name)

    def fs(self, name, size_mib, *mkfs):
        path = self.path(name)
        with open(path, "wb") as f:
            f.truncate(size_mib * MIB)
        run(*mkfs, path)
        return path

    def open_unchanged(self, image):
        before = sha256(image)
        reply = self.engine.call("open_source", path=image)
        self.assertEqual(sha256(image), before, "the engine changed the image")
        self.assertIn("result", reply, reply)
        return reply["result"]

    def test_mbr(self):
        image = self.path("mbr.img")
        with open(image, "wb") as f:
            f.truncate(64 * MIB)
        run("sfdisk", "-q", image,
            input=b"label: dos\nstart=2048, size=40960, type=c, bootable\nstart=43008, size=40960, type=83\n")
        put(image, self.fs("fat.fs", 20, "mkfs.vfat", "-n", "PHOTOS"), 2048)
        put(image, self.fs("ext.fs", 20, "mkfs.ext4", "-q", "-L", "old-home"), 43008)
        result = self.open_unchanged(image)
        self.assertEqual(result["table"], {"type": "intel", "name": "Intel", "detected": True,
                                           "detected_type": "intel", "chosen": False})
        self.assertTrue(result["source"]["image"])
        self.assertEqual(result["source"]["size"], 64 * MIB)
        fat, ext = result["partitions"]
        self.assertEqual((fat["index"], fat["status"], fat["start"], fat["end"]), (1, "bootable", 2048, 43007))
        self.assertEqual((fat["fs"], fat["label"]), ("fat16", "PHOTOS"))
        self.assertEqual((ext["index"], ext["status"], ext["fs"], ext["label"]), (2, "primary", "ext4", "old-home"))
        self.assertEqual(ext["size"], 40960 * 512)
        self.assertEqual(result["warnings"], [])
        self.assertIn("Partition table type (auto): Intel", result["report"])
        # TestDisk's own log lines arrive as events, one complete line each.
        logs = [e for e in self.engine.events if e["event"] == "log"]
        self.assertIn({"event": "log", "level": "info", "tool": "testdisk",
                       "text": "Partition table type (auto): Intel"}, logs)
        for event in logs:
            self.assertIn(event["level"], ("debug", "info", "warning", "error"))
            # Which program wrote it, so the app keeps TestDisk's lines in testdisk.log.
            self.assertEqual(event["tool"], "testdisk")
            self.assertNotIn("\n", event["text"])

    @unittest.skipUnless(have("mkntfs"), "needs mkntfs")
    def test_gpt(self):
        image = self.path("gpt.img")
        with open(image, "wb") as f:
            f.truncate(64 * MIB)
        run("sfdisk", "-q", image, input=(
            b"label: gpt\n"
            b"start=2048, size=40960, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7, name=\"Data\"\n"))
        put(image, self.fs("ntfs.fs", 20, "mkntfs", "-q", "-F", "-L", "BACKUPS"), 2048)
        result = self.open_unchanged(image)
        self.assertEqual(result["table"]["type"], "gpt")
        (ntfs,) = result["partitions"]
        self.assertEqual((ntfs["fs"], ntfs["label"], ntfs["name"]), ("ntfs", "BACKUPS", "Data"))
        self.assertEqual((ntfs["start"], ntfs["end"]), (2048, 43007))

    def test_bitlocker_is_explained(self):
        image = self.path("bitlocker.img")
        with open(image, "wb") as f:
            f.truncate(32 * MIB)
        run("sfdisk", "-q", image, input=b"label: dos\nstart=2048, size=20480, type=7\n")
        with open(image, "r+b") as f:
            f.seek(2048 * 512)
            f.write(b"\xeb\x58\x90-FVE-FS-" + bytes(499) + b"\x55\xaa")
        result = self.open_unchanged(image)
        self.assertTrue(result["partitions"][0]["bitlocker"])
        self.assertIn("bitlocker", [w["code"] for w in result["warnings"]])

    def test_no_partition_table(self):
        image = self.fs("superfloppy.img", 20, "mkfs.vfat", "-n", "CARD")
        result = self.open_unchanged(image)
        self.assertEqual(result["table"]["type"], "none")
        self.assertEqual([p["label"] for p in result["partitions"]], ["CARD"])
        # The whole drive has no number in a table that isn't there.
        self.assertEqual(result["partitions"][0]["index"], 0)

    def test_a_chosen_table_type(self):
        # Overview → Change…: the type is used instead of the one TestDisk works out,
        # as its own Intel/EFI GPT/…/None menu does; the detected one is still given.
        image = self.path("chosen.img")
        with open(image, "wb") as f:
            f.truncate(32 * MIB)
        run("sfdisk", "-q", image, input=b"label: dos\nstart=2048, size=40960, type=c\n")
        put(image, self.fs("chosen-fat.fs", 20, "mkfs.vfat", "-n", "TRIP"), 2048)
        none = self.engine.call("open_source", path=image, table="none")["result"]
        self.assertEqual(none["table"], {"type": "none", "name": "None", "detected": True,
                                         "detected_type": "intel", "chosen": True})
        # No table: the whole drive is read as one filesystem, and the MBR isn't one.
        self.assertEqual([(p["index"], p["start"], p["size"]) for p in none["partitions"]], [(0, 0, 32 * MIB)])
        self.assertIn("Partition table type (chosen): None, detected: Intel", none["report"])
        gpt = self.engine.call("open_source", path=image, table="gpt")["result"]
        self.assertEqual((gpt["table"]["type"], gpt["table"]["chosen"]), ("gpt", True))
        self.assertEqual(gpt["partitions"], [])
        # null is the same as leaving it out.
        auto = self.engine.call("open_source", path=image, table=None)["result"]
        self.assertEqual((auto["table"]["type"], auto["table"]["chosen"]), ("intel", False))
        self.assertEqual([p["label"] for p in auto["partitions"]], ["TRIP"])
        for bad in ("mbr", "Intel", "", 1, ["gpt"]):
            with self.subTest(table=bad):
                reply = self.engine.call("open_source", path=image, table=bad)
                self.assertEqual(reply["error"]["code"], "bad_params", reply)

    def test_choosing_a_table_where_none_was_found(self):
        image = self.fs("chosen-floppy.img", 20, "mkfs.vfat", "-n", "CARD")
        result = self.open_unchanged(image)
        self.assertEqual((result["table"]["type"], result["table"]["detected_type"]), ("none", "none"))
        sun = self.engine.call("open_source", path=image, table="sun")["result"]
        self.assertEqual(sun["table"], {"type": "sun", "name": "Sun", "detected": True,
                                        "detected_type": "none", "chosen": True})


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_protocol.py path/to/salvor-engine")
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
