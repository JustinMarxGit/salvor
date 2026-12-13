#!/usr/bin/env python3
"""Deep scan through a real salvor-engine (docs/protocol.md, "Deep scan").

    python3 -I tests/engine/test_deepscan.py path/to/salvor-engine

The images are made here, in Python, so these tests run on Windows too: files of
formats whose length PhotoRec reads from the file itself (PNG, BMP, ZIP, WAV), placed
at sector boundaries in an image with no partition table. Recovered files must match
the originals byte for byte, and the image must be unchanged. The FAT test, which
checks "free space only", needs mkfs.vfat and is skipped without it.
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


class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.next_id = 1
        self.events = []
        self.call("hello", protocol=1)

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


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_deepscan.py path/to/salvor-engine")
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
