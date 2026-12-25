#!/usr/bin/env python3
"""Deep scan through a real salvor-engine (docs/protocol.md, "Deep scan").

    python3 -I tests/engine/test_deepscan.py path/to/salvor-engine

The images are made here, in Python, so these tests run on Windows too: files of
formats whose length PhotoRec reads from the file itself (PNG, BMP, ZIP, WAV), placed
at sector boundaries in an image with no partition table. Recovered files must match
the originals byte for byte, and the image must be unchanged. The FAT test, which
checks "free space only", needs mkfs.vfat and is skipped without it. The E01 tests
need libewf's ewfacquire and an engine built with libewf.
"""
import hashlib
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import wave
import zipfile
import zlib

ENGINE = None
MIB = 1024 * 1024
GIB = 1024 * MIB


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def file_sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(MIB), b""):
            h.update(block)
    return h.hexdigest()


# ---- files PhotoRec recovers exactly ------------------------------------------------------

def png(width, height, seed):
    rows = b"".join(b"\x00" + bytes((x * seed + y * 7 + seed * 13) & 255 for x in range(width * 3))
                    for y in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def bmp(width, height, seed):
    row = (width * 3 + 3) // 4 * 4
    pixels = b"".join(bytes((x * seed + y) & 255 for x in range(width * 3)) + bytes(row - width * 3)
                      for y in range(height))
    return (b"BM" + struct.pack("<IHHI", 54 + len(pixels), 0, 0, 54)
            + struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(pixels), 2835, 2835, 0, 0) + pixels)


def zip_file(seed):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("notes.txt", f"salvor test {seed}\n" * 50)
        z.writestr("data.bin", bytes((i * seed) & 255 for i in range(3000)))
    return buffer.getvalue()


def wav_file(seed):
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(8000)
        w.writeframes(bytes((i * seed) & 255 for i in range(16000)))
    return buffer.getvalue()


SAMPLES = {
    "photo.png": png(16, 16, 1),
    "chart.png": png(40, 12, 3),
    "scan.bmp": bmp(20, 10, 5),
    "notes.zip": zip_file(7),
    "voice.wav": wav_file(9),
}


def make_sparse(f):
    """Marks a file sparse on Windows, as Linux files are without asking: unwritten
    parts then take no room, and NTFS doesn't fill gigabytes of zeros before a write
    far into the file."""
    if os.name != "nt":
        return
    import ctypes
    import msvcrt
    from ctypes import wintypes
    FSCTL_SET_SPARSE = 0x000900C4
    returned = wintypes.DWORD()
    ctypes.windll.kernel32.DeviceIoControl(wintypes.HANDLE(msvcrt.get_osfhandle(f.fileno())), FSCTL_SET_SPARSE,
                                           None, 0, None, 0, ctypes.byref(returned), None)


def raw_image(path, size, files, spacing=MIB):
    """An image with no partition table: files[i] at (i + 1) * spacing, zeros elsewhere."""
    with open(path, "wb") as f:
        make_sparse(f)
        f.truncate(size)
        for i, data in enumerate(files):
            f.seek((i + 1) * spacing)
            f.write(data)


def mbr_image(path, size, part_start, part_size, files):
    """An MBR with one Linux partition (0x83) from part_start, sizes in bytes; files[i]
    at (i + 1) MiB into the partition."""
    with open(path, "wb") as f:
        make_sparse(f)
        f.truncate(size)
        # Status, CHS start (past CHS: 1023/254/63), type, CHS end, first sector, sectors.
        entry = struct.pack("<B3sB3sII", 0, b"\xfe\xff\xff", 0x83, b"\xfe\xff\xff",
                            part_start // 512, part_size // 512)
        f.seek(446)
        f.write(entry)
        f.seek(510)
        f.write(b"\x55\xaa")
        for i, data in enumerate(files):
            f.seek(part_start + (i + 1) * MIB)
            f.write(data)


def recovered_in(out, finished):
    """SHA-256 of every file a save-everything scan put in out, by name."""
    found = {}
    for n in range(finished["first_folder"], finished["last_folder"] + 1):
        folder = os.path.join(out, f"recup_dir.{n}")
        if not os.path.isdir(folder):
            continue
        for name in os.listdir(folder):
            if name != "report.xml":
                found[name] = file_sha256(os.path.join(folder, name))
    return found


def fat_image(path, size=32 * MIB):
    """An empty FAT16 filesystem; returns where its data area starts."""
    with open(path, "wb") as f:
        f.truncate(size)
    subprocess.run(["mkfs.vfat", "-F", "16", "-s", "4", "-n", "CARD", path],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with open(path, "rb") as f:
        boot = f.read(512)
    sector, _, reserved, fats, root_entries = struct.unpack_from("<HBHBH", boot, 11)
    fat_size = struct.unpack_from("<H", boot, 22)[0]
    return (reserved + fats * fat_size) * sector + root_entries * 32


class Engine:
    def __init__(self, env=None):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env)
        self.next_id = 1
        self.events = []
        self.libraries = self.call("hello", protocol=1)["result"]["libraries"]

    def send(self, method, **params):
        request = {"id": self.next_id, "method": method, "params": params}
        self.next_id += 1
        self.proc.stdin.write(json.dumps(request).encode() + b"\n")
        self.proc.stdin.flush()
        return request["id"]

    def read(self):
        line = self.proc.stdout.readline()
        if not line:
            raise EOFError("the engine closed its output")
        return json.loads(line)

    def call(self, method, **params):
        """Sends a request and returns its reply; events on the way go to self.events."""
        request_id = self.send(method, **params)
        while True:
            message = self.read()
            if "event" in message:
                self.events.append(message)
            elif message.get("id") == request_id:
                return message

    def until_finished(self, job, on_event=None, timeout=120):
        """Events of a job until its job_finished, which is returned."""
        deadline = time.monotonic() + timeout
        for event in [e for e in self.events if e.get("job") == job]:
            if on_event:
                on_event(event)
            if event["event"] == "job_finished":
                return event
        while time.monotonic() < deadline:
            message = self.read()
            if "event" not in message:
                continue
            self.events.append(message)
            if message.get("job") != job:
                continue
            if on_event:
                on_event(message)
            if message["event"] == "job_finished":
                return message
        raise TimeoutError("the job didn't finish")

    def close(self):
        if self.proc.poll() is None:
            try:
                self.call("shutdown")
            except (BrokenPipeError, EOFError, OSError):
                pass
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        self.proc.wait(timeout=60)
        self.proc.stdout.close()


class DeepScanTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-deepscan-")
        cls.small = os.path.join(cls.dir, "small.img")
        raw_image(cls.small, 8 * MIB, list(SAMPLES.values()))
        # Big enough that a scan runs for a while: sparse where the system allows.
        cls.big = os.path.join(cls.dir, "big.img")
        raw_image(cls.big, 4 * GIB, list(SAMPLES.values()))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)

    def tearDown(self):
        self.engine.close()

    def scan(self, image, **params):
        settings = {"path": image, "destination": self.out, "partition": None,
                    "space": "whole", "filesystem": "other", "paranoid": 1}
        settings.update(params)
        reply = self.engine.call("deep_scan", **settings)
        self.assertIn("result", reply, reply)
        return reply["result"]["job"]

    def recovered(self, finished):
        """SHA-256 of every file the scan saved, by name."""
        found = {}
        for n in range(finished["first_folder"], finished["last_folder"] + 1):
            folder = os.path.join(self.out, f"recup_dir.{n}")
            for name in os.listdir(folder):
                if name != "report.xml":
                    found[name] = file_sha256(os.path.join(folder, name))
        return found

    def test_list_formats(self):
        formats = self.engine.call("list_formats")["result"]["formats"]
        self.assertGreater(len(formats), 300)
        self.assertEqual([f["index"] for f in formats], list(range(len(formats))))
        extensions = {f["extension"] for f in formats}
        self.assertTrue({"jpg", "png", "zip", "pdf", "mkv"} <= extensions)
        for f in formats:
            self.assertIsInstance(f["description"], str)
            self.assertIsInstance(f["default"], bool)

    def test_bad_requests_are_refused_before_anything_starts(self):
        missing = os.path.join(self.dir, "no-such-folder")
        cases = [
            {"path": self.small},
            {"path": self.small, "destination": missing},
            {"path": self.small, "destination": self.out, "paranoid": 5},
            {"path": self.small, "destination": self.out, "space": "most"},
            {"path": self.small, "destination": self.out, "partition": {"start": 1}},
            {"path": self.small, "destination": self.out, "formats": []},
            {"path": self.small, "destination": self.out, "formats": [100000]},
            {"path": self.small, "destination": self.out, "map_cells": -1},
            {"path": self.small, "destination": self.out, "map_cells": 4097},
            {"path": self.small, "destination": self.out, "map_cells": 1.5},
            {"path": self.small, "destination": self.out, "map_cells": "16"},
            {"path": self.small, "destination": self.out, "save": "keep"},
            {"path": self.small, "destination": self.out, "table": "mbr"},
            {"path": self.small, "destination": self.out, "table": 0},
        ]
        for params in cases:
            with self.subTest(params=params):
                reply = self.engine.call("deep_scan", **params)
                self.assertEqual(reply["error"]["code"], "bad_params", reply)
        self.assertEqual(os.listdir(self.out), [])

    def test_stopping_a_job_that_isnt_running(self):
        self.assertEqual(self.engine.call("job_stop", job=99)["error"]["code"], "unknown_job")

    def test_recovers_every_file(self):
        before = file_sha256(self.small)
        job = self.scan(self.small)
        finished = self.engine.until_finished(job)
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(file_sha256(self.small), before, "the scan changed the image")
        found = self.recovered(finished)
        self.assertEqual(sorted(found.values()), sorted(sha256(d) for d in SAMPLES.values()))
        self.assertEqual(finished["files"], len(SAMPLES))
        self.assertEqual(finished["bytes"], sum(len(d) for d in SAMPLES.values()))
        self.assertEqual(finished["types"], {"png": 2, "bmp": 1, "zip": 1, "wav": 1})
        self.assertFalse(finished["session_saved"])
        # PhotoRec's report and log go beside the files; no session is left behind.
        self.assertTrue(os.path.exists(os.path.join(self.out, "recup_dir.1", "report.xml")))
        self.assertTrue(os.path.exists(os.path.join(self.out, "photorec.log")))
        self.assertFalse(os.path.exists(os.path.join(self.out, "photorec.ses")))
        # Every event of the job carries its number; it finishes once.
        ours = [e for e in self.engine.events if e.get("job") == job]
        self.assertEqual([e["event"] for e in ours].count("job_finished"), 1)
        self.assertTrue(all(e["event"] in ("log", "message", "job_progress", "job_finished") for e in ours))

    def test_the_sector_map_and_the_newest_files(self):
        formats = {f["extension"]: f["index"] for f in self.engine.call("list_formats")["result"]["formats"]}
        before = file_sha256(self.small)
        finished = self.engine.until_finished(self.scan(self.small, map_cells=16))
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(file_sha256(self.small), before, "the scan changed the image")
        # 16 parts of 512 KiB. The samples start at 1, 2, 3, 4 and 5 MiB, each smaller
        # than a part. A part says the type of file as saved: the WAV is PhotoRec's riff
        # format, saved as a .wav.
        expected = [-1] * 16
        for cell, ext in zip((2, 4, 6, 8, 10), ("png", "png", "bmp", "zip", "wav")):
            expected[cell] = ext
        self.assertEqual([finished["map_types"][v] if v >= 0 else v for v in finished["map"]], expected)
        # The newest first, named from the destination, as finally saved: PhotoRec names a
        # file by its sector, and a zip also after the first file in it.
        names = ["f0002048.png", "f0004096.png", "f0006144.bmp", "f0008192_notes.zip", "f0010240.wav"]
        newest = finished["newest"]
        self.assertEqual([f["file"] for f in newest], [f"recup_dir.1/{n}" for n in reversed(names)])
        self.assertEqual([f["size"] for f in newest], [len(d) for d in reversed(list(SAMPLES.values()))])
        self.assertEqual([f["format"] for f in newest], [formats[e] for e in ("riff", "zip", "bmp", "png", "png")])
        # Counted by extension as saved while the scan runs, as the folders say at the end.
        self.assertEqual(finished["saved"], {"png": 2, "bmp": 1, "zip": 1, "wav": 1})
        self.assertEqual(finished["saved"], finished["types"])
        for event in self.engine.events:
            if event.get("event") == "job_progress" and "saved" in event:
                self.assertTrue(set(event["saved"]) <= {"png", "bmp", "zip", "wav"}, event["saved"])

    # ---- list first, then save the files chosen (save: "list", recover_found) -----------

    def found(self):
        """found.jsonl's lines, in order."""
        with open(os.path.join(self.out, "found.jsonl"), encoding="utf-8") as f:
            return [json.loads(line) for line in f if line.strip()]

    def recover(self, **params):
        settings = {"path": self.small, "catalogue": os.path.join(self.out, "found.jsonl")}
        settings.update(params)
        reply = self.engine.call("recover_found", **settings)
        self.assertIn("result", reply, reply)
        return self.engine.until_finished(reply["result"]["job"])

    NAMES = ["f0002048.png", "f0004096.png", "f0006144.bmp", "f0008192_notes.zip", "f0010240.wav"]

    def test_listing_keeps_no_files_and_says_where_each_one_is(self):
        before = file_sha256(self.small)
        finished = self.engine.until_finished(self.scan(self.small, save="list"))
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(file_sha256(self.small), before, "the scan changed the image")
        self.assertEqual(finished["catalogue"], "found.jsonl")
        self.assertEqual(finished["files"], len(SAMPLES))
        self.assertEqual(finished["bytes"], sum(len(d) for d in SAMPLES.values()))
        self.assertEqual(finished["types"], {"png": 2, "bmp": 1, "zip": 1, "wav": 1})
        entries = self.found()
        self.assertEqual([e["id"] for e in entries], [1, 2, 3, 4, 5])
        self.assertEqual([e["name"] for e in entries], self.NAMES)
        self.assertEqual([e["ext"] for e in entries], ["png", "png", "bmp", "zip", "wav"])
        # Each file's data, read from the image at its runs, is the original file.
        with open(self.small, "rb") as image:
            for entry, data in zip(entries, SAMPLES.values()):
                self.assertEqual(entry["size"], len(data))
                pieces = []
                for start, length in entry["runs"]:
                    image.seek(start)
                    pieces.append(image.read(length))
                self.assertEqual(b"".join(pieces), data, entry["name"])
        # Nothing of the files is kept: only the list, which drive it is of, PhotoRec's
        # log and the previews.
        self.assertEqual(sorted(os.listdir(self.out)), ["drive.json", "found.jsonl", "photorec.log", "previews"])
        self.assertEqual(os.listdir(os.path.join(self.out, "previews")), [])
        with open(os.path.join(self.out, "drive.json"), encoding="utf-8") as f:
            self.assertEqual(json.load(f), {"size": os.path.getsize(self.small)})

    def test_a_second_search_in_the_same_folder_adds_to_the_list(self):
        self.engine.until_finished(self.scan(self.small, save="list"))
        second = self.engine.until_finished(self.scan(self.small, save="list"))
        self.assertEqual(second["result"], "completed", second)
        self.assertEqual(second["files"], len(SAMPLES))
        self.assertEqual([e["id"] for e in self.found()], list(range(1, 11)))

    def test_saving_chosen_files_under_new_names(self):
        finished = self.engine.until_finished(self.scan(self.small, save="list"))
        self.assertEqual(finished["result"], "completed", finished)
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        data = list(SAMPLES.values())
        # Renamed (one in Afrikaans with an accent), and one under the name it was found with.
        done = self.recover(destination=target, files=[{"id": 1, "name": "Holiday.png"},
                                                       {"id": 5, "name": "Ouma se stem é.wav"}, {"id": 3}])
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual(done["files"], 3)
        self.assertEqual(done["failed"], [])
        self.assertEqual(sorted(os.listdir(target)), sorted(["Holiday.png", "Ouma se stem é.wav", "f0006144.bmp"]))
        self.assertEqual({s["id"]: s["name"] for s in done["saved"]},
                         {1: "Holiday.png", 5: "Ouma se stem é.wav", 3: "f0006144.bmp"})
        self.assertEqual(file_sha256(os.path.join(target, "Holiday.png")), sha256(data[0]))
        self.assertEqual(file_sha256(os.path.join(target, "Ouma se stem é.wav")), sha256(data[4]))
        self.assertEqual(file_sha256(os.path.join(target, "f0006144.bmp")), sha256(data[2]))
        # Saved again: the name is taken, so the new file gets another and nothing is
        # written over. A number not in the list is reported, and the rest still saved.
        again = self.recover(destination=target, files=[{"id": 1, "name": "Holiday.png"}, {"id": 99}])
        self.assertEqual(again["result"], "completed", again)
        self.assertEqual([s["name"] for s in again["saved"]], ["Holiday (2).png"])
        self.assertEqual([f["id"] for f in again["failed"]], [99])
        self.assertEqual(file_sha256(os.path.join(target, "Holiday (2).png")), sha256(data[0]))
        self.assertEqual(file_sha256(os.path.join(target, "Holiday.png")), sha256(data[0]))

    def test_every_file_saved_from_the_list_matches_the_original(self):
        self.engine.until_finished(self.scan(self.small, save="list"))
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        done = self.recover(destination=target, files=[{"id": e["id"]} for e in self.found()])
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual(sorted(file_sha256(os.path.join(target, n)) for n in os.listdir(target)),
                         sorted(sha256(d) for d in SAMPLES.values()))
        self.assertEqual(done["bytes"], sum(len(d) for d in SAMPLES.values()))

    def test_files_are_never_read_from_another_drive(self):
        # Another drive can take the name of the one searched (/dev/sdb). Here, another
        # image at the same path: a different size, so not the drive the list is of.
        image = os.path.join(self.dir, "renamed.img")
        raw_image(image, 8 * MIB, list(SAMPLES.values()))
        self.assertEqual(self.engine.until_finished(self.scan(image, save="list"))["result"], "completed")
        raw_image(image, 16 * MIB, list(SAMPLES.values()))
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        done = self.recover(path=image, destination=target, files=[{"id": 1}])
        self.assertEqual(done["result"], "failed", done)
        self.assertIn("isn't the drive", done["message"])
        self.assertEqual(os.listdir(target), [])
        # Nor is another drive's search added to the list.
        again = self.engine.until_finished(self.scan(image, save="list"))
        self.assertEqual(again["result"], "failed", again)
        self.assertEqual(len(self.found()), len(SAMPLES))

    def test_what_was_saved_is_noted_beside_the_list(self):
        self.engine.until_finished(self.scan(self.small, save="list"))
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        self.recover(destination=target, files=[{"id": 1, "name": "Holiday.png"}, {"id": 3}])
        # A copy to look at isn't noted.
        copies = tempfile.mkdtemp(prefix="copies-", dir=self.dir)
        copy = self.recover(destination=copies, files=[{"id": 2}], copy=True)
        self.assertEqual(copy["result"], "completed", copy)
        with open(os.path.join(self.out, "saved.jsonl"), encoding="utf-8") as f:
            saved = [json.loads(line) for line in f]
        self.assertEqual(saved, [{"id": 1, "name": "Holiday.png", "folder": target},
                                 {"id": 3, "name": "f0006144.bmp", "folder": target}])

    def test_what_the_drive_cant_read_is_zeros_and_the_rest_is_kept(self):
        # A file whose second half lies past the end of the image, as a bad patch on a
        # failing drive would: the half that can be read is saved, the rest is zeros,
        # and the file is reported damaged. A whole file beside it is saved as it is.
        data = bytes((i * 7 + 3) & 255 for i in range(MIB))
        image = os.path.join(self.dir, "edge.img")
        with open(image, "wb") as f:
            f.write(data)
        half = 64 * 1024
        with open(os.path.join(self.out, "found.jsonl"), "w", encoding="utf-8") as f:
            f.write(json.dumps({"id": 1, "name": "edge.bin", "ext": "bin", "format": 0, "size": 2 * half,
                                "runs": [[MIB - half, 2 * half]]}) + "\n")
            f.write(json.dumps({"id": 2, "name": "whole.bin", "ext": "bin", "format": 0, "size": half,
                                "runs": [[0, half]]}) + "\n")
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        done = self.recover(path=image, destination=target, files=[{"id": 1}, {"id": 2}])
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual({s["id"]: s.get("damaged", False) for s in done["saved"]}, {1: True, 2: False})
        with open(os.path.join(target, "edge.bin"), "rb") as f:
            self.assertEqual(f.read(), data[MIB - half:] + bytes(half))
        with open(os.path.join(target, "whole.bin"), "rb") as f:
            self.assertEqual(f.read(), data[:half])

    def test_bad_save_requests_are_refused_before_anything_starts(self):
        catalogue = os.path.join(self.out, "found.jsonl")
        with open(catalogue, "w", encoding="utf-8"):
            pass
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        good = {"path": self.small, "catalogue": catalogue, "destination": target, "files": [{"id": 1}]}
        changes = [{"path": None}, {"catalogue": os.path.join(self.dir, "missing.jsonl")},
                   {"destination": os.path.join(self.dir, "missing")}, {"files": []},
                   {"files": [{"id": 0}]}, {"files": [{"id": 1.5}]}, {"files": [{"id": 1}, {"id": 1}]}]
        changes += [{"files": [{"id": 1, "name": name}]}
                    for name in ["", "../out.png", "a/b.png", "a\\b.png", "bad:name.png", "end.", "end ",
                                 "con", "NUL.txt", "tab\there.png"]]
        for change in changes:
            params = dict(good)
            params.update(change)
            params = {k: v for k, v in params.items() if v is not None}
            with self.subTest(change=change):
                reply = self.engine.call("recover_found", **params)
                self.assertEqual(reply["error"]["code"], "bad_params", reply)
        self.assertEqual(os.listdir(target), [])

    def test_no_map_unless_asked(self):
        job = self.scan(self.small)
        finished = self.engine.until_finished(job)
        self.assertEqual(finished["result"], "completed", finished)
        self.assertNotIn("map", finished)
        self.assertFalse([e for e in self.engine.events if e.get("job") == job and "map" in e])
        self.assertEqual(len(finished["newest"]), 5)

    def test_a_second_scan_into_the_same_folder_goes_into_new_folders(self):
        first = self.engine.until_finished(self.scan(self.small))
        second = self.engine.until_finished(self.scan(self.small))
        self.assertEqual((first["first_folder"], second["first_folder"]), (1, 2))
        self.assertEqual(second["files"], len(SAMPLES))

    def test_only_the_chosen_formats(self):
        formats = self.engine.call("list_formats")["result"]["formats"]
        png_formats = [f["index"] for f in formats if f["extension"] == "png"]
        finished = self.engine.until_finished(self.scan(self.small, formats=png_formats))
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(finished["types"], {"png": 2})

    def test_progress_then_stop(self):
        progress = []

        def stop_at_first_progress(event):
            if event["event"] == "job_progress" and not progress:
                progress.append(event)
                self.engine.send("job_stop", job=job)

        job = self.scan(self.big, map_cells=64)
        finished = self.engine.until_finished(job, stop_at_first_progress)
        if not progress:
            # Too fast to stop is fine; a scan that didn't run is not.
            self.assertEqual(finished["result"], "completed", finished)
            self.skipTest("this computer scanned 4 GiB before the first progress report")
        event = progress[0]
        self.assertIn(event["phase"], ("blocksize", "main"))
        self.assertEqual(event["total"], 4 * GIB)
        self.assertTrue(0 < event["done"] <= event["total"], event)
        for key in ("pass", "files", "elapsed"):
            self.assertIsInstance(event[key], (int, float))
        self.assertIsInstance(event["types"], dict)
        # The first progress carries the map, whatever the scan has found yet.
        self.assertEqual(len(event["map"]), 64)
        self.assertTrue(all(v == -1 or 0 <= v < len(event["map_types"]) for v in event["map"]), event)
        self.assertEqual(finished["result"], "stopped", finished)
        self.assertEqual(len(finished["map"]), 64)
        # A stopped scan keeps PhotoRec's session, to carry on from later.
        self.assertTrue(finished["session_saved"])
        self.assertTrue(os.path.exists(os.path.join(self.out, "photorec.ses")))

    def test_the_engine_stops_its_jobs_when_the_app_goes(self):
        job = self.scan(self.big)
        self.engine.proc.stdin.close()
        finished = self.engine.until_finished(job)
        self.assertEqual(finished["result"], "stopped", finished)
        self.assertEqual(self.engine.proc.wait(timeout=60), 0)


class LargeImageTests(unittest.TestCase):
    """Offsets past 2 and 4 GiB: with 32-bit file offsets (mingw's default) the image
    wouldn't open, or reads that far would fail."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="salvor-large-")
        self.out = os.path.join(self.dir, "out")
        os.mkdir(self.out)
        self.engine = Engine()

    def tearDown(self):
        self.engine.close()
        shutil.rmtree(self.dir, ignore_errors=True)

    def test_a_partition_past_4_gib(self):
        image = os.path.join(self.dir, "far.img")
        start = 4 * GIB + 64 * MIB
        data = png(24, 20, 7)
        mbr_image(image, start + 64 * MIB, start, 32 * MIB, [data])
        before = file_sha256(image)
        opened = self.engine.call("open_source", path=image)
        self.assertIn("result", opened, opened)
        part = next(p for p in opened["result"]["partitions"] if p["start"] == start // 512)
        reply = self.engine.call("deep_scan", path=image, destination=self.out,
                                 partition={"start": part["start"], "size": part["size"]})
        self.assertIn("result", reply, reply)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)
        folder = os.path.join(self.out, "recup_dir.1")
        found = [file_sha256(os.path.join(folder, n)) for n in os.listdir(folder) if n != "report.xml"]
        self.assertEqual(found, [hashlib.sha256(data).hexdigest()])
        self.assertEqual(file_sha256(image), before)


@unittest.skipUnless(shutil.which("mkfs.vfat"), "needs mkfs.vfat")
class FreeSpaceTests(unittest.TestCase):
    """PhotoRec reads a FAT filesystem's free clusters and searches only those."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-freespace-")
        cls.image = os.path.join(cls.dir, "card.img")
        with open(cls.image, "wb") as f:
            f.truncate(32 * MIB)
        subprocess.run(["mkfs.vfat", "-F", "16", "-s", "4", "-n", "CARD", cls.image],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(cls.image, "r+b") as f:
            boot = f.read(512)
            sector, per_cluster, reserved, fats, root_entries = struct.unpack_from("<HBHBH", boot, 11)
            fat_size = struct.unpack_from("<H", boot, 22)[0]
            root = (reserved + fats * fat_size) * sector
            data = root + root_entries * 32
            cluster = per_cluster * sector
            cls.root, cls.data, cls.cluster = root, data, cluster
            # One file in free clusters (as if deleted), one where only used space is:
            # over the root folder, which isn't free space.
            cls.free_file = png(24, 24, 11)
            cls.used_file = png(8, 8, 13)
            f.seek(data + 40 * cluster)
            f.write(cls.free_file)
            f.seek(root)
            f.write(cls.used_file)
        cls.size = os.path.getsize(cls.image)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)

    def tearDown(self):
        self.engine.close()

    def run_scan(self, space, **extra):
        before = file_sha256(self.image)
        reply = self.engine.call("deep_scan", path=self.image, destination=self.out,
                                 partition={"start": 0, "size": self.size}, space=space,
                                 filesystem="other", paranoid=1, **extra)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(file_sha256(self.image), before, "the scan changed the image")
        return finished

    def found(self, space):
        finished = self.run_scan(space)
        folder = os.path.join(self.out, f"recup_dir.{finished['first_folder']}")
        return {file_sha256(os.path.join(folder, n)) for n in os.listdir(folder) if n.endswith(".png")}

    def test_the_map_shows_what_free_space_only_skips(self):
        part = self.size // 4096

        def types(finished):
            return [finished["map_types"][v] if v >= 0 else v for v in finished["map"]]
        free = types(self.run_scan("free", map_cells=4096))
        whole = types(self.run_scan("whole", map_cells=4096))
        # The boot sector, the FATs and the root folder are in use: free space only
        # doesn't search them, so the file over the root folder is found only in whole.
        self.assertEqual(free[0], -2)
        self.assertEqual(free[(self.root + part - 1) // part], -2)
        self.assertEqual(whole[self.root // part], "png")
        self.assertNotIn(-2, whole)
        # The file in free clusters is found either way.
        free_file = (self.data + 40 * self.cluster) // part
        self.assertEqual((free[free_file], whole[free_file]), ("png", "png"))

    def test_free_space_only(self):
        self.assertEqual(self.found("free"), {sha256(self.free_file)})

    def test_whole_partition(self):
        self.assertEqual(self.found("whole"), {sha256(self.free_file), sha256(self.used_file)})


class ResumeTests(unittest.TestCase):
    """A stopped scan carries on from PhotoRec's own notes (photorec.ses): from where it
    stopped, with the block size it had found, in the same folder or another."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-resume-")
        cls.image = os.path.join(cls.dir, "spread.img")
        cls.late = png(30, 30, 21)
        raw_image(cls.image, 4 * GIB, list(SAMPLES.values()))
        with open(cls.image, "r+b") as f:
            f.seek(4 * GIB - 16 * MIB)
            f.write(cls.late)
        cls.every = {sha256(d) for d in list(SAMPLES.values()) + [cls.late]}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)

    def tearDown(self):
        self.engine.close()

    def scan(self, **params):
        settings = {"path": self.image, "destination": self.out, "partition": None,
                    "space": "whole", "filesystem": "other", "paranoid": 1}
        settings.update(params)
        reply = self.engine.call("deep_scan", **settings)
        self.assertIn("result", reply, reply)
        return self.engine.until_finished(reply["result"]["job"], getattr(self, "on_event", None))

    def stop_early(self, **params):
        progress = []

        def stop(event):
            if event["event"] == "job_progress" and not progress:
                progress.append(event)
                self.engine.send("job_stop", job=event["job"])
        self.on_event = stop
        try:
            finished = self.scan(**params)
        finally:
            self.on_event = None
        if finished["result"] == "completed":
            self.skipTest("this computer scanned 4 GiB before the first progress report")
        self.assertEqual(finished["result"], "stopped", finished)
        self.assertTrue(finished["session_saved"])
        return finished

    def test_a_stopped_scan_carries_on_and_finds_the_rest(self):
        first = self.stop_early()
        second = self.scan(resume_from=self.out)
        self.assertEqual(second["result"], "completed", second)
        # Done: PhotoRec's notes go.
        self.assertFalse(second["session_saved"])
        self.assertGreater(second["first_folder"], first["last_folder"])
        found = set(recovered_in(self.out, first).values()) | set(recovered_in(self.out, second).values())
        self.assertEqual(found, self.every)

    def test_a_list_carries_on_numbering_from_where_it_stopped(self):
        self.stop_early(save="list")
        second = self.scan(save="list", resume_from=self.out)
        self.assertEqual(second["result"], "completed", second)
        with open(os.path.join(self.out, "found.jsonl"), encoding="utf-8") as f:
            entries = [json.loads(line) for line in f if line.strip()]
        self.assertEqual([e["id"] for e in entries], list(range(1, len(entries) + 1)))
        contents = set()
        with open(self.image, "rb") as image:
            for entry in entries:
                pieces = []
                for start, length in entry["runs"]:
                    image.seek(start)
                    pieces.append(image.read(length))
                contents.add(sha256(b"".join(pieces)))
        self.assertEqual(contents, self.every)

    def test_carrying_on_in_another_folder(self):
        # The first folder's drive filled up: the rest goes into another folder, and the
        # first folder's notes, out of date now, go.
        first = self.stop_early()
        other = tempfile.mkdtemp(prefix="other-", dir=self.dir)
        second = self.scan(destination=other, resume_from=self.out)
        self.assertEqual(second["result"], "completed", second)
        self.assertFalse(os.path.exists(os.path.join(self.out, "photorec.ses")))
        found = set(recovered_in(self.out, first).values()) | set(recovered_in(other, second).values())
        self.assertEqual(found, self.every)

    def test_only_the_drive_that_was_searched(self):
        self.stop_early()
        other = os.path.join(self.dir, "other.img")
        raw_image(other, 8 * MIB, [png(9, 9, 2)])
        finished = self.scan(path=other, resume_from=self.out)
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("another drive", finished["message"])
        self.assertTrue(os.path.exists(os.path.join(self.out, "photorec.ses")))

    def test_nothing_to_carry_on(self):
        empty = tempfile.mkdtemp(prefix="empty-", dir=self.dir)
        finished = self.scan(destination=empty, resume_from=empty)
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("no stopped search", finished["message"])
        self.assertFalse(os.path.exists(os.path.join(empty, "photorec.ses")))

    def test_a_list_carries_on_in_its_own_folder_only(self):
        reply = self.engine.call("deep_scan", path=self.image, destination=self.out, save="list",
                                 resume_from=self.dir)
        self.assertEqual(reply["error"]["code"], "bad_params", reply)


class ExpertTests(unittest.TestCase):
    """PhotoRec's expert settings: a region marked by hand, the block size and offset,
    custom signatures, leftover data, FAT unformat and ext block groups."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-expert-")
        cls.small = os.path.join(cls.dir, "small.img")
        raw_image(cls.small, 8 * MIB, list(SAMPLES.values()))
        # The same files, each 1 KiB past a 4 KiB boundary.
        cls.shifted = os.path.join(cls.dir, "shifted.img")
        with open(cls.shifted, "wb") as f:
            f.truncate(8 * MIB)
            for i, data in enumerate(SAMPLES.values()):
                f.seek((i + 1) * MIB + 1024)
                f.write(data)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)

    def tearDown(self):
        self.engine.close()

    def run_scan(self, image, **params):
        settings = {"path": image, "destination": self.out, "partition": None,
                    "space": "whole", "filesystem": "other", "paranoid": 1}
        settings.update(params)
        reply = self.engine.call("deep_scan", **settings)
        self.assertIn("result", reply, reply)
        return self.engine.until_finished(reply["result"]["job"])

    def refused(self, **params):
        settings = {"path": self.small, "destination": self.out}
        settings.update(params)
        reply = self.engine.call("deep_scan", **settings)
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        return reply["error"]["message"]

    def formats(self, *extensions):
        listed = self.engine.call("list_formats")["result"]["formats"]
        return [f["index"] for f in listed if f["extension"] in extensions]

    def test_a_region_marked_by_hand(self):
        # Only the third file's mebibyte.
        finished = self.run_scan(self.small, region={"start": 3 * MIB // 512, "size": MIB})
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(set(recovered_in(self.out, finished).values()), {sha256(SAMPLES["scan.bmp"])})

    def test_a_region_must_be_on_the_drive(self):
        finished = self.run_scan(self.small, region={"start": 16 * MIB // 512, "size": MIB})
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("isn't inside the drive", finished["message"])
        self.refused(region={"start": 0, "size": MIB}, partition={"start": 0, "size": MIB})
        self.refused(region={"start": 0, "size": MIB}, space="free")
        self.refused(region={"start": -1, "size": MIB})

    def test_block_size_and_offset(self):
        # PhotoRec looks for a file's start only at the start of a block: with the offset
        # that matches where the files are, it finds them all; without, none.
        right = self.run_scan(self.shifted, blocksize=4096, block_offset=1024)
        self.assertEqual(right["result"], "completed", right)
        self.assertEqual(set(recovered_in(self.out, right).values()), {sha256(d) for d in SAMPLES.values()})
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        wrong = self.run_scan(self.shifted, blocksize=4096, block_offset=0)
        self.assertEqual(wrong["result"], "completed", wrong)
        self.assertEqual(recovered_in(self.out, wrong), {})

    def test_block_size_requests_that_wont_do(self):
        self.refused(blocksize=3000)
        self.refused(blocksize=2 * MIB)
        self.refused(block_offset=512)
        self.refused(blocksize=4096, block_offset=4096)
        # Not a whole number of sectors: refused once the drive's sector size is known.
        finished = self.run_scan(self.small, blocksize=4096, block_offset=100)
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("sectors", finished["message"])

    def test_own_signatures_come_from_the_request_only(self):
        magic = b"SALVORSIG!"
        image = os.path.join(self.dir, "custom.img")
        raw_image(image, 4 * MIB, [magic + bytes(range(256)) * 8, png(12, 12, 4)])
        # A .photorec.sig where PhotoRec would look by itself (the home folder) isn't read.
        home = tempfile.mkdtemp(prefix="home-", dir=self.dir)
        for name in (".photorec.sig", "photorec.sig"):
            with open(os.path.join(home, name), "w", encoding="ascii") as f:
                f.write('decoy 0 "SALVORSIG!"\n')
        self.engine.close()
        self.engine = Engine(env=dict(os.environ, HOME=home, USERPROFILE=home))
        formats = self.formats("custom", "png")
        without = self.run_scan(image, formats=formats)
        self.assertEqual(without["result"], "completed", without)
        self.assertEqual([n for n in recovered_in(self.out, without) if not n.endswith(".png")], [])
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        own = self.run_scan(image, formats=formats, signatures='salvorsig 0 "SALVORSIG!"\n')
        self.assertEqual(own["result"], "completed", own)
        custom = [n for n in recovered_in(self.out, own) if n.endswith(".salvorsig")]
        self.assertEqual(len(custom), 1, recovered_in(self.out, own))
        folder = os.path.join(self.out, f"recup_dir.{own['first_folder']}")
        with open(os.path.join(folder, custom[0]), "rb") as f:
            self.assertEqual(f.read(len(magic)), magic)
        self.assertFalse(os.path.exists(os.path.join(self.out, ".salvor-signatures")))

    def test_leftover_data(self):
        finished = self.run_scan(self.small, formats=self.formats("png"), expert=True, leftover=True)
        self.assertEqual(finished["result"], "completed", finished)
        leftover = os.path.join(self.out, "image_remaining.dd")
        self.assertEqual(finished["leftover"], {"file": "image_remaining.dd", "bytes": os.path.getsize(leftover)})
        with open(leftover, "rb") as f:
            data = f.read()
        # What wasn't recovered is in it; the PNGs, recovered, aren't.
        self.assertIn(SAMPLES["scan.bmp"], data)
        self.assertNotIn(SAMPLES["photo.png"], data)
        self.refused(leftover=True)
        self.refused(leftover=True, expert=True, save="list")

    def test_leftover_data_only_when_asked(self):
        finished = self.run_scan(self.small, formats=self.formats("png"), expert=True)
        self.assertNotIn("leftover", finished)
        self.assertFalse(os.path.exists(os.path.join(self.out, "image_remaining.dd")))

    @unittest.skipUnless(shutil.which("mkfs.vfat"), "needs mkfs.vfat")
    def test_fat_unformat(self):
        image = os.path.join(self.dir, "unformat.img")
        fat_image(image)
        size = os.path.getsize(image)

        def passes(**params):
            self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
            finished = self.run_scan(image, partition={"start": 0, "size": size}, expert=True, **params)
            self.assertEqual(finished["result"], "completed", finished)
            with open(os.path.join(self.out, "photorec.log"), encoding="utf-8", errors="replace") as f:
                return f.read()
        self.assertIn("STATUS_UNFORMAT", passes(unformat=True))
        self.assertNotIn("STATUS_UNFORMAT", passes())
        self.refused(unformat=True)

    @unittest.skipUnless(shutil.which("mkfs.ext4"), "needs mkfs.ext4")
    def test_one_ext_block_group(self):
        image = os.path.join(self.dir, "ext.img")
        with open(image, "wb") as f:
            f.truncate(64 * MIB)
        # 4 KiB blocks, 8192 to a group: group 0 is the first 32 MiB, group 1 the rest.
        subprocess.run(["mkfs.ext4", "-q", "-F", "-b", "4096", "-g", "8192", "-N", "64",
                        "-O", "^has_journal,^resize_inode", image],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        first, second = png(14, 14, 31), png(15, 15, 33)
        with open(image, "r+b") as f:
            f.seek(20 * MIB)
            f.write(first)
            f.seek(48 * MIB)
            f.write(second)
        size = os.path.getsize(image)
        for group, data in ((1, second), (0, first)):
            self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
            finished = self.run_scan(image, partition={"start": 0, "size": size}, ext_group=group)
            self.assertEqual(finished["result"], "completed", finished)
            self.assertEqual(set(recovered_in(self.out, finished).values()), {sha256(data)}, group)
        # Not ext: said so, not searched.
        finished = self.run_scan(self.small, ext_group=0)
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("isn't an ext2", finished["message"])
        self.refused(ext_group=1, ext_inode=1)


@unittest.skipUnless(shutil.which("mkfs.vfat"), "needs mkfs.vfat")
class TrimCheckTests(unittest.TestCase):
    """trim_check reads samples of the free space: blank everywhere is what an SSD that
    has erased deleted files (TRIM) returns."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-trim-")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()

    def tearDown(self):
        self.engine.close()

    def check(self, image):
        reply = self.engine.call("trim_check", path=image, partition={"start": 0, "size": os.path.getsize(image)})
        self.assertIn("result", reply, reply)
        return reply["result"]

    def test_blank_free_space(self):
        image = os.path.join(self.dir, "blank.img")
        fat_image(image)
        before = file_sha256(image)
        result = self.check(image)
        self.assertTrue(result["free_known"])
        self.assertEqual((result["samples"], result["blank"], result["unreadable"]), (64, 64, 0))
        self.assertGreater(result["free"], 30 * MIB)
        self.assertEqual(file_sha256(image), before)

    def test_free_space_that_still_holds_data(self):
        image = os.path.join(self.dir, "old.img")
        data = fat_image(image)
        with open(image, "r+b") as f:
            f.seek(data)
            f.write(os.urandom(os.path.getsize(image) - data))
        result = self.check(image)
        self.assertEqual((result["samples"], result["blank"]), (64, 0))

    def test_no_filesystem_to_tell_free_space_by(self):
        image = os.path.join(self.dir, "raw.img")
        raw_image(image, 8 * MIB, [png(9, 9, 5)])
        self.assertEqual(self.check(image), {"free_known": False})

    def test_bad_requests(self):
        self.assertEqual(self.engine.call("trim_check", path="x")["error"]["code"], "bad_params")
        missing = self.engine.call("trim_check", path=os.path.join(self.dir, "missing.img"),
                                   partition={"start": 0, "size": MIB})
        self.assertEqual(missing["error"]["code"], "open_failed", missing)
        bad_table = self.engine.call("trim_check", path=os.path.join(self.dir, "missing.img"),
                                     partition={"start": 0, "size": MIB}, table="dos")
        self.assertEqual(bad_table["error"]["code"], "bad_params", bad_table)


class TableTypeTests(unittest.TestCase):
    """A table type chosen for the drive (Overview → Change…) is the one a scan and the
    TRIM check read partitions by, so they match the partitions the app listed."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-table-")
        cls.image = os.path.join(cls.dir, "mbr.img")
        cls.data = png(21, 13, 4)
        mbr_image(cls.image, 48 * MIB, 8 * MIB, 32 * MIB, [cls.data])
        cls.partition = {"start": 8 * MIB // 512, "size": 32 * MIB}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        self.engine = Engine()

    def tearDown(self):
        self.engine.close()

    def scan(self, **params):
        reply = self.engine.call("deep_scan", path=self.image, destination=self.out, **params)
        self.assertIn("result", reply, reply)
        return self.engine.until_finished(reply["result"]["job"])

    def test_the_partition_is_found_with_the_detected_type(self):
        finished = self.scan(partition=self.partition, table="intel")
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(list(recovered_in(self.out, finished).values()), [hashlib.sha256(self.data).hexdigest()])

    def test_with_no_table_the_partition_isnt_there(self):
        finished = self.scan(partition=self.partition, table="none")
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("isn't on the drive", finished["message"])
        reply = self.engine.call("trim_check", path=self.image, partition=self.partition, table="none")
        self.assertEqual(reply["error"]["code"], "open_failed", reply)
        # The whole drive, which is what None makes of it, still scans.
        whole = self.scan(partition={"start": 0, "size": 48 * MIB}, table="none")
        self.assertEqual(whole["result"], "completed", whole)


class LogTests(unittest.TestCase):
    """PhotoRec's log beside what a scan saves (Settings → Logging): added to, as
    TestDisk's Append (the default), started again (Create) or not kept (No Log), under
    the name chosen (/logname), never anywhere but the destination."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-log-")
        cls.small = os.path.join(cls.dir, "small.img")
        raw_image(cls.small, 8 * MIB, [png(11, 7, 2)])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)

    def tearDown(self):
        self.engine.close()

    def scan(self, **params):
        reply = self.engine.call("deep_scan", path=self.small, destination=self.out, **params)
        self.assertIn("result", reply, reply)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)

    def log(self, name="photorec.log"):
        with open(os.path.join(self.out, name), encoding="utf-8", errors="replace") as f:
            return f.read()

    def test_append_create_or_none(self):
        self.scan()
        first = self.log()
        self.assertTrue(first)
        self.scan(log="append")
        twice = self.log()
        self.assertTrue(twice.startswith(first) and len(twice) > len(first))
        self.scan(log="create")
        self.assertLess(len(self.log()), len(twice))
        self.out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        self.scan(log="none")
        self.assertEqual([n for n in os.listdir(self.out) if n.endswith(".log")], [])

    def test_lines_say_photorec_wrote_them(self):
        # The app keeps only TestDisk's lines in testdisk.log; PhotoRec's are in photorec.log.
        self.scan()
        logs = [e for e in self.engine.events if e.get("event") == "log"]
        self.assertTrue(logs)
        self.assertEqual({e["tool"] for e in logs}, {"photorec"})

    def test_a_name_of_its_own(self):
        self.scan(log_name="card 2026-12-13.log")
        self.assertTrue(self.log("card 2026-12-13.log"))
        self.assertFalse(os.path.exists(os.path.join(self.out, "photorec.log")))

    def test_bad_settings_are_refused(self):
        for params in ({"log": "keep"}, {"log": True}, {"log_name": "notes.txt"}, {"log_name": ".log"},
                       {"log_name": "../up.log"}, {"log_name": "a/b.log"}, {"log_name": "a\\b.log"},
                       {"log_name": "c:x.log"}, {"log_name": 5}, {"log_name": "x" * 100 + ".log"}):
            with self.subTest(params=params):
                reply = self.engine.call("deep_scan", path=self.small, destination=self.out, **params)
                self.assertEqual(reply["error"]["code"], "bad_params", reply)


class EwfDeepScanTests(unittest.TestCase):
    """DeepScanTests' small image as an EnCase image in 2 MiB segments, scanned through
    libewf: the same files, saved as found or listed first and saved from the list."""

    @classmethod
    def setUpClass(cls):
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from test_files import make_e01, skip_unless_e01
        cls.dir = tempfile.mkdtemp(prefix="salvor-deepscan-e01-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()
        try:
            skip_unless_e01(cls.engine)
        except BaseException:
            cls.engine.close()
            shutil.rmtree(cls.dir, ignore_errors=True)
            raise
        raw = os.path.join(cls.dir, "small.img")
        raw_image(raw, 8 * MIB, list(SAMPLES.values()))
        cls.image = make_e01(raw, os.path.join(cls.dir, "small"), compression="deflate:none")
        os.remove(raw)
        cls.segments = sorted(n for n in os.listdir(cls.dir) if n.startswith("small.E"))
        cls.before = {n: file_sha256(os.path.join(cls.dir, n)) for n in cls.segments}

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir, ignore_errors=True)

    def tearDown(self):
        self.assertEqual({n: file_sha256(os.path.join(self.dir, n)) for n in self.segments}, self.before,
                         "the scan changed the E01")

    def scan(self, out, **params):
        reply = self.engine.call("deep_scan", path=self.image, destination=out, partition=None,
                                 space="whole", filesystem="other", paranoid=1, **params)
        self.assertIn("result", reply, reply)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)
        return finished

    def test_every_file_saved_as_found(self):
        self.assertGreater(len(self.segments), 2, self.segments)
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        finished = self.scan(out)
        self.assertEqual(sorted(recovered_in(out, finished).values()), sorted(sha256(d) for d in SAMPLES.values()))
        self.assertEqual(finished["types"], {"png": 2, "bmp": 1, "zip": 1, "wav": 1})

    def test_listed_then_saved_from_the_list(self):
        search = tempfile.mkdtemp(prefix="search-", dir=self.dir)
        finished = self.scan(search, save="list")
        self.assertEqual(finished["files"], len(SAMPLES))
        with open(os.path.join(search, "found.jsonl"), encoding="utf-8") as f:
            entries = [json.loads(line) for line in f if line.strip()]
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        reply = self.engine.call("recover_found", path=self.image, catalogue=os.path.join(search, "found.jsonl"),
                                 destination=target, files=[{"id": e["id"]} for e in entries])
        self.assertIn("result", reply, reply)
        done = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual((done["result"], done["failed"]), ("completed", []), done)
        self.assertEqual(sorted(file_sha256(os.path.join(target, n)) for n in os.listdir(target)),
                         sorted(sha256(d) for d in SAMPLES.values()))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_deepscan.py path/to/salvor-engine")
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
