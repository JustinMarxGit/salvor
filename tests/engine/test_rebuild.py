#!/usr/bin/env python3
"""Rebuild fragmented files (deep_scan's rebuild, docs/research/rebuild-fragmented-files.md):
videos, photos, documents, PDFs, pictures and sound in pieces, put back together after
PhotoRec's pass.

    python3 -I tests/engine/test_rebuild.py path/to/salvor-engine

The Matroska files are made here, byte by byte, as ffmpeg's muxer writes them (a CRC-32
at the start of every Cluster, unless a test leaves it out): PCM audio, so ffmpeg can
decode what comes back. Each file is cut into pieces at block boundaries, and the pieces
are written to an image in a shuffled order with other data between them, as a
filesystem leaves a large file that was written while the disk was nearly full. What
comes back must be the original's Clusters byte for byte, under its own header made fit
for them. The test with a FAT filesystem needs mkfs.vfat, and the decoding checks need
ffmpeg; each is skipped without it.
"""
import calendar
import gzip
import io
import json
import lzma
import os
import random
import shutil
import sqlite3
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
import zipfile
import zlib

ENGINE = None
MIB = 1024 * 1024
BLOCK = 4096


# ---- Matroska, as ffmpeg writes it ----------------------------------------------------------

def vint(n, length=None):
    if length is None:
        length = 1
        while n >= (1 << (7 * length)) - 1:
            length += 1
    return ((1 << (7 * length)) | n).to_bytes(length, "big")


def element(eid, payload):
    return eid + vint(len(payload)) + payload


def uint(v, length=None):
    return v.to_bytes(length or max(1, (v.bit_length() + 7) // 8), "big")


class Video:
    """A Matroska file: seconds of PCM noise (from seed), a Cluster a second of 20 blocks."""

    def __init__(self, seed, seconds=60, crc=True, rate=48000):
        rnd = random.Random(seed)
        ebml = element(b"\x1a\x45\xdf\xa3",
                       element(b"\x42\x86", uint(1)) + element(b"\x42\xf7", uint(1)) +
                       element(b"\x42\xf2", uint(4)) + element(b"\x42\xf3", uint(8)) +
                       element(b"\x42\x82", b"matroska") + element(b"\x42\x87", uint(4)) +
                       element(b"\x42\x85", uint(2)))
        self.duration = seconds * 1000.0
        info = element(b"\x15\x49\xa9\x66",
                       element(b"\x2a\xd7\xb1", uint(1000000)) + element(b"\x4d\x80", b"salvor-test") +
                       element(b"\x57\x41", b"salvor-test") + element(b"\x44\x89", struct.pack(">d", self.duration)) +
                       element(b"\x44\x61", struct.pack(">q", (seed * 86400 + 3600) * 10 ** 9)))
        audio = element(b"\xe1", element(b"\xb5", struct.pack(">d", float(rate))) + element(b"\x9f", uint(1)) +
                        element(b"\x62\x64", uint(16)))
        tracks = element(b"\x16\x54\xae\x6b", element(
            b"\xae", element(b"\xd7", uint(1)) + element(b"\x73\xc5", uint(1000 + seed, 8)) +
            element(b"\x83", uint(2)) + element(b"\x86", b"A_PCM/INT/LIT") + audio))
        clusters = []
        samples = rate // 20
        for second in range(seconds):
            body = element(b"\xe7", uint(second * 1000))
            for b in range(20):
                body += element(b"\xa3", b"\x81" + struct.pack(">h", b * 50) + b"\x80" + rnd.randbytes(samples * 2))
            if crc:
                body = element(b"\xbf", struct.pack("<I", zlib.crc32(body))) + body
            clusters.append(element(b"\x1f\x43\xb6\x75", body))
        # A SeekHead pointing at Info, Tracks and Cues, as ffmpeg writes one; offsets are
        # from the start of the Segment's contents, 8 bytes each so its size is fixed.
        def seekhead(positions):
            return element(b"\x11\x4d\x9b\x74", b"".join(
                element(b"\x4d\xbb", element(b"\x53\xab", eid) + element(b"\x53\xac", uint(pos, 8)))
                for eid, pos in positions))
        head_len = len(seekhead([(b"\x15\x49\xa9\x66", 0), (b"\x16\x54\xae\x6b", 0), (b"\x1c\x53\xbb\x6b", 0)]))
        info_at = head_len
        tracks_at = info_at + len(info)
        clusters_at = tracks_at + len(tracks)
        cues = b""
        at = clusters_at
        for second, cluster in enumerate(clusters):
            cues += element(b"\xbb", element(b"\xb3", uint(second * 1000)) +
                            element(b"\xb7", element(b"\xf7", uint(1)) + element(b"\xf1", uint(at, 8))))
            at += len(cluster)
        cues = element(b"\x1c\x53\xbb\x6b", cues)
        contents = (seekhead([(b"\x15\x49\xa9\x66", info_at), (b"\x16\x54\xae\x6b", tracks_at),
                              (b"\x1c\x53\xbb\x6b", at)]) + info + tracks + b"".join(clusters) + cues)
        segment = b"\x18\x53\x80\x67" + vint(len(contents), 8) + contents
        self.data = ebml + segment
        self.first_cluster = len(ebml) + 12 + clusters_at
        self.clusters_end = self.first_cluster + sum(len(c) for c in clusters)
        # Where each Cluster starts in the file.
        self.cluster_starts = []
        at = self.first_cluster
        for cluster in clusters:
            self.cluster_starts.append(at)
            at += len(cluster)

    def body(self):
        """What a rebuilt copy must hold after its header: every Cluster, none of the index."""
        return self.data[self.first_cluster:self.clusters_end]

    def cluster_at(self, offset):
        """The start and end of the Cluster holding the file's byte at offset."""
        for i, start in enumerate(self.cluster_starts):
            end = self.cluster_starts[i + 1] if i + 1 < len(self.cluster_starts) else self.clusters_end
            if start <= offset < end:
                return start, end
        return None


def cut(data, seed, smallest=64, largest=160):
    """data in pieces of smallest to largest blocks: (offset in the file, bytes)."""
    rnd = random.Random(seed)
    pieces = []
    at = 0
    while at < len(data):
        n = rnd.randint(smallest, largest) * BLOCK
        pieces.append((at, data[at:at + n]))
        at += n
    return pieces


def scatter(image, pieces, seed, start=MIB, base=0):
    """Writes the pieces to the image at block boundaries (counted from base), shuffled,
    with other data between them. Returns where each piece went, in the file's order."""
    rnd = random.Random(seed)
    order = list(range(len(pieces)))
    rnd.shuffle(order)
    where = [0] * len(pieces)
    at = start
    with open(image, "r+b") as f:
        for i in order:
            gap = rnd.randint(1, 8) * BLOCK
            f.seek(at)
            f.write(rnd.randbytes(gap))
            at += gap
            at += (base - at) % BLOCK
            where[i] = at
            f.seek(at)
            f.write(pieces[i][1])
            at += len(pieces[i][1])
    return where


def blank_image(path, size):
    with open(path, "wb") as f:
        f.truncate(size)


def decodes(path):
    """ffmpeg's errors while decoding the whole file ("" when there are none)."""
    run = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-f", "null", "-"],
                         stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=120)
    return run.stderr.decode(errors="replace") + ("" if run.returncode == 0 else f"exit {run.returncode}")


def duration(path):
    run = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=60)
    return float(run.stdout.decode().strip())


class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.next_id = 1
        self.events = []
        self.hello = self.call("hello", protocol=1).get("result", {})

    def call(self, method, **params):
        request = {"id": self.next_id, "method": method, "params": params}
        self.next_id += 1
        self.proc.stdin.write(json.dumps(request).encode() + b"\n")
        self.proc.stdin.flush()
        while True:
            line = self.proc.stdout.readline()
            if not line:
                raise EOFError("the engine closed its output")
            message = json.loads(line)
            if "event" in message:
                self.events.append(message)
            elif message.get("id") == request["id"]:
                return message

    def until_finished(self, job, timeout=300):
        deadline = time.monotonic() + timeout
        for event in self.events:
            if event.get("job") == job and event["event"] == "job_finished":
                return event
        while time.monotonic() < deadline:
            line = self.proc.stdout.readline()
            if not line:
                raise EOFError("the engine closed its output")
            message = json.loads(line)
            if "event" not in message:
                continue
            self.events.append(message)
            if message.get("job") == job and message["event"] == "job_finished":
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


class RebuildTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-rebuild-")
        cls.video = Video(1)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.out = tempfile.mkdtemp(prefix="search-", dir=self.dir)
        self.image = os.path.join(self.out + ".img")

    def tearDown(self):
        self.engine.close()

    def image_with(self, video, seed=7):
        blank_image(self.image, 32 * MIB)
        pieces = cut(video.data, seed)
        where = scatter(self.image, pieces, seed)
        return pieces, where

    def scan(self, **params):
        settings = {"path": self.image, "destination": self.out, "partition": None, "space": "whole",
                    "filesystem": "other", "save": "list", "rebuild": True, "blocksize": BLOCK, "expert": True}
        settings.update(params)
        reply = self.engine.call("deep_scan", **settings)
        self.assertIn("result", reply, reply)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)
        return finished

    def rebuilt(self):
        with open(os.path.join(self.out, "found.jsonl"), encoding="utf-8") as f:
            return [e for e in (json.loads(line) for line in f if line.strip()) if "rebuilt" in e]

    def save(self, entries):
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        reply = self.engine.call("recover_found", path=self.image, catalogue=os.path.join(self.out, "found.jsonl"),
                                 destination=target, files=[{"id": e["id"]} for e in entries])
        self.assertIn("result", reply, reply)
        done = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(done["result"], "completed", done)
        self.assertEqual(done["failed"], [])
        saved = {}
        for item in done["saved"]:
            with open(os.path.join(target, item["name"]), "rb") as f:
                saved[item["id"]] = (os.path.join(target, item["name"]), f.read())
        return saved

    def assert_whole(self, video, data, path):
        """data is the video rebuilt: its own header, made fit, then every Cluster."""
        body = video.body()
        self.assertEqual(data[len(data) - len(body):], body, "the Clusters aren't the original's")
        head = data[:len(data) - len(body)]
        self.assertEqual(len(head), video.first_cluster)
        self.assertEqual(head[:4], b"\x1a\x45\xdf\xa3")
        # The Segment's size unknown; its index blanked; its length what the file now has.
        segment = head.index(b"\x18\x53\x80\x67")
        self.assertEqual(head[segment + 4:segment + 12], b"\x01" + b"\xff" * 7)
        self.assertEqual(head[segment + 12], 0xEC, "the SeekHead isn't blanked")
        self.assertIn(b"\x44\x89\x88" + struct.pack(">d", 59950.0), head)
        if shutil.which("ffmpeg") and shutil.which("ffprobe"):
            self.assertEqual(decodes(path), "")
            self.assertAlmostEqual(duration(path), 60.0, delta=0.1)

    def test_pieces_are_joined_back_into_the_video(self):
        before = None
        pieces, where = self.image_with(self.video)
        with open(self.image, "rb") as f:
            before = f.read()
        finished = self.scan()
        with open(self.image, "rb") as f:
            self.assertEqual(f.read(), before, "the scan changed the image")
        entries = self.rebuilt()
        self.assertEqual(len(entries), 1, entries)
        entry = entries[0]
        info = entry["rebuilt"]
        # Every cut fell inside a Cluster, and each join is proven by its CRC-32.
        self.assertEqual(info["proven"], len(pieces) - 1)
        self.assertEqual(info["likely"], 0)
        self.assertEqual(info["pieces"], len(pieces))
        self.assertEqual(info["header"], "own")
        self.assertAlmostEqual(info["start"], 0)
        self.assertAlmostEqual(info["end"], 59.95)
        self.assertAlmostEqual(info["duration"], 60.0)
        self.assertEqual(entry["ext"], "mkv")
        self.assertEqual(entry["name"], f"r{where[0] // 512}.mkv")
        self.assertEqual(entry["head"], f"rebuilt/{entry['id']}.head")
        self.assertEqual(entry["size"], self.video.clusters_end)
        self.assertEqual(entry["time"], 978307200 + 86400 + 3600)
        self.assertEqual(finished["rebuilt"]["videos"]["files"], 1)
        self.assertEqual(finished["rebuilt"]["videos"]["proven"], len(pieces) - 1)
        self.assertEqual(finished["rebuilt"]["videos"]["unjoined"], 0)
        # The rebuild said how far it had got as it read and joined.
        phases = {e.get("phase") for e in self.engine.events if e.get("event") == "job_progress"}
        self.assertTrue({"rebuild", "joining"} <= phases, phases)
        path, data = self.save(entries)[entry["id"]]
        self.assert_whole(self.video, data, path)

    def test_without_crc_joins_are_only_likely(self):
        video = Video(3, crc=False)
        pieces, _ = self.image_with(video, seed=11)
        self.scan()
        entries = self.rebuilt()
        self.assertEqual(len(entries), 1, entries)
        self.assertEqual(entries[0]["rebuilt"]["proven"], 0)
        self.assertEqual(entries[0]["rebuilt"]["likely"], len(pieces) - 1)
        path, data = self.save(entries)[entries[0]["id"]]
        # Without a checksum, where a cut inside a frame's data was made can't be told,
        # so a few blocks of one frame at a join may come from the wrong place. Nothing
        # else may differ: every Cluster is where it was, and the right length.
        body = video.body()
        got = data[len(data) - len(body):]
        self.assertEqual(len(data) - len(body), video.first_cluster)
        wrong = [i for i in range(0, len(body), BLOCK // 4) if got[i:i + BLOCK // 4] != body[i:i + BLOCK // 4]]
        cuts = [off - video.first_cluster for off, _ in pieces[1:]]
        for i in wrong:
            self.assertTrue(any(abs(i - c) <= 3 * BLOCK for c in cuts), f"{i} is far from every join")
        for start in video.cluster_starts:
            self.assertEqual(got[start - video.first_cluster:start - video.first_cluster + 4], b"\x1f\x43\xb6\x75")
        if shutil.which("ffmpeg"):
            self.assertEqual(decodes(path), "")

    def test_a_changed_byte_across_a_join_is_refused(self):
        pieces, where = self.image_with(self.video)
        # A piece that starts with the rest of a Cluster cut in two, a long way from both ends.
        for i in range(2, len(pieces) - 2):
            start, end = self.video.cluster_at(pieces[i][0])
            if start < pieces[i][0] and end - pieces[i][0] > 1000:
                break
        else:
            self.fail("no piece starts inside a Cluster")
        with open(self.image, "r+b") as f:
            f.seek(where[i] + 500)
            byte = f.read(1)
            f.seek(where[i] + 500)
            f.write(bytes([byte[0] ^ 0x01]))
        finished = self.scan()
        entries = sorted(self.rebuilt(), key=lambda e: e["rebuilt"]["start"])
        self.assertEqual(finished["rebuilt"]["videos"]["proven"], len(pieces) - 2)
        self.assertEqual(finished["rebuilt"]["videos"]["unjoined"], 1)
        # The video comes back in two parts, each of them a true part of the original:
        # up to the changed Cluster, and from the first whole Cluster after it.
        self.assertEqual(len(entries), 2, entries)
        self.assertEqual([e["rebuilt"]["header"] for e in entries], ["own", "borrowed"])
        saved = self.save(entries)
        first = saved[entries[0]["id"]][1]
        second = saved[entries[1]["id"]][1]
        body = self.video.body()
        self.assertEqual(first[len(first) - (start - self.video.first_cluster):],
                         body[:start - self.video.first_cluster])
        self.assertEqual(second[len(second) - (self.video.clusters_end - end):],
                         body[end - self.video.first_cluster:])

    def test_a_copy_of_a_reference_file_is_dropped(self):
        self.image_with(self.video)
        reference = os.path.join(self.dir, "still there.mkv")
        with open(reference, "wb") as f:
            f.write(self.video.data)
        finished = self.scan(references=[reference])
        self.assertEqual(self.rebuilt(), [])
        self.assertEqual(finished["rebuilt"]["videos"]["copies"], 1)

    def test_a_header_is_borrowed_when_its_own_is_gone(self):
        pieces, where = self.image_with(self.video)
        # The first piece, with the header, is overwritten.
        with open(self.image, "r+b") as f:
            f.seek(where[0])
            f.write(random.Random(5).randbytes(len(pieces[0][1])))
        finished = self.scan()
        self.assertEqual(self.rebuilt(), [])
        self.assertEqual(finished["rebuilt"]["videos"]["headerless"], 1)
        # Another recording from the same app lends its header.
        other = os.path.join(self.dir, "another recording.mkv")
        with open(other, "wb") as f:
            f.write(Video(2, seconds=5).data)
        os.remove(os.path.join(self.out, "found.jsonl"))
        self.scan(references=[other])
        entries = self.rebuilt()
        self.assertEqual(len(entries), 1, entries)
        self.assertEqual(entries[0]["rebuilt"]["header"], "borrowed")
        self.assertEqual(entries[0]["rebuilt"]["proven"], len(pieces) - 2)
        path, data = self.save(entries)[entries[0]["id"]]
        first = min(s for s in self.video.cluster_starts if s >= pieces[1][0])
        tail = self.video.data[first:self.video.clusters_end]
        self.assertEqual(data[len(data) - len(tail):], tail)
        if shutil.which("ffmpeg"):
            self.assertEqual(decodes(path), "")

    def test_settings_it_needs(self):
        blank_image(self.image, MIB)
        for params, why in (({"save": "everything"}, "list"), ({"references": "x.mkv"}, "references"),
                            ({"references": [os.path.join(self.dir, "not there.mkv")]}, "reference")):
            with self.subTest(params=params):
                settings = {"path": self.image, "destination": self.out, "save": "list", "rebuild": True}
                settings.update(params)
                reply = self.engine.call("deep_scan", **settings)
                self.assertEqual(reply["error"]["code"], "bad_params", reply)
                self.assertIn(why, reply["error"]["message"])


# ---- Photos ----------------------------------------------------------------------------------

PHOTOS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "photos")


def photo(name):
    with open(os.path.join(PHOTOS, name), "rb") as f:
        return f.read()


def with_exif_date(data, when):
    """data with an Exif block after its SOI that says it was taken at when
    ("YYYY:MM:DD HH:MM:SS"), as a camera writes one."""
    text = when.encode() + b"\0"
    # A TIFF header and one IFD with DateTime (0x0132), the text after it.
    ifd = struct.pack("<H", 1) + struct.pack("<HHII", 0x0132, 2, len(text), 8 + 2 + 12 + 4) + struct.pack("<I", 0)
    tiff = b"II*\0" + struct.pack("<I", 8) + ifd + text
    app1 = b"Exif\0\0" + tiff
    return data[:2] + b"\xff\xe1" + struct.pack(">H", len(app1) + 2) + app1 + data[2:]


class SearchCase(unittest.TestCase):
    """A search of an image laid out with files in pieces, listed, then saved."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-pieces-")
        engine = Engine()
        try:
            formats = engine.call("list_formats")["result"]["formats"]
        finally:
            engine.close()
        cls.index = {f["extension"]: f["index"] for f in formats}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        self.new_search()

    def new_search(self):
        self.out = tempfile.mkdtemp(prefix="search-", dir=self.dir)
        self.image = os.path.join(self.out + ".img")

    def tearDown(self):
        self.engine.close()

    def lay_out(self, files, seed, gap=True, lost=(), blocks=(1, 2, 3), noise=True, block=None):
        """Each file cut into pieces of a number of blocks (of BLOCK bytes, or block) from
        blocks, the pieces of all of them shuffled over an image of other data (random
        bytes, or zeros without noise); with gap, other data between every two pieces.
        The pieces numbered in lost (file, piece) aren't written. Returns, for each file,
        where its pieces are and how long: [(offset, length), ...]."""
        block = block or BLOCK
        rnd = random.Random(seed)
        pieces = []
        for p, data in enumerate(files):
            at = 0
            k = 0
            while at < len(data):
                n = rnd.choice(blocks) * block
                pieces.append((p, k, data[at:at + n]))
                at += n
                k += 1
        rnd.shuffle(pieces)
        blank_image(self.image, 16 * MIB)
        where = [dict() for _ in files]
        at = MIB
        with open(self.image, "r+b") as f:
            f.seek(0)
            other = rnd.randbytes(16 * MIB)
            if noise:
                f.write(other)
            for p, k, chunk in pieces:
                if gap:
                    at += rnd.randint(1, 4) * block
                where[p][k] = (at, len(chunk))
                if (p, k) not in lost:
                    f.seek(at)
                    f.write(chunk)
                at += (len(chunk) + block - 1) // block * block
        return [[w[k] for k in sorted(w)] for w in where]

    def scan(self, formats=("jpg",), blocksize=BLOCK, **options):
        if blocksize is not None:
            options.update(blocksize=blocksize, expert=True)
        reply = self.engine.call("deep_scan", path=self.image, destination=self.out, partition=None, space="whole",
                                 filesystem="other", save="list", rebuild=True,
                                 formats=[self.index[e] for e in formats], **options)
        self.assertIn("result", reply, reply)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)
        return finished

    def listed(self):
        with open(os.path.join(self.out, "found.jsonl"), encoding="utf-8") as f:
            return [json.loads(line) for line in f if line.strip()]

    def save(self, entries):
        target = tempfile.mkdtemp(prefix="saved-", dir=self.dir)
        reply = self.engine.call("recover_found", path=self.image, catalogue=os.path.join(self.out, "found.jsonl"),
                                 destination=target, files=[{"id": e["id"]} for e in entries])
        self.assertIn("result", reply, reply)
        done = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(done["result"], "completed", done)
        saved = {}
        for item in done["saved"]:
            with open(os.path.join(target, item["name"]), "rb") as f:
                saved[item["id"]] = f.read()
        return saved


class PhotoTests(SearchCase):
    """JPEG photos in pieces (rebuild_jpeg.c): each piece follows where the rows of the
    picture meet the rows above them as smoothly as its own rows do, and clearly better
    than any other piece. The photos are KDE's avatar photos (CC0), at quality 85; the
    parrot has a restart marker after every MCU."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.photos = {name: photo(name) for name in ("cat.jpg", "dog.jpg", "owl.jpg", "parrot.jpg")}

    def test_photos_in_pieces_are_joined_back(self):
        names = sorted(self.photos)
        # PhotoRec drops a photo that fails its checks, unless it is to keep those too.
        for gap, keep in ((True, False), (False, False), (True, True)):
            with self.subTest(gap=gap, keep_corrupted=keep):
                self.new_search()
                where = self.lay_out([self.photos[n] for n in names], seed=3, gap=gap)
                finished = self.scan(keep_corrupted=keep)
                entries = self.listed()
                rebuilt = {e["runs"][0][0]: e for e in entries if "rebuilt" in e}
                self.assertEqual(len(rebuilt), len(names), rebuilt)
                saved = self.save(list(rebuilt.values()))
                for name, pieces in zip(names, where):
                    self.assertEqual([r for r in rebuilt[pieces[0][0]]["runs"]], [list(p) for p in pieces])
                    entry = rebuilt[pieces[0][0]]
                    self.assertEqual(saved[entry["id"]], self.photos[name], name)
                    self.assertEqual(entry["ext"], "jpg")
                    self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.jpg")
                    self.assertNotIn("head", entry)
                    self.assertEqual(entry["rebuilt"]["pieces"], len(pieces))
                    self.assertEqual(entry["rebuilt"]["likely"], len(pieces) - 1)
                    self.assertEqual(entry["rebuilt"]["proven"], 0)
                    self.assertEqual(entry["rebuilt"]["picture"], 1)
                    # Where PhotoRec listed the first piece (and whatever followed it,
                    # when that passed its checks), the rebuilt photo takes its place.
                    listed = [e for e in entries if "rebuilt" not in e and e["runs"][0][0] == pieces[0][0]]
                    if listed:
                        self.assertEqual(entry.get("replaces"), listed[0]["id"], entry)
                    else:
                        self.assertNotIn("replaces", entry)
                photos = finished["rebuilt"]["photos"]
                self.assertEqual(photos["files"], len(names))
                self.assertEqual(photos["joins"], sum(len(p) - 1 for p in where))
                self.assertNotIn("videos", finished["rebuilt"])
                # Each photo once: the files counted aren't the ones replaced.
                replaced = sum(1 for e in rebuilt.values() if "replaces" in e)
                self.assertEqual(replaced, len(names) if keep else 0)
                self.assertEqual(finished["files"], len(entries) - replaced)

    def test_with_no_block_size_photorecs_guess_is_used(self):
        # A raw image has no filesystem to give the block size, and a sector is too
        # little of a photo to judge by: photos go by the blocks PhotoRec found its files
        # in (here every start is on a 4 KiB block).
        names = sorted(self.photos)
        where = self.lay_out([self.photos[n] for n in names], seed=3)
        finished = self.scan(blocksize=None)
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(names), rebuilt)
        saved = self.save(list(rebuilt.values()))
        for name, pieces in zip(names, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["runs"], [list(p) for p in pieces], name)
            self.assertEqual(saved[entry["id"]], self.photos[name], name)
        self.assertEqual(finished["rebuilt"]["photos"]["joins"], sum(len(p) - 1 for p in where))

    def test_a_lost_piece_leaves_the_photo_in_part(self):
        cat = self.photos["cat.jpg"]
        # The cat's third piece is overwritten: what comes back is its first two, and
        # nothing after them, though the rest of its pieces are there.
        where = self.lay_out([cat], seed=8, lost={(0, 2)})
        self.assertGreater(len(where[0]), 3)
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertGreater(info["picture"], 0)
        self.assertLess(info["picture"], 1)
        self.assertEqual(info["pieces"], 2)
        self.assertEqual(rebuilt[0]["runs"], [list(p) for p in where[0][:2]])
        self.assertEqual(self.save(rebuilt)[rebuilt[0]["id"]], cat[:where[0][0][1] + where[0][1][1]])
        self.assertEqual(finished["rebuilt"]["photos"]["partial"], 1)

    def test_the_date_it_was_taken(self):
        dog = with_exif_date(self.photos["dog.jpg"], "2021:06:07 08:09:10")
        where = self.lay_out([dog], seed=4)
        self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        self.assertEqual(rebuilt[0]["runs"][0][0], where[0][0][0])
        self.assertEqual(rebuilt[0]["time"], int(time.mktime((2021, 6, 7, 8, 9, 10, 0, 0, -1))))
        self.assertEqual(self.save(rebuilt)[rebuilt[0]["id"]], dog)

    def test_a_photo_in_one_piece_is_photorecs(self):
        owl = self.photos["owl.jpg"]
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(2).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(owl)
        finished = self.scan()
        entries = self.listed()
        self.assertEqual([e for e in entries if "rebuilt" in e], [])
        self.assertEqual(finished["rebuilt"]["photos"]["files"], 0)
        self.assertEqual(self.save(entries)[entries[0]["id"]], owl)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.photos["cat.jpg"]], seed=6)
        finished = self.scan(formats=("mkv",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertIn("videos", finished["rebuilt"])
        self.assertNotIn("photos", finished["rebuilt"])


# ---- ZIP-based documents, as office suites and Java's jar write them --------------------------

class Unseekable(io.RawIOBase):
    """Somewhere zipfile can't go back in: each entry's CRC-32 and sizes come after its
    data, in a data descriptor, as a jar or a zip written to a pipe has them."""

    def __init__(self):
        self.data = bytearray()

    def writable(self):
        return True

    def write(self, b):
        self.data += b
        return len(b)


def words(rnd):
    return ["".join(rnd.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(rnd.randint(2, 9))) for _ in range(400)]


def xml_part(rnd, size, vocabulary):
    """An XML part as a word processor writes one: a declaration, then paragraphs."""
    parts = ['<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\r\n'
             '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>']
    length = len(parts[0])
    while length < size:
        text = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(4, 40)))
        p = (f'<w:p w:rsidR="{rnd.randrange(1 << 32):08X}"><w:pPr><w:jc w:val="both"/></w:pPr>'
             f'<w:r><w:t xml:space="preserve">{text}</w:t></w:r></w:p>')
        parts.append(p)
        length += len(p)
    parts.append("</w:body></w:document>")
    return "".join(parts).encode()


def document(kind, seed, size=150000, pictures=()):
    """A docx, odt or jar made with zipfile: the bytes and its entries' names."""
    rnd = random.Random(seed)
    vocabulary = words(rnd)
    sink = Unseekable() if kind == "jar" else io.BytesIO()
    with zipfile.ZipFile(sink, "w", zipfile.ZIP_DEFLATED) as z:
        def add(name, data, stored=False):
            info = zipfile.ZipInfo(name, date_time=(2024, 3, 1 + seed % 28, 10, 20, 30))
            info.compress_type = zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED
            z.writestr(info, data)
        if kind == "docx":
            add("[Content_Types].xml", xml_part(rnd, 1200, vocabulary))
            add("_rels/.rels", xml_part(rnd, 500, vocabulary))
            add("word/document.xml", xml_part(rnd, size, vocabulary))
            for k, picture in enumerate(pictures):
                add(f"word/media/image{k + 1}.jpeg", picture)
            add("word/styles.xml", xml_part(rnd, size // 6, vocabulary))
            add("docProps/core.xml", xml_part(rnd, 800, vocabulary))
        elif kind == "odt":
            add("mimetype", b"application/vnd.oasis.opendocument.text", stored=True)
            add("content.xml", xml_part(rnd, size, vocabulary))
            for k, picture in enumerate(pictures):
                add(f"Pictures/{k}.jpg", picture, stored=True)
            add("styles.xml", xml_part(rnd, size // 6, vocabulary))
            add("META-INF/manifest.xml", xml_part(rnd, 1000, vocabulary))
        else:
            add("META-INF/MANIFEST.MF", b"Manifest-Version: 1.0\r\nCreated-By: 17 (Salvor tests)\r\n\r\n")
            for k in range(30):
                add(f"org/example/C{k}.xml", xml_part(rnd, rnd.randint(2000, 12000), vocabulary))
    data = bytes(sink.data) if kind == "jar" else sink.getvalue()
    return data


def runs(pieces):
    """Pieces as runs on the disk: two that lie one after the other are one."""
    out = []
    for at, length in pieces:
        if out and out[-1][0] + out[-1][1] == at:
            out[-1][1] += length
        else:
            out.append([at, length])
    return out


def entries_of(data):
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        return {i.filename: z.read(i) for i in z.infolist()}


class DocumentTests(SearchCase):
    """ZIP-based documents in pieces (rebuild_zip.c): each entry's data unpacked to its
    CRC-32, the table of contents at the end saying what each entry is and where it
    starts, and a wrong piece of XML turned down within bytes."""

    def scan(self, formats=("zip",), **options):
        return super().scan(formats=formats, **options)

    def test_documents_in_pieces_are_joined_back(self):
        files = [("docx", document("docx", 1)), ("odt", document("odt", 2)), ("jar", document("jar", 3)),
                 ("docx", document("docx", 4, size=60000))]
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out([data for _, data in files], seed=5, gap=gap, blocks=(2, 3, 4, 6))
                finished = self.scan()
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                self.assertEqual(len(rebuilt), len(files), rebuilt)
                saved = self.save(list(rebuilt.values()))
                for (ext, data), pieces in zip(files, where):
                    entry = rebuilt[pieces[0][0]]
                    self.assertEqual(entry["runs"], runs(pieces), ext)
                    self.assertEqual(saved[entry["id"]], data, ext)
                    self.assertEqual(entry["ext"], ext)
                    self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.{ext}")
                    self.assertNotIn("tail", entry)
                    self.assertEqual(entry["rebuilt"]["pieces"], len(runs(pieces)))
                    self.assertEqual(entry["rebuilt"]["entries"], len(entries_of(data)))
                    self.assertEqual(entry["rebuilt"]["entries_total"], len(entries_of(data)))
                    # its entries' date, as PhotoRec dates a ZIP file
                    with zipfile.ZipFile(io.BytesIO(data)) as z:
                        newest = max(i.date_time for i in z.infolist())
                    self.assertEqual(entry["time"], int(time.mktime(newest + (0, 0, -1))), ext)
                documents = finished["rebuilt"]["documents"]
                self.assertEqual(documents["files"], len(files))
                self.assertEqual(documents["partial"], 0)
                self.assertEqual(documents["joins"], sum(len(runs(p)) - 1 for p in where))
                self.assertNotIn("photos", finished["rebuilt"])

    def test_a_picture_that_cant_be_put_back_is_left_out(self):
        # The picture's middle is overwritten: the document comes back without it, with
        # a new table of contents, and opens with everything else.
        data = document("docx", 6, size=80000, pictures=[photo("owl.jpg")])
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            picture = z.getinfo("word/media/image1.jpeg")
            first = picture.header_offset
            last = z.getinfo("word/styles.xml").header_offset
        blocks = (2, 3, 4)
        rnd = random.Random(7)
        ends = []
        at = 0
        while at < len(data):
            at += rnd.choice(blocks) * BLOCK
            ends.append(at)
        # a piece wholly inside the picture's data
        lost = [k for k in range(1, len(ends)) if ends[k - 1] > first + 100 and ends[k] < last]
        self.assertTrue(lost)
        where = self.lay_out([data], seed=7, blocks=blocks, lost={(0, lost[0])})
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        original = entries_of(data)
        self.assertEqual(info["entries"], len(original) - 1)
        self.assertEqual(info["entries_total"], len(original))
        self.assertIn("tail", rebuilt[0])
        back = self.save(rebuilt)[rebuilt[0]["id"]]
        with zipfile.ZipFile(io.BytesIO(back)) as z:
            self.assertIsNone(z.testzip())
            got = {i.filename: z.read(i) for i in z.infolist()}
        del original["word/media/image1.jpeg"]
        self.assertEqual(got, original)
        self.assertEqual(rebuilt[0]["ext"], "docx")
        self.assertEqual(rebuilt[0]["runs"][0][0], where[0][0][0])
        self.assertEqual(finished["rebuilt"]["documents"]["partial"], 1)

    def test_without_its_table_of_contents_the_entries_up_to_the_break(self):
        # The jar's last pieces are gone, its table of contents with them: what comes
        # back is the entries up to there, with a table of contents made for them.
        data = document("jar", 8)
        where = self.lay_out([data], seed=9, blocks=(2, 3))
        lost = {(0, k) for k in range(len(where[0]) - 2, len(where[0]))}
        self.new_search()
        where = self.lay_out([data], seed=9, blocks=(2, 3), lost=lost)
        self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertNotIn("entries_total", info)
        back = self.save(rebuilt)[rebuilt[0]["id"]]
        original = list(entries_of(data).items())
        with zipfile.ZipFile(io.BytesIO(back)) as z:
            self.assertIsNone(z.testzip())
            got = [(i.filename, z.read(i)) for i in z.infolist()]
        self.assertGreaterEqual(len(got), 2)
        self.assertEqual(info["entries"], len(got))
        self.assertEqual(got, original[:len(got)])
        self.assertEqual(rebuilt[0]["ext"], "jar")

    def test_a_whole_document_photorec_missed_is_listed(self):
        # PhotoRec takes a ZIP header it meets while it follows a ZIP file for part of
        # that file: the broken document swallows the whole one after it, and both are
        # turned down. The whole one is listed all the same, each entry checked.
        broken = document("docx", 13)
        whole = document("odt", 14)
        where = self.lay_out([broken], seed=15, blocks=(2, 3))
        at = (max(p[0] + p[1] for p in where[0]) // BLOCK + 2) * BLOCK
        with open(self.image, "r+b") as f:
            f.seek(at)
            f.write(whole)
        finished = self.scan()
        entries = {e["runs"][0][0]: e for e in self.listed()}
        self.assertIn(at, entries, entries)
        entry = entries[at]
        self.assertEqual(entry["runs"], [[at, len(whole)]])
        self.assertEqual(entry["ext"], "odt")
        self.assertEqual(entry["rebuilt"]["pieces"], 1)
        self.assertEqual(entry["rebuilt"]["entries"], len(entries_of(whole)))
        self.assertEqual(entry["rebuilt"]["entries_total"], len(entries_of(whole)))
        self.assertNotIn("tail", entry)
        self.assertEqual(self.save([entry])[entry["id"]], whole)
        self.assertEqual(finished["rebuilt"]["documents"]["missed"], 1)
        self.assertEqual(entries[where[0][0][0]]["ext"], "docx")

    def test_a_document_in_one_piece_is_photorecs(self):
        data = document("odt", 10)
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(2).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        entries = self.listed()
        self.assertEqual([e for e in entries if "rebuilt" in e], [])
        self.assertEqual(finished["rebuilt"]["documents"]["files"], 0)
        self.assertEqual(finished["rebuilt"]["documents"]["missed"], 0)
        self.assertEqual(self.save(entries)[entries[0]["id"]], data)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([document("docx", 11)], seed=12)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("documents", finished["rebuilt"])


def jpeg_size(data):
    """A JPEG's width and height, from its frame header."""
    at = 2
    while at < len(data):
        marker = data[at + 1]
        length = struct.unpack(">H", data[at + 2:at + 4])[0]
        if 0xC0 <= marker <= 0xC2:
            height, width = struct.unpack(">HH", data[at + 5:at + 9])
            return width, height
        at += 2 + length
    raise ValueError("no frame header")


PDF_DATE = (2023, 4, 5, 6, 7, 8)


def pdf(seed, pages=6, text=12000, pictures=(), xref="table", update=False):
    """A PDF as writers make them: a catalogue, pages whose text is a packed (Flate)
    content stream, JPEG pictures (DCTDecode), information with /CreationDate, and a
    cross-reference table, or a cross-reference stream (PDF 1.5). With update, saved
    again over itself the way editors do: a changed information object and a new
    section pointing back at the first (/Prev)."""
    rnd = random.Random(seed)
    vocabulary = words(rnd)
    objects = {}
    count = 3
    kids = []
    for page in range(pages):
        lines = []
        y = 800
        size = 0
        while size < text:
            line = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(6, 14)))
            op = "BT /F1 10 Tf 40 %d Td (%s) Tj ET\n" % (y, line)
            lines.append(op)
            size += len(op)
            y = y - 12 if y > 60 else 800
        content = count + 1
        page_obj = count + 2
        resources = "/Font << /F1 3 0 R >>"
        if page < len(pictures):
            image = count + 3
            width, height = jpeg_size(pictures[page])
            objects[image] = (b"<< /Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceRGB "
                              b"/BitsPerComponent 8 /Filter /DCTDecode /Length %d >>\nstream\n" % (width, height, len(pictures[page]))
                              + pictures[page] + b"\nendstream")
            resources += " /XObject << /Im1 %d 0 R >>" % image
            lines.append("q 200 0 0 200 300 300 cm /Im1 Do Q\n")
            count += 1
        packed = zlib.compress("".join(lines).encode(), 6)
        objects[content] = b"<< /Length %d /Filter /FlateDecode >>\nstream\n" % len(packed) + packed + b"\nendstream"
        objects[page_obj] = ("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Resources << %s >> "
                             "/Contents %d 0 R >>" % (resources, content)).encode()
        kids.append(page_obj)
        count += 2
    objects[1] = b"<< /Type /Catalog /Pages 2 0 R >>"
    objects[2] = ("<< /Type /Pages /Kids [%s] /Count %d >>" % (" ".join("%d 0 R" % k for k in kids), len(kids))).encode()
    objects[3] = b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"
    info = count + 1
    objects[info] = b"<< /Title (Salvor test %d) /CreationDate (D:%04d%02d%02d%02d%02d%02d+02'00') >>" % ((seed,) + PDF_DATE)
    count = info
    out = bytearray(b"%PDF-1.5\n%\xe2\xe3\xcf\xd3\n")
    at = {}
    for num in sorted(objects):
        at[num] = len(out)
        out += b"%d 0 obj\n" % num + objects[num] + b"\nendobj\n"

    def section(entries, size, prev=None, root=1, info_num=info):
        """A cross-reference section for entries {num: offset} at the end of out."""
        trailer = "/Size %d /Root %d 0 R /Info %d 0 R" % (size, root, info_num)
        if prev is not None:
            trailer += " /Prev %d" % prev
        start = len(out)
        if xref == "table":
            text_ = ["xref\n"]
            nums = sorted(entries)
            if prev is None:
                text_.append("0 %d\n0000000000 65535 f \n" % size)
                text_ += ["%010d 00000 n \n" % entries[n] for n in range(1, size)]
            else:
                for n in nums:
                    text_.append("%d 1\n%010d 00000 n \n" % (n, entries[n]))
            text_.append("trailer\n<< %s >>\n" % trailer)
            out.extend("".join(text_).encode())
        else:
            num = size
            entries = dict(entries)
            entries[num] = start
            nums = sorted(entries)
            index = []
            for n in nums:
                if index and index[-1][0] + index[-1][1] == n:
                    index[-1][1] += 1
                else:
                    index.append([n, 1])
            rows = b"".join(b"\x01" + entries[n].to_bytes(4, "big") + b"\x00\x00" for n in nums)
            if prev is None:
                rows = b"\x00" + bytes(4) + b"\xff\xff" + rows
                index[0:0] = [[0, 1]] if index[0][0] != 0 else []
                if index[0] == [0, 1] and len(index) > 1 and index[1][0] == 1:
                    index[0:2] = [[0, 1 + index[1][1]]]
            packed = zlib.compress(rows)
            out.extend(b"%d 0 obj\n<< /Type /XRef /Size %d /W [1 4 2] /Index [%s] %s /Filter /FlateDecode "
                       b"/Length %d >>\nstream\n" % (num, size + 1, " ".join("%d %d" % (a, n) for a, n in index).encode(),
                                                       trailer.replace("/Size %d " % size, "").encode(), len(packed))
                       + packed + b"\nendstream\nendobj\n")
        out.extend(b"startxref\n%d\n%%%%EOF\n" % start)
        return start

    first = section(at, count + 1)
    if update:
        # the information object saved again, newer, after the first file's end
        at_info = len(out)
        out += (b"%d 0 obj\n<< /Title (Salvor test %d, saved again) /CreationDate (D:%04d%02d%02d%02d%02d%02d+02'00') "
                b"/ModDate (D:20240101000000Z) >>\nendobj\n" % ((info, seed) + PDF_DATE))
        section({info: at_info}, (count + 2) if xref != "table" else count + 1, prev=first)
    return bytes(out)


class PdfTests(SearchCase):
    """PDFs in pieces (rebuild_pdf.c): each object where the file's cross-reference table
    says, and two pieces joined only where the object that spans the break reads right
    across it, a packed stream through to its Adler-32."""

    def scan(self, formats=("pdf",), **options):
        return super().scan(formats=formats, **options)

    def test_pdfs_in_pieces_are_joined_back(self):
        files = [pdf(1), pdf(2, pages=4, xref="stream"), pdf(3, pages=5, update=True),
                 pdf(4, pages=3, xref="stream", update=True)]
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                # pieces of at least two blocks, so that no object has two breaks in it
                where = self.lay_out(files, seed=5, gap=gap, blocks=(2, 3, 4, 6))
                finished = self.scan()
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                self.assertEqual(len(rebuilt), len(files), rebuilt)
                saved = self.save(list(rebuilt.values()))
                when = calendar.timegm(PDF_DATE + (0, 0, 0))
                for k, (data, pieces) in enumerate(zip(files, where)):
                    entry = rebuilt[pieces[0][0]]
                    self.assertEqual(entry["runs"], runs(pieces), k)
                    self.assertEqual(saved[entry["id"]], data, k)
                    self.assertEqual(entry["ext"], "pdf")
                    self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.pdf")
                    self.assertEqual(entry["format"], self.index["pdf"])
                    info = entry["rebuilt"]
                    self.assertEqual(info["pieces"], len(runs(pieces)))
                    self.assertEqual(info["objects"], info["objects_total"], k)
                    self.assertNotIn("blank", info)
                    self.assertEqual(info["proven"] + info["likely"], len(runs(pieces)) - 1)
                    # made at 06:07:08 in UTC+2
                    self.assertEqual(entry["time"], when - 2 * 3600, k)
                pdfs = finished["rebuilt"]["pdfs"]
                self.assertEqual(pdfs["files"], len(files))
                self.assertEqual(pdfs["partial"], 0)
                self.assertEqual(pdfs["joins"], sum(len(runs(p)) - 1 for p in where))
                self.assertNotIn("documents", finished["rebuilt"])

    def test_a_picture_that_cant_be_put_back_is_left_blank(self):
        # A piece in the middle of the picture is overwritten: the picture's object comes
        # back as spaces, so the table still points at every other object where it is.
        picture = photo("owl.jpg")
        data = pdf(6, pages=3, pictures=[picture])
        start = data.index(picture)
        blocks = (2, 3)
        rnd = random.Random(7)
        ends = []
        at = 0
        while at < len(data):
            at += rnd.choice(blocks) * BLOCK
            ends.append(at)
        lost = [k for k in range(1, len(ends)) if ends[k - 1] > start + 100 and ends[k] < start + len(picture)]
        self.assertTrue(lost)
        self.lay_out([data], seed=7, blocks=blocks, lost={(0, lost[0])})
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertEqual(info["objects"], info["objects_total"] - 1)
        self.assertGreater(info["blank"], len(picture) // 2)
        self.assertTrue(any(run[0] == -1 for run in rebuilt[0]["runs"]))
        back = self.save(rebuilt)[rebuilt[0]["id"]]
        self.assertEqual(len(back), len(data))
        # every byte is the file's own, or a space where the picture was
        differ = [i for i in range(len(data)) if back[i] != data[i]]
        self.assertTrue(differ)
        self.assertTrue(all(back[i] == 0x20 for i in differ))
        # from the picture's object header up to the next one
        self.assertGreaterEqual(min(differ), data.rindex(b"\n", 0, data.rindex(b" 0 obj", 0, start)) + 1)
        self.assertLess(max(differ), data.index(b"endobj\n", start) + 7)
        self.assertEqual(finished["rebuilt"]["pdfs"]["partial"], 1)

    def test_a_pdf_in_one_piece_is_photorecs(self):
        data = pdf(10)
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(2).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        entries = self.listed()
        self.assertEqual([e for e in entries if "rebuilt" in e], [])
        self.assertEqual(finished["rebuilt"]["pdfs"]["files"], 0)
        self.assertEqual(finished["rebuilt"]["pdfs"]["missed"], 0)
        self.assertEqual(self.save(entries)[entries[0]["id"]], data)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([pdf(11)], seed=12)
        finished = self.scan(formats=("zip",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("pdfs", finished["rebuilt"])


# ---- MP4, MOV and AVI, made here --------------------------------------------------------------

MOVIE_DATE = (2023, 4, 5, 6, 7, 8)


def coded(rnd, n):
    """n bytes of H.264 coded data: random, but never two zeros and then 0, 1, 2 or 3,
    which H.264 escapes; the last byte isn't zero."""
    b = bytearray(rnd.randbytes(n))
    for i in range(2, n):
        if b[i - 2] == 0 and b[i - 1] == 0 and b[i] <= 3:
            b[i] = 0x80 | b[i]
    if n and b[-1] == 0:
        b[-1] = 0x80
    return bytes(b)


def unit(header, body):
    """An H.264 unit as MP4 keeps it: its length in 4 bytes, its header, its bytes."""
    return struct.pack(">I", 1 + len(body)) + bytes([header]) + body


def h264_frame(rnd, n, key, slices=1):
    """A frame of about n bytes: a keyframe with an SEI unit first, its slices after; the
    first slice of a frame starts at its first macroblock (the top bit set)."""
    out = b""
    if key:
        out += unit(0x06, coded(rnd, rnd.randrange(20, 60)))
    for k in range(slices):
        body = bytearray(coded(rnd, max(16, n // slices)))
        body[0] = body[0] | 0x80 if k == 0 else (body[0] & 0x7F) | 0x01
        out += unit(0x65 if key else 0x41, bytes(body))
    return out


def box(kind, *parts):
    body = b"".join(parts)
    return struct.pack(">I", 8 + len(body)) + kind + body


def full_box(kind, version, flags, *parts):
    return box(kind, struct.pack(">I", version << 24 | flags), *parts)


def mp4(seed, brand=b"isom", frames=120, faststart=False, slices=1, audio=False):
    """An MP4, MOV or 3GP (by brand) with an H.264 track of frames, 2 to a chunk, and
    with audio, a chunk of other bytes after each: (bytes, [(offset, size) of each
    frame])."""
    rnd = random.Random(seed)
    # small frames, so that every piece of two blocks or more has two whole ones in it
    video = [h264_frame(rnd, rnd.randrange(2000, 2600) if i % 30 == 0 else rnd.randrange(400, 1500), i % 30 == 0,
                        slices if i % 3 else 1) for i in range(frames)]
    sound = [rnd.randbytes(rnd.randrange(300, 800)) for _ in range((frames + 1) // 2)] if audio else []
    created = calendar.timegm(MOVIE_DATE + (0, 0, 0)) + 2082844800

    def moov(video_at, sound_at):
        matrix = struct.pack(">9I", 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000)
        mvhd = full_box(b"mvhd", 0, 0, struct.pack(">IIII", created, created, 1000, frames * 40),
                        struct.pack(">IH", 0x10000, 0x100), bytes(10), matrix, bytes(24), struct.pack(">I", 3))

        def trak(number, handler, entry, sizes, chunks, per):
            tkhd = full_box(b"tkhd", 0, 3, struct.pack(">IIII", created, created, number, 0),
                            struct.pack(">I", frames * 40), bytes(8), struct.pack(">HHHH", 0, 0, 0, 0), matrix,
                            struct.pack(">II", 320 << 16 if handler == b"vide" else 0, 240 << 16 if handler == b"vide" else 0))
            mdhd = full_box(b"mdhd", 0, 0, struct.pack(">IIIIHH", created, created, 1000, frames * 40, 0x55C4, 0))
            hdlr = full_box(b"hdlr", 0, 0, bytes(4), handler, bytes(12), b"Handler\0")
            stbl = box(b"stbl",
                       full_box(b"stsd", 0, 0, struct.pack(">I", 1), entry),
                       full_box(b"stts", 0, 0, struct.pack(">III", 1, len(sizes), 40)),
                       full_box(b"stsc", 0, 0, struct.pack(">IIII", 1, 1, per, 1)),
                       full_box(b"stsz", 0, 0, struct.pack(">II", 0, len(sizes)), struct.pack(">%dI" % len(sizes), *sizes)),
                       full_box(b"stco", 0, 0, struct.pack(">I", len(chunks)), struct.pack(">%dI" % len(chunks), *chunks)))
            media_header = full_box(b"vmhd", 0, 1, bytes(8)) if handler == b"vide" else full_box(b"smhd", 0, 0, bytes(4))
            dinf = box(b"dinf", full_box(b"dref", 0, 0, struct.pack(">I", 1), full_box(b"url ", 0, 1)))
            return box(b"trak", tkhd, box(b"mdia", mdhd, hdlr, box(b"minf", media_header, dinf, stbl)))

        sps = bytes.fromhex("6764001facd9405005bb01")
        pps = bytes.fromhex("68ebe3cb22c0")
        avcc = box(b"avcC", bytes([1, 0x64, 0, 0x1F, 0xFF, 0xE1]), struct.pack(">H", len(sps)), sps,
                   bytes([1]), struct.pack(">H", len(pps)), pps)
        avc1 = box(b"avc1", bytes(6), struct.pack(">H", 1), bytes(16), struct.pack(">HHII", 320, 240, 0x480000, 0x480000),
                   bytes(4), struct.pack(">H", 1), bytes(32), struct.pack(">Hh", 0x18, -1), avcc)
        traks = trak(1, b"vide", avc1, [len(v) for v in video], video_at, 2)
        if audio:
            mp4a = box(b"mp4a", bytes(6), struct.pack(">H", 1), bytes(8), struct.pack(">HHHHI", 2, 16, 0, 0, 48000 << 16))
            traks += trak(2, b"soun", mp4a, [len(a) for a in sound], sound_at, 1)
        return box(b"moov", mvhd, traks)

    ftyp = box(b"ftyp", brand, struct.pack(">I", 0x200), brand, b"isomavc1")

    def lay(data_from):
        at = data_from
        video_at, sound_at, where = [], [], []
        for c in range(0, frames, 2):
            video_at.append(at)
            for v in video[c:c + 2]:
                where.append((at, len(v)))
                at += len(v)
            if audio:
                sound_at.append(at)
                at += len(sound[c // 2])
        return video_at, sound_at, where

    body = b"".join(video[c] + video[c + 1] + (sound[c // 2] if audio else b"") for c in range(0, frames, 2))
    if faststart:
        size = len(moov(*lay(0)[:2]))
        video_at, sound_at, where = lay(len(ftyp) + size + 8)
        head = ftyp + moov(video_at, sound_at)
        return head + struct.pack(">I", 8 + len(body)) + b"mdat" + body, where
    video_at, sound_at, where = lay(len(ftyp) + 8)
    return ftyp + struct.pack(">I", 8 + len(body)) + b"mdat" + body + moov(video_at, sound_at), where


def jpeg_frame(rnd, n):
    """A Motion JPEG frame of n bytes: its headers, then coded data in which every 0xFF
    is followed by 00, then its end."""
    head = (b"\xff\xd8\xff\xe0" + struct.pack(">H", 16) + b"AVI1" + bytes(10)
            + b"\xff\xdb" + struct.pack(">H", 67) + bytes([0]) + bytes(rnd.randrange(1, 255) for _ in range(64))
            + b"\xff\xc0" + struct.pack(">HBHHB", 17, 8, 240, 320, 3) + bytes([1, 0x21, 0, 2, 0x11, 1, 3, 0x11, 1])
            + b"\xff\xda" + struct.pack(">HB", 12, 3) + bytes([1, 0, 2, 0x11, 3, 0x11, 0, 63, 0]))
    data = bytearray(rnd.randbytes(n - len(head) - 2))
    for i in range(len(data) - 1):
        if data[i] == 0xFF:
            data[i + 1] = 0
    if data[-1] == 0xFF:
        data[-1] = 0xFE
    return head + bytes(data) + b"\xff\xd9"


def avi(seed, frames=120, audio=True):
    """An AVI as a camera writes one: Motion JPEG frames ("00dc"), with audio a chunk
    of sound ("01wb") after each, and its index (idx1) at the end: (bytes, [(offset,
    size) of each frame's chunk])."""
    rnd = random.Random(seed)

    def chunk(fourcc, data):
        return fourcc + struct.pack("<I", len(data)) + data + bytes(len(data) & 1)

    def lst(kind, *parts):
        body = kind + b"".join(parts)
        return b"LIST" + struct.pack("<I", len(body)) + body

    avih = chunk(b"avih", struct.pack("<14I", 40000, 0, 0, 0x10, frames, 0, 2, 0, 320, 240, 0, 0, 0, 0))
    vids = lst(b"strl", chunk(b"strh", b"vidsMJPG" + struct.pack("<IHHIIIIIIIIhhhh", 0, 0, 0, 0, 1, 25, 0, frames, 0, 0, 0, 0, 0, 320, 240)),
               chunk(b"strf", struct.pack("<IiiHH4sIiiII", 40, 320, 240, 1, 24, b"MJPG", 320 * 240 * 3, 0, 0, 0, 0)))
    auds = lst(b"strl", chunk(b"strh", b"auds\0\0\0\0" + struct.pack("<IHHIIIIIIIIhhhh", 0, 0, 0, 0, 1, 8000, 0, 0, 0, 0, 2, 0, 0, 0, 0)),
               chunk(b"strf", struct.pack("<HHIIHHH", 1, 1, 8000, 16000, 2, 16, 0)))
    hdrl = lst(b"hdrl", avih, vids, auds)
    movi = b""
    index = b""
    where = []
    head_len = 12 + len(hdrl) + 12
    for i in range(frames):
        picture = jpeg_frame(rnd, rnd.randrange(2000, 3500))
        index += b"00dc" + struct.pack("<III", 0x10, 4 + len(movi), len(picture))
        where.append((head_len + len(movi), 8 + len(picture)))
        movi += chunk(b"00dc", picture)
        if audio:
            sound = rnd.randbytes(rnd.randrange(250, 750) * 2)
            index += b"01wb" + struct.pack("<III", 0, 4 + len(movi), len(sound))
            movi += chunk(b"01wb", sound)
    body = b"AVI " + hdrl + lst(b"movi", movi) + chunk(b"idx1", index)
    return b"RIFF" + struct.pack("<I", len(body)) + body, where


class MovieTests(SearchCase):
    """MP4, MOV, 3GP and AVI videos in pieces (rebuild_movie.c): each frame where the
    video's own index says, and two pieces joined where the frames after the break check
    out in the second and the frame across it reads as that kind of video should."""

    def scan(self, formats=("mov", "riff"), **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where, blank=False):
        """Each rebuilt video against its original: its pieces, and each frame that lies
        whole in one of them byte for byte."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for k, ((data, frames, ext), pieces) in enumerate(zip(files, where)):
            entry = rebuilt[pieces[0][0]]
            back = saved[entry["id"]]
            self.assertEqual(len(back), len(data), k)
            self.assertEqual(entry["ext"], ext, k)
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.{ext}")
            self.assertEqual(entry["format"], self.index["riff" if ext == "avi" else "mov"])
            ends = [sum(length for _, length in pieces[:n + 1]) for n in range(len(pieces))]
            for at, size in frames:
                if any(e - length <= at and at + size <= e for e, (_, length) in zip(ends, pieces)):
                    self.assertEqual(back[at:at + size], data[at:at + size], (k, at))
            info = entry["rebuilt"]
            self.assertEqual(info["frames_total"], len(frames))
            if not blank:
                self.assertEqual(info["frames"], len(frames), k)
                self.assertNotIn("blank", info)
                self.assertEqual(info["proven"], 0)
                self.assertEqual(info["likely"], len(runs(pieces)) - 1, k)
        return rebuilt, saved

    def test_videos_in_pieces_are_joined_back(self):
        # H.264 in MP4, MOV and 3GP, with the index at the end or at the start, frames
        # of one slice and of three. With nothing but zeros between the pieces, the
        # bytes after each break can't be the video's, so the break is placed exactly:
        # every byte comes back.
        made = [mp4(1), mp4(2, brand=b"qt  ", faststart=True, slices=3), mp4(3, brand=b"3gp5", frames=90)]
        files = [(data, frames, ext) for (data, frames), ext in zip(made, ("mp4", "mov", "3gp"))]
        where = self.lay_out([f[0] for f in files], seed=5, blocks=(2, 3, 4, 6), noise=False)
        finished = self.scan(formats=("mov",))
        rebuilt, saved = self.check(files, where)
        when = calendar.timegm(MOVIE_DATE + (0, 0, 0))
        for (data, _, _), pieces in zip(files, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            self.assertEqual(entry["time"], when)
        movies = finished["rebuilt"]["movies"]
        self.assertEqual(movies["files"], len(files))
        self.assertEqual(movies["partial"], 0)
        self.assertEqual(movies["joins"], sum(len(runs(p)) - 1 for p in where))
        self.assertNotIn("pdfs", finished["rebuilt"])

    def test_pieces_next_to_other_video(self):
        # Pieces that touch, of videos with sound between their frames: where a break
        # falls inside a frame that can't be told from the next piece's bytes, that one
        # frame may glitch, but every frame whole in a piece is the video's own.
        made = [mp4(4, audio=True), mp4(5, brand=b"qt  ", slices=2, audio=True)]
        files = [(data, frames, ext) for (data, frames), ext in zip(made, ("mp4", "mov"))]
        files.append(avi(6) + ("avi",))
        where = self.lay_out([f[0] for f in files], seed=11, gap=False, blocks=(2, 3, 4, 6))
        # each video's index (moov, idx1) lies in one piece: one split over two can't be
        # read yet
        for (data, _, _), pieces in zip(files, where):
            at = data.rfind(b"idx1") if data[:4] == b"RIFF" else data.rfind(b"moov") - 4
            ends = [sum(length for _, length in pieces[:n + 1]) for n in range(len(pieces))]
            self.assertTrue(any(e - length <= at and len(data) <= e for e, (_, length) in zip(ends, pieces)))
        finished = self.scan()
        self.check(files, where)
        self.assertEqual(finished["rebuilt"]["movies"]["files"], len(files))

    def test_an_avi_in_pieces_is_joined_back(self):
        # Motion JPEG: random bytes after a break aren't JPEG data, so the break is
        # placed exactly. (Sound has no such rule: a break inside it is a guess, as in
        # the test above.)
        data, frames = avi(7, audio=False)
        where = self.lay_out([data], seed=9, blocks=(2, 3, 4, 6))
        self.scan(formats=("riff",))
        rebuilt, saved = self.check([(data, frames, "avi")], where)
        entry = rebuilt[where[0][0][0]]
        self.assertEqual(entry["runs"], runs(where[0]))
        self.assertEqual(saved[entry["id"]], data)

    def test_a_lost_piece_leaves_frames_blank(self):
        data, frames = mp4(10)
        blocks = (2, 3)
        rnd = random.Random(11)
        count = 0
        at = 0
        while at < len(data):
            at += rnd.choice(blocks) * BLOCK
            count += 1
        where = self.lay_out([data], seed=11, blocks=blocks, lost={(0, count // 2)}, noise=False)
        finished = self.scan(formats=("mov",))
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertLess(info["frames"], info["frames_total"])
        self.assertGreater(info["blank"], 0)
        self.assertTrue(any(run[0] == -1 for run in rebuilt[0]["runs"]))
        back = self.save(rebuilt)[rebuilt[0]["id"]]
        self.assertEqual(len(back), len(data))
        # every byte is the video's own, or a space where the lost piece was
        lost_from = sum(length for _, length in where[0][:count // 2])
        lost_to = lost_from + where[0][count // 2][1]
        differ = [i for i in range(len(data)) if back[i] != data[i]]
        self.assertTrue(differ)
        self.assertTrue(all(back[i] == 0x20 for i in differ))
        self.assertGreaterEqual(min(differ), lost_from)
        # up to the first frame whole after it
        after = min(a for a, _ in frames if a >= lost_to)
        self.assertLess(max(differ), after)
        self.assertEqual(finished["rebuilt"]["movies"]["partial"], 1)

    def test_a_video_in_one_piece_is_photorecs(self):
        data, _ = mp4(12)
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(2).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        entries = self.listed()
        self.assertEqual([e for e in entries if "rebuilt" in e], [])
        self.assertEqual(finished["rebuilt"]["movies"]["files"], 0)
        self.assertEqual(finished["rebuilt"]["movies"]["missed"], 0)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([mp4(13)[0]], seed=14)
        finished = self.scan(formats=("pdf",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("movies", finished["rebuilt"])


# ---- PNG, Ogg, FLAC and MP3, as their usual tools write them -------------------------------

def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


PNG_DATE = (2024, 5, 17, 9, 30, 12)


def png(seed, width=240, height=180, idat=8192):
    """A picture of noise (so it packs little), its IDATs 8 KiB as libpng writes them, with
    the time it was made (tIME)."""
    rnd = random.Random(seed)
    raw = b"".join(b"\0" + rnd.randbytes(width * 3) for _ in range(height))
    packed = zlib.compress(raw, 6)
    out = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    out += png_chunk(b"tIME", struct.pack(">HBBBBB", *PNG_DATE))
    for at in range(0, len(packed), idat):
        out += png_chunk(b"IDAT", packed[at:at + idat])
    return out + png_chunk(b"IEND", b"")


def crc_table(poly, reflected, width):
    top = 1 << (width - 1)
    mask = (1 << width) - 1
    table = []
    for n in range(256):
        if reflected:
            c = n
            for _ in range(8):
                c = (c >> 1) ^ poly if c & 1 else c >> 1
        else:
            c = n << (width - 8)
            for _ in range(8):
                c = ((c << 1) ^ poly) & mask if c & top else (c << 1) & mask
        table.append(c)
    return table


OGG_CRC = crc_table(0x04C11DB7, False, 32)
FLAC_CRC8 = crc_table(0x07, False, 8)
FLAC_CRC16 = crc_table(0x8005, False, 16)
ARC_CRC16 = crc_table(0xA001, True, 16)


def ogg_crc(data):
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ OGG_CRC[(crc >> 24) ^ b]
    return crc


def crc8(data):
    crc = 0
    for b in data:
        crc = FLAC_CRC8[crc ^ b]
    return crc


def crc16(data):
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFF) ^ FLAC_CRC16[(crc >> 8) ^ b]
    return crc


def crc16_arc(data):
    crc = 0
    for b in data:
        crc = (crc >> 8) ^ ARC_CRC16[(crc ^ b) & 0xFF]
    return crc


def ogg_page(serial, seq, granule, packets, flags=0):
    lacing = b""
    for packet in packets:
        lacing += b"\xff" * (len(packet) // 255) + bytes([len(packet) % 255])
    head = b"OggS\0" + bytes([flags]) + struct.pack("<qIII", granule, serial, seq, 0) + bytes([len(lacing)]) + lacing
    page = bytearray(head + b"".join(packets))
    page[22:26] = struct.pack("<I", ogg_crc(page))
    return bytes(page)


def ogg(seed, codec="vorbis", seconds=40):
    """One stream of sound in Ogg pages, about 4 KiB each, as libogg writes them. The
    packets after the headers are noise: no check reads inside them. Returns the file and
    how many seconds it plays."""
    rnd = random.Random(seed)
    serial = rnd.getrandbits(32)
    if codec == "vorbis":
        rate = 44100
        heads = [b"\x01vorbis" + struct.pack("<IBIiiiBB", 0, 2, rate, 0, 128000, 0, 0xB8, 1),
                 b"\x03vorbis" + struct.pack("<I", 9) + b"Lavf61.7." + struct.pack("<I", 0) + b"\x01",
                 b"\x05vorbis" + rnd.randbytes(3000)]
        pages = [ogg_page(serial, 0, 0, heads[:1], flags=2), ogg_page(serial, 1, 0, heads[1:])]
        step = 1024
    else:
        rate = 48000
        heads = [b"OpusHead" + struct.pack("<BBHIhB", 1, 2, 312, rate, 0, 0),
                 b"OpusTags" + struct.pack("<I", 9) + b"Lavf61.7." + struct.pack("<I", 0)]
        pages = [ogg_page(serial, 0, 0, heads[:1], flags=2), ogg_page(serial, 1, 0, heads[1:])]
        step = 960
    granule = 0
    total = seconds * rate
    while granule < total:
        packets = []
        size = 0
        while size < 4000 and granule < total:
            packet = rnd.randbytes(rnd.randint(120, 400))
            packets.append(packet)
            size += len(packet)
            granule = min(granule + step, total)
        pages.append(ogg_page(serial, len(pages), granule, packets, flags=4 if granule >= total else 0))
    return b"".join(pages), seconds


class Bits:
    def __init__(self):
        self.value = 0
        self.count = 0

    def put(self, v, n):
        self.value = self.value << n | (v & ((1 << n) - 1))
        self.count += n

    def bytes(self):
        pad = -self.count % 8
        return (self.value << pad).to_bytes((self.count + pad) // 8, "big")


def flac_utf8(n):
    if n < 0x80:
        return bytes([n])
    out = []
    while n >= 0x40 >> len(out) or not out:
        out.insert(0, 0x80 | (n & 0x3F))
        n >>= 6
        if n < (0x40 >> len(out)):
            break
    lead = (0xFF00 >> (len(out) + 1)) & 0xFF
    return bytes([lead | n] + out)


def flac(seed, seconds=6, block=1152):
    """16-bit stereo at 44.1 kHz, a frame's length as the sound makes it, as the flac tool
    writes them: the left channel's subframes FIXED (order 1, Rice coded), the right's in
    turn VERBATIM, CONSTANT (silence) and FIXED (order 2). Returns the file and how many
    seconds it plays."""
    rnd = random.Random(seed)
    rate = 44100
    total = seconds * rate
    frames = []
    number = 0
    level = 0
    for first in range(0, total, block):
        n = min(block, total - first)
        if n == block:
            head = bytes([0xFF, 0xF8, 0x39, 0x18]) + flac_utf8(number)
        else:
            head = bytes([0xFF, 0xF8, 0x79, 0x18]) + flac_utf8(number) + struct.pack(">H", n - 1)
        head += bytes([crc8(head)])
        bits = Bits()
        # left: FIXED order 1, one Rice partition with parameter 9
        bits.put(0, 1)
        bits.put(9, 6)
        bits.put(0, 1)
        level = max(-30000, min(30000, level + rnd.randint(-2000, 2000)))
        bits.put(level, 16)
        bits.put(0, 2)
        bits.put(0, 4)
        bits.put(9, 4)
        for _ in range(n - 1):
            r = rnd.randint(-1500, 1500)
            if not -30000 <= level + r <= 30000:
                r = -r
            level += r
            u = r << 1 if r >= 0 else (-r << 1) - 1
            bits.put(0, u >> 9)
            bits.put(1, 1)
            bits.put(u, 9)
        # right: VERBATIM, CONSTANT or FIXED order 2 (Rice parameter 5)
        bits.put(0, 1)
        kind = number % 4
        bits.put(1 if kind == 0 else 0 if kind == 1 else 10, 6)
        bits.put(0, 1)
        if kind == 0:
            bits.put(int.from_bytes(rnd.randbytes(2 * n), "big"), 16 * n)
        elif kind == 1:
            bits.put(0, 16)
        else:
            before = [rnd.randint(-100, 100), rnd.randint(-100, 100)]
            bits.put(before[0], 16)
            bits.put(before[1], 16)
            bits.put(0, 2)
            bits.put(0, 4)
            bits.put(5, 4)
            for _ in range(n - 2):
                now = rnd.randint(-100, 100)
                r = now - 2 * before[1] + before[0]
                before = [before[1], now]
                u = r << 1 if r >= 0 else (-r << 1) - 1
                bits.put(0, u >> 5)
                bits.put(1, 1)
                bits.put(u, 5)
        frame = head + bits.bytes()
        frames.append(frame + struct.pack(">H", crc16(frame)))
        number += 1
    least = min(len(f) for f in frames)
    most = max(len(f) for f in frames)
    info = struct.pack(">HH", block, block) + least.to_bytes(3, "big") + most.to_bytes(3, "big")
    # no MD5 of the sound (zeros), as an encoder that doesn't keep one writes
    info += (rate << 44 | 1 << 41 | 15 << 36 | total).to_bytes(8, "big") + bytes(16)
    vendor = b"reference libFLAC 1.4.3 20230623"
    comments = struct.pack("<I", len(vendor)) + vendor + struct.pack("<I", 1) + struct.pack("<I", 11) + b"TITLE=Noise"
    meta = b"fLaC" + b"\x00\x00\x00\x22" + info
    meta += b"\x04" + len(comments).to_bytes(3, "big") + comments
    meta += b"\x81" + (8192).to_bytes(3, "big") + bytes(8192)
    return meta + b"".join(frames), seconds


def mp3(seed, seconds=30):
    """MPEG-1 Layer III at 44.1 kHz, its bit rate changing from frame to frame (VBR), as
    LAME writes it: an ID3v2 tag, a Xing frame with the frame count and the LAME tag (with
    its CRC-16 of all the sound), the frames, then an ID3v1 tag. Each frame's sound data
    (noise) starts where the last one's ends, in the bytes after the side information of
    the frames so far (the bit reservoir), which LAME keeps nearly full. Returns the file
    and how many seconds it plays."""
    rnd = random.Random(seed)
    sizes = {9: 128, 10: 160, 11: 192, 12: 224, 13: 256}
    count = seconds * 44100 // 1152
    frames = []
    back = 0
    for _ in range(count):
        index = rnd.choice(sorted(sizes))
        length = 144 * sizes[index] * 1000 // 44100
        room = length - 4 - 32
        # this frame's data: from back bytes before its own, ending so that the next
        # frame's starts at most 511 bytes before its own
        data = min(back + room, max(back + room - 511 + rnd.randint(0, 60), rnd.randint(200, back + room)))
        quarters = [data * 2] * 4
        side = Bits()
        side.put(back, 9)
        side.put(0, 3)
        side.put(0, 8)
        for bits in quarters:
            side.put(bits, 12)
            side.put(rnd.randint(0, 288), 9)
            side.put(rnd.randint(0, 255), 8)
            side.put(0, 30)
        frames.append(bytes([0xFF, 0xFB, index << 4, 0x44]) + side.bytes() + rnd.randbytes(room))
        back = back + room - data
    music = b"".join(frames)
    xing_len = 144 * 128000 // 44100
    lame = b"LAME3.100" + bytes(23) + struct.pack(">H", crc16_arc(music)) + bytes(2)
    toc = bytes(min(255, k * 256 // 100) for k in range(100))
    xing = b"Xing" + struct.pack(">III", 15, count, xing_len + len(music)) + toc + struct.pack(">I", 50) + lame
    first = bytes([0xFF, 0xFB, 0x90, 0x44]) + bytes(32) + xing
    first += bytes(xing_len - len(first))
    title = b"TIT2" + struct.pack(">I", 6) + b"\0\0" + b"\0Noise"
    size = len(title) + 1000
    id3 = b"ID3\x03\x00\x00" + bytes([0, 0, size >> 7 & 0x7F, size & 0x7F]) + title + bytes(1000)
    id3v1 = b"TAG" + b"Noise".ljust(30, b"\0") + bytes(95)
    return id3 + first + music + id3v1, count * 1152 / 44100


def blocks_of(data, seed, blocks):
    """How many pieces lay_out cuts data into, with this seed and these sizes, when it is
    the only file."""
    rnd = random.Random(seed)
    at = 0
    count = 0
    while at < len(data):
        at += rnd.choice(blocks) * BLOCK
        count += 1
    return count


class ChainTests(SearchCase):
    """PNG pictures and Ogg, FLAC and MP3 sound in pieces (rebuild_chain.c): each file is a
    chain of units (PNG chunks, Ogg pages, FLAC frames, MP3 frames), followed from its
    header; at a break, the next unit is looked up on the disk where it can lie, and taken
    only when it is the one due there and its own check (CRC) says it is whole."""

    FORMATS = ("png", "ogg", "flac", "mp3")

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        vorbis, vorbis_s = ogg(1)
        opus, opus_s = ogg(2, codec="opus", seconds=30)
        sound, sound_s = flac(3)
        song, song_s = mp3(4)
        # IDATs of 2 KiB, so that no chunk is broken twice by pieces of a block: one that
        # is isn't followed past its first break (see the research notes)
        cls.files = [(png(5, idat=2048), "png", None), (vorbis, "ogg", vorbis_s), (opus, "opus", opus_s),
                     (sound, "flac", sound_s), (song, "mp3", song_s)]

    def scan(self, formats=FORMATS, **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where):
        """Each file back byte for byte, from the pieces it lay in."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for (data, ext, seconds), pieces in zip(files, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], ext)
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.{ext}")
            self.assertEqual(entry["format"], self.index["ogg" if ext == "opus" else ext])
            self.assertEqual(entry["runs"], runs(pieces), ext)
            self.assertEqual(saved[entry["id"]], data, ext)
            info = entry["rebuilt"]
            joins = len(runs(pieces)) - 1
            self.assertEqual(info["proven"] + info["likely"], joins, ext)
            # a break in FLAC's padding (zeros) proves nothing; every other join is
            # proven by a CRC
            self.assertLessEqual(info["likely"], 1 if ext == "flac" else 0, ext)
            if ext == "png":
                self.assertEqual(info["picture"], 1)
                self.assertEqual(entry["time"], calendar.timegm(PNG_DATE + (0, 0, 0)))
            else:
                self.assertTrue(info["to_end"], ext)
                self.assertNotIn("gaps", info)
                self.assertAlmostEqual(info["end"], seconds, delta=0.1)
        return rebuilt

    def test_pictures_and_sound_in_pieces_are_joined_back(self):
        # MP3 frames have no checksum of their own: its joins are proven by the LAME
        # tag's CRC-16 of all its sound, once the file is put back to its end.
        where = self.lay_out([f[0] for f in self.files], seed=21, blocks=(1, 2, 3, 5))
        finished = self.scan()
        self.check(self.files, where)
        pngs = finished["rebuilt"]["pngs"]
        sounds = finished["rebuilt"]["sounds"]
        self.assertEqual((pngs["files"], pngs["partial"], pngs["missed"]), (1, 0, 0))
        self.assertEqual((sounds["files"], sounds["partial"], sounds["missed"], sounds["gaps"]), (4, 0, 0, 0))
        self.assertEqual(pngs["joins"] + sounds["joins"], sum(len(runs(p)) - 1 for p in where))
        self.assertGreaterEqual(pngs["proven"] + sounds["proven"], pngs["joins"] + sounds["joins"] - 1)

    def test_pieces_next_to_each_other(self):
        # No space between the pieces: where a piece ends, the next on the disk is
        # another file's, and its units are checked as this file's and refused.
        where = self.lay_out([f[0] for f in self.files], seed=23, gap=False, blocks=(1, 2, 4))
        self.scan()
        self.check(self.files, where)

    def test_a_lost_piece_leaves_a_gap_in_ogg_and_flac(self):
        # Ogg pages and FLAC frames are numbered: past a lost piece, the next one whole
        # is found, and the file plays on after a gap. Every byte is the file's own.
        files = [f for f in self.files if f[1] in ("ogg", "flac")]
        for data, ext, seconds in files:
            with self.subTest(ext=ext):
                self.new_search()
                count = blocks_of(data, 31, (2, 3))
                where = self.lay_out([data], seed=31, blocks=(2, 3), lost={(0, count // 2)})
                finished = self.scan(formats=(ext,))
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual(len(rebuilt), 1, rebuilt)
                info = rebuilt[0]["rebuilt"]
                self.assertEqual(info["gaps"], 1)
                self.assertTrue(info["to_end"])
                self.assertAlmostEqual(info["end"], seconds, delta=0.1)
                back = self.save(rebuilt)[rebuilt[0]["id"]]
                lost_from = sum(length for _, length in where[0][:count // 2])
                lost_to = lost_from + where[0][count // 2][1]
                # the file's own bytes, in its order: what's before the lost piece, then
                # from the first page or frame whole after it to the end
                head = 0
                while back[head] == data[head]:
                    head += 1
                rest = len(back) - head
                self.assertLessEqual(head, lost_from)
                self.assertGreater(head, lost_from - 5000)
                self.assertEqual(back[head:], data[len(data) - rest:])
                self.assertGreaterEqual(len(data) - rest, lost_to)
                self.assertLess(len(data) - rest, lost_to + 5000)
                self.assertEqual(finished["rebuilt"]["sounds"]["partial"], 1)
                self.assertEqual(finished["rebuilt"]["sounds"]["gaps"], 1)

    def test_a_lost_piece_ends_a_png_or_mp3_there(self):
        # PNG chunks and MP3 frames aren't numbered: the file is kept up to the lost
        # piece. A PNG gets an end (IEND), so it opens with the rows it has.
        for data, ext, _ in (f for f in self.files if f[1] in ("png", "mp3")):
            with self.subTest(ext=ext):
                self.new_search()
                count = blocks_of(data, 33, (2, 3))
                where = self.lay_out([data], seed=33, blocks=(2, 3), lost={(0, count // 2)})
                finished = self.scan(formats=(ext,))
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual(len(rebuilt), 1, rebuilt)
                back = self.save(rebuilt)[rebuilt[0]["id"]]
                lost_from = sum(length for _, length in where[0][:count // 2])
                info = rebuilt[0]["rebuilt"]
                if ext == "png":
                    self.assertEqual(back[-12:], png_chunk(b"IEND", b""))
                    body = back[:-12]
                    self.assertGreater(info["picture"], 0.2)
                    self.assertLess(info["picture"], 1)
                    self.assertEqual(finished["rebuilt"]["pngs"]["partial"], 1)
                else:
                    body = back
                    self.assertFalse(info["to_end"])
                    self.assertEqual(finished["rebuilt"]["sounds"]["partial"], 1)
                self.assertEqual(body, data[:len(body)])
                self.assertLessEqual(len(body), lost_from)
                self.assertGreater(len(body), lost_from - 20000)

    def test_a_changed_byte_across_a_join_is_refused(self):
        # The first byte of the second piece changed: the chunk or frame across the
        # break no longer checks out, so that piece isn't joined. The PNG is left to
        # PhotoRec (its first piece is all there is); the FLAC file goes on from the next
        # frame whole, past a gap, and the changed byte isn't in it.
        for data, ext, _ in (f for f in self.files if f[1] in ("png", "flac")):
            with self.subTest(ext=ext):
                self.new_search()
                # pieces of 12 KiB or more: the first break comes after FLAC's metadata
                where = self.lay_out([data], seed=37, blocks=(3, 4))
                at = where[0][1][0]
                with open(self.image, "r+b") as f:
                    f.seek(at)
                    byte = f.read(1)[0]
                    f.seek(at)
                    f.write(bytes([byte ^ 0x01]))
                finished = self.scan(formats=(ext,))
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                if ext == "png":
                    self.assertEqual(rebuilt, [])
                    self.assertEqual(finished["rebuilt"]["pngs"]["broken"], 1)
                    self.assertEqual(finished["rebuilt"]["pngs"]["files"], 0)
                    continue
                self.assertEqual(len(rebuilt), 1, rebuilt)
                self.assertEqual(rebuilt[0]["rebuilt"]["gaps"], 1)
                back = self.save(rebuilt)[rebuilt[0]["id"]]
                head = 0
                while back[head] == data[head]:
                    head += 1
                self.assertLessEqual(head, where[0][0][1])
                self.assertEqual(back[head:], data[len(data) - (len(back) - head):])
                self.assertGreater(len(data) - (len(back) - head), where[0][0][1])

    def test_a_file_in_one_piece_is_photorecs(self):
        blank_image(self.image, 8 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(2).randbytes(8 * MIB))
            at = MIB
            for data, _, _ in self.files:
                f.seek(at)
                f.write(data)
                at += (len(data) // BLOCK + 2) * BLOCK
        finished = self.scan()
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        for kind in ("pngs", "sounds"):
            self.assertEqual(finished["rebuilt"][kind]["files"], 0)
            self.assertEqual(finished["rebuilt"][kind]["missed"], 0)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([f[0] for f in self.files], seed=35)
        finished = self.scan(formats=("flac",))
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual([e["ext"] for e in rebuilt], ["flac"])
        self.assertNotIn("pngs", finished["rebuilt"])
        self.assertEqual(finished["rebuilt"]["sounds"]["files"], 1)


def mpeg_crc(data):
    """The CRC-32 at the end of an MPEG table section (Ogg's polynomial, from all ones)."""
    crc = 0xFFFFFFFF
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ OGG_CRC[(crc >> 24) ^ b]
    return crc


def psi_section(table_id, ext, body):
    length = 5 + len(body) + 4
    s = bytes([table_id, 0xB0 | length >> 8, length & 0xFF, ext >> 8, ext & 0xFF, 0xC1, 0, 0]) + body
    return s + struct.pack(">I", mpeg_crc(s))


def pes_time(prefix, v):
    return bytes([prefix << 4 | (v >> 30 & 7) << 1 | 1, v >> 22 & 0xFF, (v >> 15 & 0x7F) << 1 | 1, v >> 7 & 0xFF,
                  (v & 0x7F) << 1 | 1])


def pcr_field(pcr):
    base, ext = pcr // 300, pcr % 300
    return bytes([base >> 25 & 0xFF, base >> 17 & 0xFF, base >> 9 & 0xFF, base >> 1 & 0xFF,
                  (base & 1) << 7 | 0x7E | ext >> 8, ext & 0xFF])


def recording(seed, seconds=6, m2ts=False):
    """A TV or camcorder recording as a muxer writes it, packet by packet at a steady rate:
    the tables (PAT, PMT) every 100 ms, H.264 pictures at 25 a second (a key picture each
    second) and AAC sound at 48 kHz in PES packets with their times, and the clock (PCR) on
    every picture's first packet. With m2ts, as AVCHD camcorders write it: 192-byte packets,
    each after its arrival time, a PMT that says HDMV, and the clock on a stream of its
    own. Every stream's counter starts at 0. Returns the file and how many seconds its
    clock covers, from its first reading to its last."""
    rnd = random.Random(seed)
    if m2ts:
        pmt_pid, pcr_pid, video, audio = 0x100, 0x1001, 0x1011, 0x1100
        info = b"\x05\x04HDMV"
    else:
        pmt_pid, video, audio = 0x1000, 0x100, 0x101
        pcr_pid = video
        info = b""
    program = 1
    pat = psi_section(0x00, rnd.randint(1, 0xFFFF), struct.pack(">HH", program, 0xE000 | pmt_pid))
    streams = struct.pack(">BHH", 0x1B, 0xE000 | video, 0xF000) + struct.pack(">BHH", 0x0F, 0xE000 | audio, 0xF000)
    pmt = psi_section(0x02, program, struct.pack(">HH", 0xE000 | pcr_pid, 0xF000 | len(info)) + info + streams)
    # what is sent, in the order it is due: (when, order, pid, payload, clock first)
    units = []
    for n in range(seconds * 10):
        units.append((n / 10, 0, 0, b"\x00" + pat, False))
        units.append((n / 10, 1, pmt_pid, b"\x00" + pmt, False))
    pts0 = rnd.randint(0, (1 << 32))
    delay = 45000
    for f in range(seconds * 25):
        t = f / 25
        size = 26000 if f % 25 == 0 else rnd.randint(3000, 9000)
        dts = (pts0 + f * 3600 + delay) & ((1 << 33) - 1)
        pts = (dts + 3600) & ((1 << 33) - 1)
        head = b"\x00\x00\x01\xE0\x00\x00\x80\xC0\x0A" + pes_time(3, pts) + pes_time(1, dts)
        units.append((t, 2, video, head + b"\x00\x00\x00\x01\x09\xF0" + rnd.randbytes(size), not m2ts))
        if m2ts:
            units.append((t, 2, pcr_pid, None, True))
    for a in range(seconds * 48000 // 1024):
        t = a * 1024 / 48000
        body = b"\xFF\xF1\x4C\x80" + rnd.randbytes(rnd.randint(250, 450))
        pts = (pts0 + a * 1920 + delay) & ((1 << 33) - 1)
        units.append((t, 3, audio, b"\x00\x00\x01\xC0" + struct.pack(">H", 8 + len(body)) + b"\x80\x80\x05"
                      + pes_time(2, pts) + body, False))
    units.sort(key=lambda u: (u[0], u[1]))
    # packets, each as (header, adaptation field or None, payload, whether it gets the clock)
    cc = {}
    packets = []
    for _, _, pid, data, clock in units:
        if data is None:
            # the clock alone: an adaptation field filling the packet, no payload (the
            # counter stays)
            packets.append((pid, 2, cc.get(pid, 0), 1, b"", True))
            continue
        first = True
        at = 0
        while at < len(data):
            room = 184 - (8 if first and clock else 0)
            chunk = data[at:at + room]
            at += len(chunk)
            n = cc.get(pid, 0)
            cc[pid] = (n + 1) & 15
            packets.append((pid, 3 if len(chunk) < 184 or (first and clock) else 1, n, int(first), chunk,
                            first and clock))
            first = False
    total = len(packets)
    ticks = seconds * 27000000 // total
    pcr0 = pts0 * 300
    ats0 = rnd.randint(0, 1 << 30)
    clocks = [i for i, p in enumerate(packets) if p[5]]
    out = bytearray()
    for i, (pid, afc, n, pusi, chunk, clock) in enumerate(packets):
        packet = bytes([0x47, pusi << 6 | pid >> 8, pid & 0xFF, afc << 4 | n])
        if afc & 2:
            field = bytes([0x10]) + pcr_field((pcr0 + i * ticks) % (300 << 33)) if clock else b""
            stuff = 183 - len(chunk) - len(field)
            if stuff > 0 and not field:
                field = b"\x00"
            field += b"\xFF" * (183 - len(chunk) - len(field))
            packet += bytes([len(field)]) + field
        packet += chunk
        assert len(packet) == 188, (len(packet), afc, len(chunk))
        if m2ts:
            out += struct.pack(">I", (ats0 + i * ticks) & 0x3FFFFFFF)
        out += packet
    return bytes(out), (clocks[-1] - clocks[0]) * ticks / 27e6


class RecordingTests(SearchCase):
    """TV and camcorder recordings in pieces (rebuild_ts.c, followed by rebuild_chain.c): a
    transport stream is a run of packets with no checksum but its tables'; at a break, the
    piece that carries it on is the one whose packets go on counting each of its streams
    from where it left off, with its times following on, and no other piece does."""

    FORMATS = ("ts", "m2ts")

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        tv, tv_s = recording(41)
        camera, camera_s = recording(42, m2ts=True)
        cls.files = [(tv, "ts", tv_s), (camera, "m2ts", camera_s)]

    def scan(self, formats=FORMATS, **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where):
        """Each recording back byte for byte, from the pieces it lay in."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for (data, ext, seconds), pieces in zip(files, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], ext)
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.{ext}")
            self.assertEqual(entry["format"], self.index[ext])
            self.assertEqual(entry["runs"], runs(pieces), ext)
            self.assertEqual(saved[entry["id"]], data, ext)
            info = entry["rebuilt"]
            # no checksum across a join: each rests on the counters and times
            self.assertEqual((info["proven"], info["likely"]), (0, len(runs(pieces)) - 1), ext)
            self.assertAlmostEqual(info["end"], seconds, delta=0.1)
        return rebuilt

    def test_recordings_in_pieces_are_joined_back(self):
        where = self.lay_out([f[0] for f in self.files], seed=51, blocks=(8, 16, 24, 32))
        finished = self.scan()
        self.check(self.files, where)
        recordings = finished["rebuilt"]["recordings"]
        self.assertEqual((recordings["files"], recordings["partial"], recordings["missed"]), (2, 0, 0))
        self.assertEqual(recordings["joins"], sum(len(runs(p)) - 1 for p in where))
        self.assertEqual(recordings["proven"], 0)

    def test_pieces_next_to_each_other(self):
        # Where a piece ends, the next on the disk is the other recording's: its packets
        # are the wrong size, or count other streams, and are refused.
        where = self.lay_out([f[0] for f in self.files], seed=53, gap=False, blocks=(8, 16, 24, 32))
        self.scan()
        self.check(self.files, where)

    def test_a_recording_at_the_very_start_of_the_disk(self):
        # Its packets start at byte 0: the read of the space follows them from there.
        for data, ext, seconds in self.files:
            with self.subTest(ext=ext):
                self.new_search()
                where = self.lay_out([data], seed=55, blocks=(8, 16, 24))
                pieces = where[0]
                first = pieces[0][1]
                with open(self.image, "r+b") as f:
                    f.seek(0)
                    f.write(data[:first])
                    f.seek(pieces[0][0])
                    f.write(random.Random(3).randbytes(first))
                where = [[(0, first)] + pieces[1:]]
                self.scan(formats=(ext,))
                self.check([(data, ext, seconds)], where)

    def test_a_lost_piece_ends_a_recording_there(self):
        # The packets aren't numbered past 15: past a lost piece nothing proves where the
        # recording goes on, so it is kept up to where the piece was lost.
        data, ext, _ = self.files[1]
        count = blocks_of(data, 57, (8, 16))
        where = self.lay_out([data], seed=57, blocks=(8, 16), lost={(0, count // 2)})
        finished = self.scan(formats=(ext,))
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        back = self.save(rebuilt)[rebuilt[0]["id"]]
        lost_from = sum(length for _, length in where[0][:count // 2])
        self.assertEqual(back, data[:len(back)])
        self.assertLessEqual(len(back), lost_from)
        self.assertGreater(len(back), lost_from - BLOCK)
        self.assertEqual(finished["rebuilt"]["recordings"]["partial"], 1)

    def test_a_changed_counter_across_a_join_is_refused(self):
        # The first packet to start in the second piece counts its stream one on from
        # what it should: no piece carries the recording on, so it ends where its first
        # piece does (and as its first piece is all there is, it is PhotoRec's).
        data, ext, _ = self.files[0]
        where = self.lay_out([data], seed=59, blocks=(8, 16))
        # the first packet that starts in the second piece (one runs over into it)
        first = where[0][0][1]
        at = where[0][1][0] + (-first) % 188
        with open(self.image, "r+b") as f:
            f.seek(at + 3)
            b = f.read(1)[0]
            f.seek(at + 3)
            f.write(bytes([b & 0xF0 | (b + 1) & 0x0F]))
        finished = self.scan(formats=(ext,))
        self.assertEqual(finished["rebuilt"]["recordings"]["joins"], 0)
        for e in (e for e in self.listed() if "rebuilt" in e):
            self.assertEqual(e["runs"], [list(where[0][0])])

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([f[0] for f in self.files], seed=61, blocks=(8, 16, 24, 32))
        for ext in ("ts", "m2ts"):
            with self.subTest(ext=ext):
                self.out = tempfile.mkdtemp(prefix="search-", dir=self.dir)
                finished = self.scan(formats=(ext,))
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual([e["ext"] for e in rebuilt], [ext])
                self.assertEqual(finished["rebuilt"]["recordings"]["files"], 1)


GZ_DATE = calendar.timegm((2024, 8, 9, 10, 11, 12, 0, 0, 0))


def log_text(rnd, size):
    """Lines as a server writes them to its log."""
    vocabulary = words(rnd)
    lines = []
    length = 0
    t = GZ_DATE - 86400
    while length < size:
        t += rnd.randint(0, 4)
        line = (time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(t)) + f" web{rnd.randint(1, 4)} "
                f"app[{rnd.randint(100, 9999)}]: " + " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(3, 14)))
                + "\n")
        lines.append(line)
        length += len(line)
    return "".join(lines).encode()


def gnucash_xml(rnd, size):
    """A GnuCash book as GnuCash saves one: XML, gzipped."""
    vocabulary = words(rnd)
    accounts = ["%032x" % rnd.getrandbits(128) for _ in range(12)]
    parts = ['<?xml version="1.0" encoding="utf-8" ?>\n<gnc-v2\n'
             '     xmlns:gnc="http://www.gnucash.org/XML/gnc"\n     xmlns:trn="http://www.gnucash.org/XML/trn"\n'
             '     xmlns:split="http://www.gnucash.org/XML/split"\n     xmlns:ts="http://www.gnucash.org/XML/ts">\n'
             '<gnc:book version="2.0.0">\n']
    length = len(parts[0])
    t = GZ_DATE - 400 * 86400
    while length < size:
        t += rnd.randint(0, 86400)
        when = time.strftime("%Y-%m-%d %H:%M:%S +0000", time.gmtime(t))
        cents = rnd.randint(100, 500000)
        p = (f'<gnc:transaction version="2.0.0">\n  <trn:id type="guid">{rnd.getrandbits(128):032x}</trn:id>\n'
             f'  <trn:date-posted>\n    <ts:date>{when}</ts:date>\n  </trn:date-posted>\n'
             f'  <trn:description>{" ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(1, 5)))}</trn:description>\n'
             '  <trn:splits>\n')
        for sign in ("", "-"):
            p += (f'    <trn:split>\n      <split:id type="guid">{rnd.getrandbits(128):032x}</split:id>\n'
                  f'      <split:value>{sign}{cents}/100</split:value>\n'
                  f'      <split:account type="guid">{rnd.choice(accounts)}</split:account>\n    </trn:split>\n')
        p += '  </trn:splits>\n</gnc:transaction>\n'
        parts.append(p)
        length += len(p)
    parts.append("</gnc:book>\n</gnc-v2>\n")
    return "".join(parts).encode()


def svg_xml(rnd, size):
    """A drawing as Inkscape saves one: paths of numbers."""
    parts = ['<?xml version="1.0" encoding="UTF-8" standalone="no"?>\n'
             '<svg xmlns="http://www.w3.org/2000/svg" width="210mm" height="297mm" viewBox="0 0 210 297">\n<g id="layer1">\n']
    length = len(parts[0])
    k = 0
    while length < size:
        x = rnd.uniform(0, 210)
        y = rnd.uniform(0, 297)
        d = f"m {x:.4f},{y:.4f} " + " ".join(f"{rnd.uniform(-9, 9):.4f},{rnd.uniform(-9, 9):.4f}"
                                             for _ in range(rnd.randint(3, 40)))
        p = (f'<path style="fill:#{rnd.getrandbits(24):06x};stroke:#000000;stroke-width:0.26" d="{d} z" '
             f'id="path{k}" />\n')
        parts.append(p)
        length += len(p)
        k += 1
    parts.append("</g>\n</svg>\n")
    return "".join(parts).encode()


def gz(data, name="", mtime=GZ_DATE):
    """data gzipped as gzip does it, with the name it had (without .gz) when given."""
    out = io.BytesIO()
    with gzip.GzipFile(filename=name, mode="wb", fileobj=out, mtime=mtime) as g:
        g.write(data)
    return out.getvalue()


def ending_past_a_break(packed, xml, seed, tries=400000):
    """(k, head): a break k blocks into the gzip file packed, in the text of the XML it
    unpacks to, and 64 bytes that unpack from there to more text, then to the end of the
    Deflate data, as other data can on from a break. Found by trying, from the bytes
    this Python's zlib packed (it differs between zlib and zlib-ng, and between their
    versions), so the test is the same whichever packed them."""
    start = packed.index(b"\0", 10) + 1 if packed[3] & 8 else 10
    text = set(range(32, 127)) - set(b"<&]")
    states = []
    for k in range(12, len(packed) // BLOCK - 2):
        d = zlib.decompressobj(-15)
        u = len(d.decompress(packed[start:k * BLOCK]))
        if xml.rfind(b">", 0, u) > xml.rfind(b"<", 0, u):
            states.append((k, d))
    rnd = random.Random(seed)
    for _ in range(tries):
        head = rnd.randbytes(64)
        for k, d in states:
            c = d.copy()
            try:
                out = c.decompress(head)
            except zlib.error:
                continue
            if c.eof and set(out) <= text:
                return k, head
    raise AssertionError("no bytes found that end the Deflate data past a break")


def tarball(seed, form=tarfile.PAX_FORMAT, size=400000):
    """A backup as tar makes one: logs, XML and a picture, gzipped."""
    rnd = random.Random(seed)
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w", format=form) as t:
        def add(name, data):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mtime = GZ_DATE - rnd.randint(0, 9999)
            info.mode = 0o644
            t.addfile(info, io.BytesIO(data))
        folder = tarfile.TarInfo("site/")
        folder.type = tarfile.DIRTYPE
        folder.mtime = GZ_DATE
        t.addfile(folder)
        add("site/access.log", log_text(rnd, size // 2))
        add("site/pages.xml", xml_part(rnd, size // 4, words(rnd)))
        add("site/owl.jpg", photo("owl.jpg"))
        add("site/" + "a-rather-long-folder-name/" * 5 + "error.log", log_text(rnd, size // 4))
    return gz(out.getvalue(), name="site.tar.gz")


class ArchiveTests(SearchCase):
    """gzip files in pieces (followed by rebuild_zip.c as ZIP entries are): the Deflate
    data is unpacked across each break, what it unpacks to checked as XML so that a wrong
    piece is turned down within bytes, and the CRC-32 at the end proves every join. Plain
    text and other content can't be checked that way (random bytes unpacked by a text
    file's codes read as text), so those aren't joined; whole files PhotoRec cut at the
    wrong size are listed at the right one."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        rnd = random.Random(71)
        cls.report = xml_part(rnd, 600000, words(rnd))
        cls.files = [(gz(cls.report, name="report.xml"), "xml.gz"),
                     (gz(gnucash_xml(rnd, 900000), name="books.gnucash"), "gnucash"),
                     (gz(svg_xml(rnd, 300000)), "xml.gz")]

    def scan(self, formats=("gz",), **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where):
        """Each gzip file back byte for byte, from the pieces it lay in, every join
        proven by its CRC-32."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for (data, ext), pieces in zip(files, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], ext)
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.{ext}")
            self.assertEqual(entry["format"], self.index["gz"])
            self.assertEqual(entry["runs"], runs(pieces), ext)
            self.assertEqual(saved[entry["id"]], data, ext)
            self.assertEqual(entry["time"], GZ_DATE)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (len(runs(pieces)) - 1, 0), ext)
            self.assertTrue(info["to_end"], ext)
        return rebuilt

    def test_gzipped_xml_in_pieces_is_joined_back(self):
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out([f[0] for f in self.files], seed=75, gap=gap, blocks=(2, 3, 4, 6))
                finished = self.scan()
                self.check(self.files, where)
                archives = finished["rebuilt"]["archives"]
                self.assertEqual((archives["files"], archives["partial"], archives["missed"]), (3, 0, 0))
                self.assertEqual(archives["joins"], sum(len(runs(p)) - 1 for p in where))
                self.assertEqual(archives["proven"], archives["joins"])

    def test_small_blocks_take_no_wrong_piece(self):
        # With 512-byte blocks, random bytes unpacked by the codes of a drawing's path data
        # read as its XML for more than a block, and those that unpack to "<?" start a
        # processing instruction, which takes anything until it ends: one wrong piece
        # taken there made every break after it look the same (these layouts were joined
        # to up to 13 MB of other data). A piece is joined only once 4 KiB of it unpacks
        # right, with as many bytes of XML checked.
        for seed in (13, 16, 19):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out([f[0] for f in self.files], seed=seed, blocks=(8, 16, 32, 64, 128), block=512)
                self.scan(blocksize=512)
                self.check(self.files, where)

    def test_a_piece_ending_it_wrong_doesnt_stop_the_search(self):
        # Random bytes can unpack to text, then to the code that ends the last Deflate
        # block, with the CRC-32 after them wrong: that says a piece taken before is wrong,
        # or this one is. Here a copy of the last piece, its CRC-32 changed, lies nearer
        # than the last piece itself: it is tried first and ends the file wrong, and the
        # file is still rebuilt from the right one, every join proven. (The books' size is
        # picked so that past their last whole block there are 2000 bytes or more, however
        # zlib packed them.)
        for size in range(900000, 1000000, 997):
            data = gz(gnucash_xml(random.Random(88), size), name="books.gnucash")
            if len(data) % BLOCK >= 2000:
                break
        ext = "gnucash"
        last = len(data) // BLOCK * BLOCK
        pieces = [data[:8 * BLOCK], data[8 * BLOCK:last], data[last:]]
        self.assertTrue(512 + 8 < len(pieces[2]) < BLOCK)
        wrong = pieces[2][:-8] + bytes(b ^ 0xFF for b in pieces[2][-8:-4]) + pieces[2][-4:]
        near = 3 * MIB + len(pieces[1])
        at = [MIB, 3 * MIB, near + 6 * BLOCK]
        blank_image(self.image, 16 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(87).randbytes(16 * MIB))
            for a, piece in zip(at + [near + BLOCK], pieces + [wrong]):
                f.seek(a)
                f.write(piece)
        self.scan()
        self.check([(data, ext)], [[(a, len(piece)) for a, piece in zip(at, pieces)]])

    def test_other_data_ending_it_past_a_break_doesnt_stop_it(self):
        # On from a break, other data can unpack to text, then to the code that ends the
        # last Deflate block, within bytes, the CRC-32 after it wrong. That isn't where the
        # file ends: the piece that carries it on is looked for there (this put a file in
        # about one layout in a hundred out of the list, and in most of those packed by
        # zlib-ng at level 1). Here the block after the first piece is such data, and the
        # second piece lies after it.
        data, ext = self.files[0]
        k, head = ending_past_a_break(data, self.report, seed=89)
        pieces = [data[:k * BLOCK], data[k * BLOCK:]]
        at = [MIB, MIB + (k + 1) * BLOCK]
        blank_image(self.image, 16 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(90).randbytes(16 * MIB))
            f.seek(MIB + k * BLOCK)
            f.write(head)
            for a, piece in zip(at, pieces):
                f.seek(a)
                f.write(piece)
        self.scan()
        self.check([(data, ext)], [[(a, len(piece)) for a, piece in zip(at, pieces)]])

    def test_a_lost_piece_keeps_it_up_to_there(self):
        # Past a lost piece nothing unpacks: the file is kept up to where the piece was
        # lost, and unpacks to the XML up to there.
        data, _ = self.files[1]
        count = blocks_of(data, 77, (2, 3, 4))
        where = self.lay_out([data], seed=77, blocks=(2, 3, 4), lost={(0, count // 2)})
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertFalse(info["to_end"])
        self.assertEqual(info["proven"], 0)
        self.assertEqual(info["likely"], len(runs(where[0][:count // 2])) - 1)
        back = self.save(rebuilt)[rebuilt[0]["id"]]
        lost_from = sum(length for _, length in where[0][:count // 2])
        self.assertEqual(back, data[:lost_from])
        xml = zlib.decompressobj(31).decompress(back)
        self.assertGreater(len(xml), 3 * lost_from)
        self.assertEqual(xml, gzip.decompress(data)[:len(xml)])
        archives = finished["rebuilt"]["archives"]
        self.assertEqual((archives["files"], archives["partial"]), (0, 1))

    def test_a_changed_byte_is_never_behind_a_proven_join(self):
        # A bit of the second piece's first byte changed. Deflate's codes often fall back
        # in step a few letters on, and the XML still reads right: the piece is joined,
        # but the CRC-32 at the end comes out wrong, so the file isn't listed; or, cut
        # short before its end, it is listed in part with its joins only likely.
        for data, ext in self.files:
            with self.subTest(ext=ext):
                self.new_search()
                where = self.lay_out([data], seed=79, blocks=(2, 3, 4))
                at = where[0][1][0]
                with open(self.image, "r+b") as f:
                    f.seek(at)
                    byte = f.read(1)[0]
                    f.seek(at)
                    f.write(bytes([byte ^ 0x01]))
                finished = self.scan()
                for e in (e for e in self.listed() if "rebuilt" in e):
                    self.assertEqual(e["rebuilt"]["proven"], 0)
                    self.assertFalse(e["rebuilt"]["to_end"])
                archives = finished["rebuilt"]["archives"]
                self.assertEqual((archives["broken"], archives["files"], archives["proven"]), (1, 0, 0))

    def test_whole_files_photorec_cut_wrong_are_listed_at_their_size(self):
        # PhotoRec takes a gzip file's size from its first block only: one that runs past
        # it is cut at the next file PhotoRec finds. Each is listed again at its size;
        # one that ends in its first block is PhotoRec's already.
        rnd = random.Random(81)
        two = gz(log_text(rnd, 90000), name="a.log") + gz(log_text(rnd, 60000), name="b.log")
        files = [(gz(log_text(rnd, 300000), name="app.log"), "gz"), (tarball(82), "tar.gz"),
                 (tarball(83, form=tarfile.GNU_FORMAT, size=120000), "tar.gz"), (two, "gz")]
        small = gz(b"short note\n" * 40)
        self.assertLess(len(small), 512)
        blank_image(self.image, 16 * MIB)
        starts = []
        with open(self.image, "r+b") as f:
            f.write(rnd.randbytes(16 * MIB))
            at = MIB
            for data, _ in files + [(small, "gz")]:
                f.seek(at)
                f.write(data)
                starts.append(at)
                at += (len(data) // BLOCK + 3) * BLOCK
        finished = self.scan()
        listed = {e["runs"][0][0]: e for e in self.listed()}
        rebuilt = {at: e for at, e in listed.items() if "rebuilt" in e}
        self.assertEqual(sorted(rebuilt), starts[:-1])
        saved = self.save(list(rebuilt.values()))
        for (data, ext), at in zip(files, starts):
            entry = rebuilt[at]
            self.assertEqual(entry["ext"], ext)
            self.assertEqual(entry["runs"], [[at, len(data)]])
            self.assertEqual(saved[entry["id"]], data)
            self.assertEqual(entry["time"], GZ_DATE)
            self.assertIn("replaces", entry)
            self.assertEqual((entry["rebuilt"]["pieces"], entry["rebuilt"]["proven"]), (1, 0))
            self.assertTrue(entry["rebuilt"]["to_end"])
        self.assertEqual(listed[starts[-1]]["size"], len(small))
        archives = finished["rebuilt"]["archives"]
        self.assertEqual((archives["found"], archives["missed"], archives["broken"], archives["files"]), (5, 4, 0, 0))

    def test_plain_text_in_pieces_is_left_to_photorec(self):
        # Random bytes unpacked by codes made for text read as text: nothing turns a wrong
        # piece down for 2 to 30 KiB, so a gzipped log in pieces isn't joined.
        data = gz(log_text(random.Random(84), 400000), name="app.log")
        self.lay_out([data], seed=85, blocks=(2, 3, 4))
        finished = self.scan()
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        archives = finished["rebuilt"]["archives"]
        self.assertEqual((archives["broken"], archives["files"], archives["partial"]), (1, 0, 0))

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.files[0][0]], seed=86)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("archives", finished["rebuilt"])


# ---- SQLite databases ---------------------------------------------------------------------

def database(seed, rows=1500, page_size=4096, index=False, long_rows=0, deleted=None):
    """A database as an app keeps one: a table of notes, some too long for one page (the
    rest of each on overflow pages) when long_rows, an index on their titles when index,
    and the rows numbered in deleted (first, last) taken out again (their pages then on the
    free list), made by SQLite itself."""
    rnd = random.Random(seed)
    vocabulary = words(rnd)
    folder = tempfile.mkdtemp(prefix="salvor-db-")
    try:
        path = os.path.join(folder, "notes.sqlite")
        con = sqlite3.connect(path)
        con.execute(f"PRAGMA page_size={page_size}")
        con.execute("CREATE TABLE notes(id INTEGER PRIMARY KEY, title TEXT, body TEXT, made REAL)")
        if index:
            con.execute("CREATE INDEX notes_by_title ON notes(title)")
        for i in range(rows):
            title = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(2, 6)))
            body = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(5, 60)))
            con.execute("INSERT INTO notes(title, body, made) VALUES (?, ?, ?)", (title, body, 1.7e9 + i * 37.5))
        for i in range(long_rows):
            body = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(1500, 3000)))
            con.execute("UPDATE notes SET body = ? WHERE id = ?", (body, rnd.randint(1, rows)))
        if deleted:
            con.execute("DELETE FROM notes WHERE id BETWEEN ? AND ?", deleted)
        con.commit()
        con.close()
        with open(path, "rb") as f:
            return f.read()
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def page_size(data):
    """A database's page size, from its header."""
    size = struct.unpack_from(">H", data, 16)[0]
    return 65536 if size == 1 else size


def rows_of(data):
    """The notes a database holds, read by SQLite: what an app would see."""
    folder = tempfile.mkdtemp(prefix="salvor-db-")
    try:
        path = os.path.join(folder, "back.sqlite")
        with open(path, "wb") as f:
            f.write(data)
        con = sqlite3.connect(path)
        try:
            check = con.execute("PRAGMA integrity_check").fetchall()
            rows = con.execute("SELECT id, title, body, made FROM notes ORDER BY id").fetchall()
        finally:
            con.close()
        return check, rows
    finally:
        shutil.rmtree(folder, ignore_errors=True)


class DatabaseTests(SearchCase):
    """SQLite databases in pieces (rebuild_sqlite.c): each laid out from its header, the
    piece after a break found by the rows its pages must hold, as the pages that name them
    say, among the table pages in the space. Joins are likely: no checksum proves them,
    and a database is called consistent only when every page in use is there, each is
    what the page naming it says, and each index has as many rows as its table.
    Not found: a piece holding only the end of one page and the start of the next (pages
    bigger than a block), and the last page of a long row's overflow chain alone in its
    piece (nothing names where it lies). Two copies of one database are flagged, not
    told apart."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.files = [database(81, rows=1500, long_rows=12), database(82, rows=2500, index=True)]

    def scan(self, formats=("sqlite",), **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where):
        """Each database back byte for byte, from the pieces it lay in, and SQLite reads it."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for data, pieces in zip(files, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], "sqlite")
            self.assertEqual(entry["format"], self.index["sqlite"])
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (0, len(runs(pieces)) - 1))
            self.assertEqual(info["pages"], info["pages_total"])
            self.assertEqual(info["pages_total"], len(data) // page_size(data))
            self.assertTrue(info["consistent"])
            self.assertNotIn("blank", info)
            check, rows = rows_of(saved[entry["id"]])
            self.assertEqual(check, [("ok",)])
            self.assertEqual(rows, rows_of(data)[1])
        return rebuilt

    def test_databases_in_pieces_are_joined_back(self):
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out(self.files, seed=85, gap=gap, blocks=(2, 3, 4, 6))
                finished = self.scan()
                self.check(self.files, where)
                databases = finished["rebuilt"]["databases"]
                self.assertEqual((databases["files"], databases["partial"], databases["missed"]), (2, 0, 0))
                self.assertEqual(databases["joins"], sum(len(runs(p)) - 1 for p in where))

    def test_small_and_large_pages(self):
        # 1 KiB pages, four to a block, in trees three deep; 8 KiB pages, each over two
        # blocks, in pieces of whole pages (a piece holding the end of one page and the
        # start of the next has no page whole to check it by).
        small = [database(95, rows=900, page_size=1024, index=True),
                 database(96, rows=700, page_size=1024, long_rows=5)]
        large = [database(97, rows=2000, page_size=8192, index=True, long_rows=8)]
        for files, blocks, seed in ((small, (2, 3, 4, 6), 1), (large, (2, 4, 6), 0)):
            with self.subTest(page_size=page_size(files[0])):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=blocks)
                finished = self.scan()
                self.check(files, where)
                self.assertEqual(finished["rebuilt"]["databases"]["files"], len(files))

    def test_a_lost_piece_is_left_blank(self):
        # What a lost piece held is left blank (spaces when saved), and so are pages only
        # it named: nothing else is put in its place, though pages of the other database
        # fit there, and that one comes back whole. Not every page of the first is there,
        # so it isn't called consistent.
        for seed in (85, 1):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(self.files, seed=seed, blocks=(2, 3, 4, 6), lost={(1, 20)})
                finished = self.scan()
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                self.assertEqual(len(rebuilt), 2, sorted(rebuilt))
                saved = self.save(list(rebuilt.values()))
                whole = rebuilt[where[0][0][0]]
                self.assertTrue(whole["rebuilt"]["consistent"])
                self.assertEqual(saved[whole["id"]], self.files[0])
                data = self.files[1]
                entry = rebuilt[where[1][0][0]]
                info = entry["rebuilt"]
                self.assertFalse(info["consistent"])
                self.assertLess(info["pages"], info["pages_total"])
                self.assertGreaterEqual(info["blank"], where[1][20][1])
                self.assertTrue(any(run[0] == -1 for run in entry["runs"]))
                back = saved[entry["id"]]
                self.assertEqual(len(back), len(data))
                lost_from = sum(length for _, length in where[1][:20])
                lost_to = lost_from + where[1][20][1]
                self.assertEqual(back[lost_from:lost_to], b" " * (lost_to - lost_from))
                self.assertTrue(all(back[i] == 0x20 for i in range(len(data)) if back[i] != data[i]))
                databases = finished["rebuilt"]["databases"]
                self.assertEqual((databases["files"], databases["partial"]), (1, 1))

    def test_deleted_rows_pages_are_left_out(self):
        # Pages freed by deleted rows hold nothing anyone reads: the free list is followed,
        # but the pages it lists needn't be found. Every row left is back, and SQLite finds
        # nothing wrong.
        data = database(93, rows=2000, deleted=(300, 900))
        where = self.lay_out([data], seed=0, blocks=(2, 3, 4, 6))
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertEqual(rebuilt[0]["runs"][0][0], where[0][0][0])
        self.assertTrue(info["consistent"])
        self.assertEqual(info["pages"], info["pages_total"])
        self.assertLess(info["pages_total"], len(data) // BLOCK)
        check, rows = rows_of(self.save(rebuilt)[rebuilt[0]["id"]])
        self.assertEqual(check, [("ok",)])
        self.assertEqual(rows, rows_of(data)[1])
        self.assertEqual(finished["rebuilt"]["databases"]["files"], 1)

    def test_copies_of_one_database_are_never_called_consistent_wrongly(self):
        # Two copies of one database, before and after rows were added: each one's pages
        # fit the other's in the same places. Each is put together from pieces of both,
        # and called consistent only if it came back exactly.
        files = [database(91, rows=1200, index=True), database(91, rows=1300, index=True)]
        for seed in (0, 1):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=(2, 3, 4, 6))
                finished = self.scan()
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                saved = self.save(list(rebuilt.values()))
                consistent = 0
                for data, pieces in zip(files, where):
                    entry = rebuilt.get(pieces[0][0])
                    if entry is not None and entry["rebuilt"]["consistent"]:
                        self.assertEqual(saved[entry["id"]], data)
                        consistent += 1
                self.assertEqual(finished["rebuilt"]["databases"]["files"], consistent)

    def test_a_whole_database_is_photorecs(self):
        data = self.files[1]
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(4).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        listed = self.listed()
        self.assertEqual([e for e in listed if "rebuilt" in e], [])
        self.assertEqual([e["size"] for e in listed if e["runs"][0][0] == MIB], [len(data)])
        databases = finished["rebuilt"]["databases"]
        self.assertEqual((databases["found"], databases["missed"], databases["broken"], databases["files"]), (1, 0, 0, 0))

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.files[0]], seed=86)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("databases", finished["rebuilt"])


# ---- 7z archives --------------------------------------------------------------------------

SZ_DATE = calendar.timegm((2024, 6, 7, 8, 9, 10, 0, 0, 0))
LZMA2, LZMA1, BCJ_LZMA2 = "lzma2", "lzma", "bcj+lzma2"


def sz_number(n):
    """A number as 7z writes one: the first byte's high bits say how many bytes follow."""
    extra = 0
    while extra < 8 and n >= 1 << (7 * (extra + 1)):
        extra += 1
    if extra == 8:
        return b"\xff" + n.to_bytes(8, "little")
    first = ((0xFF << (8 - extra)) & 0xFF) | (n >> (8 * extra))
    return bytes([first]) + (n & ((1 << (8 * extra)) - 1)).to_bytes(extra, "little")


def sz_coders(method, dict_size):
    """The coders of a folder, first to last as 7-Zip lists them: (id, properties)."""
    if method == LZMA1:
        return [(b"\x03\x01\x01", bytes([(2 * 5 + 0) * 9 + 3]) + dict_size.to_bytes(4, "little"))]
    prop = next(p for p in range(41) if (2 | (p & 1)) << (p // 2 + 11) >= dict_size)
    if method == LZMA2:
        return [(b"\x21", bytes([prop]))]
    return [(b"\x21", bytes([prop])), (b"\x03\x03\x01\x03", b"")]


def sz_pack(method, data, dict_size, preset=6):
    lz = {"id": lzma.FILTER_LZMA1 if method == LZMA1 else lzma.FILTER_LZMA2, "preset": preset, "dict_size": dict_size}
    filters = [{"id": lzma.FILTER_X86}, lz] if method == BCJ_LZMA2 else [lz]
    return lzma.compress(data, format=lzma.FORMAT_RAW, filters=filters)


def sz_folder(method, dict_size):
    coders = sz_coders(method, dict_size)
    out = sz_number(len(coders))
    for cid, props in coders:
        out += bytes([len(cid) | (0x20 if props else 0)]) + cid
        if props:
            out += sz_number(len(props)) + props
    if len(coders) == 2:
        out += sz_number(1) + sz_number(0)   # BCJ's input (in 1) is LZMA2's output (out 0)
    return out


def sz_streams(pack_pos, packed, folders, sizes, crcs, sub=None):
    """Streams info: where the packed streams lie and how big they are, each folder's
    coders, what they unpack to and its CRC-32; with sub, the files in each folder."""
    digests = lambda values: b"\x0a\x01" + b"".join(struct.pack("<I", v) for v in values)
    out = (b"\x06" + sz_number(pack_pos) + sz_number(len(packed)) + b"\x09"
           + b"".join(sz_number(n) for n in packed) + b"\x00")
    out += b"\x07\x0b" + sz_number(len(folders)) + b"\x00" + b"".join(sz_folder(m, d) for m, d in folders)
    out += b"\x0c" + b"".join(sz_number(n) for n in sizes)
    if crcs:
        out += digests(crcs)
    out += b"\x00"
    if sub is not None:
        counts, file_sizes, file_crcs = sub
        out += b"\x08"
        if any(c != 1 for c in counts):
            out += b"\x0d" + b"".join(sz_number(c) for c in counts)
        if file_sizes:
            out += b"\x09" + b"".join(sz_number(n) for n in file_sizes)
        if file_crcs:
            out += digests(file_crcs)
        out += b"\x00"
    return out + b"\x00"


def seven_zip(files, method=LZMA2, solid=True, packed_header=True, dict_size=1 << 20, mtime=SZ_DATE):
    """files ([(name, bytes)]) in a 7z archive as 7-Zip writes one: in one folder (solid)
    or one each, its header packed with LZMA after them (as 7-Zip does) or as it is."""
    groups = [files] if solid else [[f] for f in files]
    packed, folders, sizes, crcs = [], [], [], []
    counts, file_sizes, file_crcs = [], [], []
    for group in groups:
        data = b"".join(d for _, d in group)
        packed.append(sz_pack(method, data, dict_size))
        folders.append((method, dict_size))
        sizes += [len(data)] * len(sz_coders(method, dict_size))
        crcs.append(zlib.crc32(data))
        counts.append(len(group))
        file_sizes += [len(d) for _, d in group[:-1]]
        file_crcs += [zlib.crc32(d) for _, d in group]
    one_each = all(c == 1 for c in counts)
    names = b"".join(n.encode("utf-16-le") + b"\0\0" for n, _ in files)
    ticks = (mtime + 11644473600) * 10000000
    times = b"\x01\x00" + b"".join(struct.pack("<Q", ticks + k * 10000000) for k in range(len(files)))
    header = (b"\x01\x04" + sz_streams(0, [len(p) for p in packed], folders, sizes, crcs if one_each else [],
                                       (counts, file_sizes, [] if one_each else file_crcs))
              + b"\x05" + sz_number(len(files)) + b"\x11" + sz_number(len(names) + 1) + b"\0" + names
              + b"\x14" + sz_number(len(times)) + times + b"\x00\x00")
    body = b"".join(packed)
    if packed_header:
        hp = sz_pack(LZMA1, header, 1 << 16)
        header = b"\x17" + sz_streams(len(body), [len(hp)], [(LZMA1, 1 << 16)], [len(header)], [zlib.crc32(header)])
        body += hp
    start = struct.pack("<QQI", len(body), len(header), zlib.crc32(header))
    return b"7z\xbc\xaf\x27\x1c\x00\x04" + struct.pack("<I", zlib.crc32(start)) + start + body + header


def project(seed, size=750000):
    """A folder as someone keeps one: notes, a log, a drawing and a photo."""
    rnd = random.Random(seed)
    return [("notes/report.xml", xml_part(rnd, size * 8 // 15, words(rnd))),
            ("logs/app.log", log_text(rnd, size * 4 // 15)), ("drawings/plan.svg", svg_xml(rnd, size // 5)),
            ("photos/owl.jpg", photo("owl.jpg"))]


def notes(seed, size=400000):
    """Text only: notes and a log, which every way of packing them checks closely."""
    rnd = random.Random(seed)
    return [("notes/report.xml", xml_part(rnd, size, words(rnd))), ("logs/app.log", log_text(rnd, size // 2))]


def program(seed, size=500000):
    """Machine code, roughly as a compiler leaves it: short instructions, constants, and
    calls (E8 and a 32-bit distance) to functions near them, which BCJ makes absolute."""
    rnd = random.Random(seed)
    ops = [bytes.fromhex(h) for h in ("55", "4889e5", "4883ec20", "c3", "31c0", "8b4508", "89c7", "0f1f4000",
                                      "488b45f8", "4c89e7", "85c0", "7405", "eb0e", "5d", "41544155")]
    functions = [0]
    out = bytearray()
    while len(out) < size:
        roll = rnd.random()
        if roll < 0.04:
            functions.append(len(out))
        if roll < 0.16:
            out += b"\xe8" + struct.pack("<i", rnd.choice(functions[-60:]) - (len(out) + 5))
        elif roll < 0.24:
            out += b"\xb8" + struct.pack("<I", rnd.choice((rnd.randrange(256), rnd.getrandbits(32))))
        else:
            out += rnd.choice(ops)
    return bytes(out[:size])


def sz_unpacked(data, method=LZMA2, dict_size=1 << 20):
    """What the one folder of an archive made here unpacks to (its header as it is)."""
    size = struct.unpack_from("<Q", data, 12)[0]
    lz = {"id": lzma.FILTER_LZMA1 if method == LZMA1 else lzma.FILTER_LZMA2, "dict_size": dict_size}
    filters = [{"id": lzma.FILTER_X86}, lz] if method == BCJ_LZMA2 else [lz]
    return lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=filters).decompress(data[32:32 + size])


class SevenZipTests(SearchCase):
    """7z archives in pieces (rebuild_7z.c): the header, found by its CRC-32 a whole
    number of blocks from the archive's start, says where each folder's packed stream
    lies and what it unpacks to. Each is unpacked from the start, a piece at a time: past
    a break, the piece that carries it on is the one whose bytes unpack without error to
    where an LZMA2 chunk ends exactly (or, with LZMA, for 16 KiB), and the CRC-32 of every
    file in it proves the joins. The pieces are tried by a decoder made for this, whose
    state is copied at each break."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.files = [seven_zip(project(91)), seven_zip(project(92), solid=False, packed_header=False),
                     seven_zip([("bin/tool.exe", program(93)), ("bin/README.txt", log_text(random.Random(94), 60000))],
                               method=BCJ_LZMA2)]
        cls.counts = [4, 4, 2]

    def scan(self, formats=("7z",), **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where, counts):
        """Each archive back byte for byte, from the pieces it lay in, every join proven
        by the CRC-32s of the files in it."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for data, pieces, count in zip(files, where, counts):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], "7z")
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.7z")
            self.assertEqual(entry["format"], self.index["7z"])
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (len(runs(pieces)) - 1, 0))
            self.assertEqual((info["entries"], info["entries_total"]), (count, count))
            self.assertTrue(info["to_end"])
            self.assertNotIn("blank", info)
        return rebuilt

    def test_archives_in_pieces_are_joined_back(self):
        # Solid with its header packed, as 7-Zip writes one; a folder for each file with
        # the header as it is; and a program, packed with BCJ before LZMA2. Pieces of 16
        # to 64 KiB, with other data between them or with none.
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out(self.files, seed=95, gap=gap, blocks=(4, 8, 16))
                finished = self.scan()
                self.check(self.files, where, self.counts)
                stats = finished["rebuilt"]["7z"]
                self.assertEqual((stats["files"], stats["partial"], stats["missed"]), (3, 0, 0))
                self.assertEqual(stats["joins"], sum(len(runs(p)) - 1 for p in where))
                self.assertEqual(stats["proven"], stats["joins"])

    def test_a_big_archive(self):
        # 3 MB of files with a 16 MiB dictionary, as 7-Zip's usual setting packs them. At
        # one break (seed 2001) the right piece unpacks less far than a wrong one; at the
        # last (seed 2002) the photo's end is stored as it is, which only its CRC-32
        # checks.
        files = [seven_zip(project(99, size=3000000), dict_size=16 << 20)]
        for seed in (2001, 2002):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=(4, 8, 16, 32))
                self.scan()
                self.check(files, where, [4])

    def test_lzma_archives(self):
        # LZMA, as older 7-Zip packs: no chunks, so a piece is taken once 16 KiB of it
        # unpack without error, and the CRC-32s prove it at the end.
        files = [seven_zip(notes(96), method=LZMA1), seven_zip(notes(97, size=300000), method=LZMA1, solid=False)]
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out(files, seed=98, gap=gap, blocks=(2, 3, 4, 6))
                self.scan()
                self.check(files, where, [2, 2])

    def test_small_blocks(self):
        # 512-byte blocks, pieces of 16 to 64 KiB: eight times as many places a break
        # may be, so text and a program here (in a photo wrong pieces unpack so far that
        # the time allowed runs out first: see the test below).
        files = [seven_zip(notes(12)), self.files[2]]
        for seed in (13, 16):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=(32, 64, 128), block=512)
                self.scan(blocksize=512)
                self.check(files, where, [2, 2])

    def test_pieces_too_small_to_tell_are_never_joined_wrong(self):
        # Several breaks in one LZMA2 chunk, or in data stored as it is (a zip in a 7z):
        # a wrong piece may unpack as far as the right one before its error, and only
        # the CRC-32s can tell. What is rebuilt may be in part, but what it says checks
        # out does.
        files = self.files + [seven_zip([("backup/photos.zip", random.Random(5).randbytes(300000)),
                                         ("notes/log.txt", log_text(random.Random(6), 200000))])]
        for seed, blocks, block in ((21, (2, 3, 4, 6), 4096), (22, (8, 16, 32, 64), 512)):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=blocks, block=block)
                self.scan(blocksize=block)
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                saved = self.save(list(rebuilt.values()))
                for data, pieces in zip(files, where):
                    entry = rebuilt.get(pieces[0][0])
                    if entry is None:
                        continue
                    info = entry["rebuilt"]
                    if info["to_end"] or info["proven"]:
                        self.assertEqual(saved[entry["id"]], data)
                    else:
                        self.assertLess(info["entries"], info["entries_total"])

    def test_a_lost_piece_is_left_blank(self):
        # A folder for each file: past a lost piece, the folder it was in can't be
        # unpacked, and is left blank from the block it went wrong in; the folders after
        # it start where the header says, and are followed from there.
        data = self.files[1]
        count = blocks_of(data, 99, (2, 3, 4))
        lost = count // 3
        where = self.lay_out([data], seed=99, blocks=(2, 3, 4), lost={(0, lost)})
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        entry = rebuilt[0]
        info = entry["rebuilt"]
        self.assertFalse(info["to_end"])
        self.assertEqual(info["proven"], 0)
        self.assertEqual(info["entries_total"], 4)
        self.assertIn(info["entries"], (2, 3))
        self.assertGreaterEqual(info["blank"], where[0][lost][1])
        self.assertTrue(any(run[0] == -1 for run in entry["runs"]))
        back = self.save(rebuilt)[entry["id"]]
        self.assertEqual(len(back), len(data))
        lost_from = sum(length for _, length in where[0][:lost])
        lost_to = lost_from + where[0][lost][1]
        self.assertEqual(back[lost_from:lost_to], b" " * (lost_to - lost_from))
        self.assertTrue(all(back[i] == 0x20 for i in range(len(data)) if back[i] != data[i]))
        stats = finished["rebuilt"]["7z"]
        self.assertEqual((stats["files"], stats["partial"]), (0, 1))

    def test_a_changed_byte_is_never_behind_a_proven_join(self):
        # A bit of the second piece's first byte changed: what it unpacks to goes wrong
        # there, or at the latest at the CRC-32 of the file it is in.
        for k, data in enumerate(self.files):
            with self.subTest(archive=k):
                self.new_search()
                where = self.lay_out([data], seed=79, blocks=(2, 3, 4))
                at = where[0][1][0]
                with open(self.image, "r+b") as f:
                    f.seek(at)
                    byte = f.read(1)[0]
                    f.seek(at)
                    f.write(bytes([byte ^ 0x01]))
                finished = self.scan()
                for e in (e for e in self.listed() if "rebuilt" in e):
                    self.assertEqual(e["rebuilt"]["proven"], 0)
                    self.assertFalse(e["rebuilt"]["to_end"])
                    self.assertLess(e["rebuilt"]["entries"], e["rebuilt"]["entries_total"])
                stats = finished["rebuilt"]["7z"]
                self.assertEqual((stats["broken"], stats["files"], stats["proven"]), (1, 0, 0))

    def test_a_whole_archive_is_photorecs(self):
        data = self.files[0]
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(4).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        listed = self.listed()
        self.assertEqual([e for e in listed if "rebuilt" in e], [])
        self.assertEqual([e["size"] for e in listed if e["runs"][0][0] == MIB], [len(data)])
        stats = finished["rebuilt"]["7z"]
        self.assertEqual((stats["found"], stats["missed"], stats["broken"], stats["files"]), (1, 0, 0, 0))

    @unittest.skipUnless(shutil.which("bsdtar"), "needs bsdtar")
    def test_the_archives_made_here_are_7z(self):
        # What libarchive reads them as: the files in them, unchanged.
        for k, (data, files) in enumerate(((self.files[0], project(91)), (self.files[1], project(92)))):
            with self.subTest(archive=k):
                path = os.path.join(self.out, "a.7z")
                with open(path, "wb") as f:
                    f.write(data)
                for name, content in files:
                    got = subprocess.run(["bsdtar", "-xOf", path, name], check=True, capture_output=True).stdout
                    self.assertEqual(got, content, name)
        self.assertEqual(sz_unpacked(seven_zip([("a", b"x" * 5000)], packed_header=False)), b"x" * 5000)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.files[0]], seed=86)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("7z", finished["rebuilt"])


# ---- RAR, from libarchive's test archives and stored ones made here -------------------------

RAR_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rar")
RAR5_SIGNATURE = b"Rar!\x1a\x07\x01\x00"
RAR4_SIGNATURE = b"Rar!\x1a\x07\x00"
# the end-of-archive headers WinRAR writes, and Salvor after an archive cut short
RAR5_END = bytes.fromhex("1d77565103050400")
RAR4_END = bytes.fromhex("c43d7b00400700")


def rar_fixture(name):
    with open(os.path.join(RAR_DIR, name), "rb") as f:
        return f.read()


def rar_vint(n):
    out = bytearray()
    while True:
        b = n & 0x7f
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def rar_read_vint(b, i):
    x = shift = 0
    while True:
        c = b[i]
        i += 1
        x |= (c & 0x7f) << shift
        shift += 7
        if not c & 0x80:
            return x, i


def rar_headers(data):
    """The headers of a RAR 4 or RAR 5 archive, in order: dicts with kind (main, file,
    service, end, other), at, size (the header's), data (bytes after it) and, for files
    and services, dir, crc (has a CRC-32), stored, split (before, after), encrypted."""
    out = []
    if data.startswith(RAR5_SIGNATURE):
        i = 8
        while i < len(data):
            size, j = rar_read_vint(data, i + 4)
            total = j - i + size
            k = j
            kind, k = rar_read_vint(data, k)
            flags, k = rar_read_vint(data, k)
            extra = length = 0
            if flags & 1:
                extra, k = rar_read_vint(data, k)
            if flags & 2:
                length, k = rar_read_vint(data, k)
            h = {"kind": {1: "main", 2: "file", 3: "service", 5: "end"}.get(kind, "other"), "at": i, "size": total,
                 "data": length}
            if kind in (2, 3):
                file_flags, k = rar_read_vint(data, k)
                for _ in range(2):
                    _, k = rar_read_vint(data, k)
                k += 4 if file_flags & 2 else 0
                k += 4 if file_flags & 4 else 0
                info, k = rar_read_vint(data, k)
                h.update(dir=bool(file_flags & 1), crc=bool(file_flags & 4), stored=(info >> 7) & 7 == 0,
                         split=(bool(flags & 8), bool(flags & 0x10)),
                         encrypted=extra > 0 and data[i + total - extra + 1] == 1)
            out.append(h)
            i += total + length
            if kind == 5:
                break
    else:
        i = 7
        while i < len(data):
            kind, flags, size = struct.unpack_from("<BHH", data, i + 2)
            h = {"kind": {0x73: "main", 0x74: "file", 0x7a: "service", 0x7b: "end"}.get(kind, "other"), "at": i,
                 "size": size, "data": 0}
            if kind in (0x74, 0x7a):
                h["data"] = struct.unpack_from("<I", data, i + 7)[0]
                h.update(dir=kind == 0x74 and flags & 0xe0 == 0xe0, crc=True, stored=data[i + 25] == 0x30,
                         split=(bool(flags & 1), bool(flags & 2)), encrypted=bool(flags & 4))
            elif flags & 0x8000:
                h["data"] = struct.unpack_from("<I", data, i + 7)[0]
            out.append(h)
            i += size + h["data"]
            if kind == 0x7b:
                break
    return out


def rar_length(data):
    """Where an archive ends: after its end header (a volume can have padding after it)."""
    end = rar_headers(data)[-1]
    return end["at"] + end["size"]


def clipped(pieces, length):
    """The pieces of a file, up to length."""
    out = []
    at = 0
    for offset, n in pieces:
        if at < length:
            out.append((offset, min(n, length - at)))
        at += n
    return out


def rar_files(data):
    """The files an archive holds (folders aren't counted), as Salvor counts them."""
    return sum(1 for h in rar_headers(data) if h["kind"] == "file" and not h["dir"])


def rar_checkable(h, unpacks=True):
    """Whether a break in this file's data can be placed: its CRC-32 is of its packed data
    (a part going on in the next volume), or of data stored as it is, or of what it
    unpacks to (with libarchive)."""
    if h["kind"] != "file" or h["dir"] or not h["crc"] or h["encrypted"]:
        return False
    before, after = h["split"]
    return after or (not before and (h["stored"] or unpacks))


def rar_unchecked(data, unpacks=True):
    """The files of an archive nothing can check against a CRC-32: kept as they lie."""
    return sum(1 for h in rar_headers(data) if h["kind"] == "file" and not h["dir"] and not rar_checkable(h, unpacks))


def rar_cuts(data, block, seed, unpacks=True, every=1):
    """Block boundaries (from the archive's start) to cut it at: one in the data of every
    every-th file whose break can be placed, so no file has more than one."""
    rnd = random.Random(seed)
    cuts = []
    files = [h for h in rar_headers(data) if rar_checkable(h, unpacks)]
    for n, h in enumerate(files):
        if n % every:
            continue
        start = h["at"] + h["size"]
        end = start + h["data"]
        first = (start + block - 1) // block * block
        places = list(range(first, end, block))
        if places:
            cuts.append(rnd.choice(places))
    return cuts


def rar_stored(files, v5=True, encrypted=()):
    """An archive of files stored as they are, written as WinRAR writes one; the files
    named in encrypted are marked so (their data isn't)."""
    out = bytearray(RAR5_SIGNATURE if v5 else RAR4_SIGNATURE)
    if v5:
        def header(body):
            size = rar_vint(len(body))
            return struct.pack("<I", zlib.crc32(size + body)) + size + body
        out += header(rar_vint(1) + rar_vint(0) + rar_vint(0))
        for name, content in files:
            raw = name.encode()
            extra = b""
            if name in encrypted:
                # an encryption record: version 0, no flags, KDF count 15, salt, IV
                record = rar_vint(1) + rar_vint(0) + rar_vint(0) + bytes([15]) + bytes(16) + bytes(16)
                extra = rar_vint(len(record)) + record
            flags = 0x02 | (0x01 if extra else 0)
            body = rar_vint(2) + rar_vint(flags) + (rar_vint(len(extra)) if extra else b"") + rar_vint(len(content))
            body += rar_vint(0x04) + rar_vint(len(content)) + rar_vint(0x20) + struct.pack("<I", zlib.crc32(content))
            body += rar_vint(0) + rar_vint(0) + rar_vint(len(raw)) + raw + extra
            out += header(body) + content
        out += RAR5_END
    else:
        def header(kind, flags, rest):
            body = struct.pack("<BHH", kind, flags, 5 + 2 + len(rest)) + rest
            return struct.pack("<H", zlib.crc32(body) & 0xffff) + body
        out += header(0x73, 0, bytes(6))
        for name, content in files:
            raw = name.replace("/", "\\").encode()
            flags = 0x8000 | (0x04 if name in encrypted else 0)
            rest = struct.pack("<IIBIIBBHI", len(content), len(content), 2, zlib.crc32(content), 0x5C216000, 20, 0x30,
                               len(raw), 0x20) + raw
            out += header(0x74, flags, rest) + content
        out += RAR4_END
    return bytes(out)


class RarTests(SearchCase):
    """RAR archives in pieces (rebuild_rar.c): followed header by header from the
    signature; where the next header isn't where the last piece puts it, the piece found
    by that header carries the archive on, and the break is the block of the file's data
    before it with which the file checks out against its CRC-32 (data stored as it is, or
    a volume's part, checked here; packed data unpacked by libarchive). The archives are
    libarchive's own test archives and stored ones made here; each is cut at one block
    boundary in the data of a file, at most, since that is what is followed."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        engine = Engine()
        try:
            cls.unpacks = engine.hello["libraries"].get("archive", "none") != "none"
        finally:
            engine.close()
        rnd = random.Random(31)
        cls.stored5 = rar_stored([("notes/report.xml", xml_part(rnd, 120000, words(rnd))),
                                  ("logs/app.log", log_text(rnd, 60000)), ("photos/owl.jpg", photo("owl.jpg")),
                                  ("empty.txt", b""), ("bin/tool.exe", program(32, 80000))])
        cls.stored4 = rar_stored([("notes/report.xml", xml_part(rnd, 90000, words(rnd))),
                                  ("logs/app.log", log_text(rnd, 70000)), ("bin/tool.exe", program(33, 60000))],
                                 v5=False)

    def scan(self, formats=("rar",), **options):
        return super().scan(formats=formats, **options)

    def lay_out_cut(self, archives, cuts, seed, gap=True, block=BLOCK, lost=()):
        """Each archive cut at its cuts, the pieces of all of them shuffled over an image of
        other data, at block boundaries; with gap, other data between every two. The
        pieces numbered in lost (archive, piece) aren't written. Returns, for each archive,
        where its pieces are: [(offset, length), ...]."""
        rnd = random.Random(seed)
        pieces = []
        for p, (data, at) in enumerate(zip(archives, cuts)):
            edges = [0] + sorted(at) + [len(data)]
            for k in range(len(edges) - 1):
                pieces.append((p, k, data[edges[k]:edges[k + 1]]))
        rnd.shuffle(pieces)
        blank_image(self.image, 16 * MIB)
        where = [dict() for _ in archives]
        at = MIB
        with open(self.image, "r+b") as f:
            f.write(rnd.randbytes(16 * MIB))
            for p, k, chunk in pieces:
                if gap:
                    at += rnd.randint(1, 4) * block
                where[p][k] = (at, len(chunk))
                if (p, k) not in lost:
                    f.seek(at)
                    f.write(chunk)
                at += (len(chunk) + block - 1) // block * block
        return [[w[k] for k in sorted(w)] for w in where]

    def check(self, archives, where):
        """Each archive back byte for byte (to its end header), from the pieces it lay in,
        every join proven by a file's CRC-32. One whose pieces happen to lie one after the
        other, in order, is whole: PhotoRec's, or listed here as it is when PhotoRec kept
        it at another size."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        broken = [p[0][0] for p in where if len(runs(p)) > 1]
        self.assertEqual(sorted(set(rebuilt) & set(broken)), sorted(broken))
        self.assertLessEqual(set(rebuilt), set(p[0][0] for p in where))
        saved = self.save(list(rebuilt.values()))
        for data, pieces in zip(archives, where):
            entry = rebuilt.get(pieces[0][0])
            data = data[:rar_length(data)]
            pieces = clipped(pieces, len(data))
            if entry is None:
                continue
            self.assertEqual(entry["ext"], "rar")
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.rar")
            self.assertEqual(entry["format"], self.index["rar"])
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (len(runs(pieces)) - 1, 0))
            self.assertEqual((info["entries"], info["entries_total"]), (rar_files(data), rar_files(data)))
            self.assertEqual(info["unchecked"], rar_unchecked(data, self.unpacks))
            self.assertTrue(info["to_end"])
        return rebuilt

    def run_cut(self, archives, block, seed, gap=True, every=1):
        cuts = [rar_cuts(data, block, seed + k, self.unpacks, every) for k, data in enumerate(archives)]
        for data, at in zip(archives, cuts):
            self.assertTrue(at, "an archive with no place to cut it")
        where = self.lay_out_cut(archives, cuts, seed, gap=gap, block=block)
        finished = self.scan(blocksize=block)
        rebuilt = self.check(archives, where)
        stats = finished["rebuilt"]["rar"]
        broken = sum(1 for p in where if len(runs(p)) > 1)
        whole = [p[0][0] for p in where if len(runs(p)) == 1]
        self.assertEqual((stats["found"], stats["files"], stats["partial"]), (len(archives), broken, 0))
        self.assertEqual(stats["missed"], sum(1 for at in whole if at in rebuilt))
        self.assertEqual(stats["joins"], sum(len(runs(p)) - 1 for p in where))
        self.assertEqual(stats["proven"], stats["joins"])
        self.assertEqual(stats["unchecked"], sum(e["rebuilt"]["unchecked"] for e in self.listed() if "rebuilt" in e))
        return finished

    def test_stored_archives_in_pieces_are_joined_back(self):
        # RAR 5 and RAR 4 archives of files stored as they are, made here: a break in
        # each file's data, the files' own CRC-32s checking each, with other data between
        # the pieces or none.
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                self.run_cut([self.stored5, self.stored4], BLOCK, seed=41, gap=gap)

    @unittest.skipUnless(shutil.which("bsdtar"), "needs bsdtar")
    def test_the_archives_made_here_are_rar(self):
        # What libarchive reads them as: the files in them, unchanged.
        rnd = random.Random(31)
        files = [("notes/report.xml", xml_part(rnd, 120000, words(rnd))), ("logs/app.log", log_text(rnd, 60000))]
        for v5 in (True, False):
            with self.subTest(v5=v5):
                path = os.path.join(self.out, "a.rar")
                with open(path, "wb") as f:
                    f.write(rar_stored(files, v5=v5))
                for name, content in files:
                    got = subprocess.run(["bsdtar", "-xOf", path, name], check=True, capture_output=True).stdout
                    self.assertEqual(got, content, name)

    def test_packed_archives_in_pieces_are_joined_back(self):
        # libarchive's: a program packed with RAR 5, and with RAR 4; RAR 4's text in
        # several LZSS blocks; files, folders and a link at RAR 4's normal setting.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        archives = [rar_fixture(n) for n in ("test_read_format_rar5_arm.rar", "test_read_format_rar_filter.rar",
                                             "test_read_format_rar_multi_lzss_blocks.rar",
                                             "test_read_format_rar_compress_normal.rar")]
        for gap, seed in ((True, 51), (False, 52)):
            with self.subTest(gap=gap):
                self.new_search()
                self.run_cut(archives, BLOCK, seed=seed, gap=gap)

    def test_small_blocks(self):
        # 512-byte blocks: RAR 5 archives of several small packed files, of a folder and
        # files, of stored files; RAR 4 at its best setting.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        archives = [rar_fixture(n) for n in ("test_read_format_rar5_multiple_files.rar",
                                             "test_read_format_rar5_win32.rar",
                                             "test_read_format_rar5_stored_manyfiles.rar",
                                             "test_read_format_rar_compress_best.rar")]
        for seed in (61, 62):
            with self.subTest(seed=seed):
                self.new_search()
                self.run_cut(archives, 512, seed=seed)

    def test_solid_archives(self):
        # Solid: each file unpacked with the files before it, through the pieces found.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        archives = [rar_fixture(n) for n in ("test_read_format_rar5_solid.rar",
                                             "test_read_format_rar5_multiple_files_solid.rar")]
        self.run_cut(archives, 512, seed=71)

    def test_volumes(self):
        # A volume's part of a file that goes on in the next carries the CRC-32 of its
        # own packed data. RAR 5's first and a middle volume, RAR 4's first stored and
        # packed ones, the second stored one (its second file goes on), and the last
        # packed one (the files after its first are whole in it, unpacked from it alone).
        names = ["test_read_format_rar5_multiarchive.part01.rar", "test_read_format_rar5_multiarchive.part02.rar",
                 "test_rar_multivolume_uncompressed_files.part01.rar",
                 "test_rar_multivolume_uncompressed_files.part02.rar"]
        if self.unpacks:
            names += ["test_read_format_rar_multivolume.part0001.rar", "test_read_format_rar_multivolume.part0004.rar"]
        self.run_cut([rar_fixture(n) for n in names], 512, seed=81)

    def test_a_volumes_last_part_of_a_file_isnt_followed(self):
        # The last part of a file split over volumes carries the CRC-32 of the whole
        # file, so a break in it can't be placed: the archive stops before that file,
        # which is its first here, so nothing is listed.
        data = rar_fixture("test_read_format_rar5_multiarchive.part08.rar")
        first = rar_headers(data)[1]
        start = first["at"] + first["size"]
        where = self.lay_out_cut([data], [[(start // 512 + 4) * 512]], seed=82, block=512)
        finished = self.scan(blocksize=512)
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        stats = finished["rebuilt"]["rar"]
        self.assertEqual((stats["found"], stats["broken"], stats["joins"]), (1, 1, 0))
        self.assertTrue(where)

    def test_a_lost_piece_cuts_the_archive_short(self):
        # The piece after the third file's break is lost: the archive keeps its first two
        # files and the third's header is where it ends, with an end header after them.
        for v5, data in ((True, self.stored5), (False, self.stored4)):
            with self.subTest(v5=v5):
                self.new_search()
                cuts = rar_cuts(data, BLOCK, 91)
                where = self.lay_out_cut([data], [cuts], seed=91, lost={(0, 3)})
                finished = self.scan()
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual(len(rebuilt), 1, rebuilt)
                entry = rebuilt[0]
                info = entry["rebuilt"]
                self.assertFalse(info["to_end"])
                self.assertNotIn("entries_total", info)
                self.assertEqual((info["proven"], info["entries"], info["unchecked"]), (2, 2, 0))
                files = [h for h in rar_headers(data) if rar_checkable(h)]
                kept = data[:files[2]["at"]] + (RAR5_END if v5 else RAR4_END)
                back = self.save(rebuilt)[entry["id"]]
                self.assertEqual(back, kept)
                self.assertEqual(entry["size"], len(kept))
                stats = finished["rebuilt"]["rar"]
                self.assertEqual((stats["files"], stats["partial"], stats["joins"]), (0, 1, 2))
                if shutil.which("bsdtar"):
                    path = os.path.join(self.out, "back.rar")
                    with open(path, "wb") as f:
                        f.write(back)
                    names = subprocess.run(["bsdtar", "-tf", path], check=True, capture_output=True,
                                           text=True).stdout.split()
                    self.assertEqual(names, ["notes/report.xml", "logs/app.log"])
                self.assertTrue(where)

    def test_a_packed_file_before_a_lost_piece_is_kept(self):
        # libarchive reads on past a packed file's data before it says the file unpacks.
        # The first file lies whole in the first piece and the piece after is lost; the
        # piece ends in the next file's data or in its header (RAR 5's solid). The
        # archive is cut short before that file, and opens with the files before it,
        # solid or not.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        for name in ("test_read_format_rar5_multiple_files.rar", "test_read_format_rar5_multiple_files_solid.rar",
                     "test_read_format_rar5_solid.rar", "test_read_format_rar_compress_normal.rar",
                     "test_read_format_rar_compress_best.rar"):
            with self.subTest(archive=name):
                self.new_search()
                data = rar_fixture(name)
                headers = rar_headers(data)
                first = next(h for h in headers if h["kind"] == "file")
                cut = (first["at"] + first["size"] + first["data"] + 511) // 512 * 512
                stop = next(h for h in headers if h["at"] + h["size"] + h["data"] > cut)
                self.assertEqual(stop["kind"], "file")
                kept = data[:stop["at"]] + (RAR5_END if data.startswith(RAR5_SIGNATURE) else RAR4_END)
                self.lay_out_cut([data], [[cut]], seed=95, block=512, lost={(0, 1)})
                finished = self.scan(blocksize=512)
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual(len(rebuilt), 1, rebuilt)
                entry = rebuilt[0]
                info = entry["rebuilt"]
                self.assertFalse(info["to_end"])
                self.assertEqual((info["entries"], info["unchecked"]), (rar_files(kept), 0))
                back = self.save(rebuilt)[entry["id"]]
                self.assertEqual(back, kept)
                self.assertEqual(finished["rebuilt"]["rar"]["partial"], 1)
                if shutil.which("bsdtar"):
                    path = os.path.join(self.out, "back.rar")
                    with open(path, "wb") as f:
                        f.write(back)
                    names = subprocess.run(["bsdtar", "-tf", path], check=True, capture_output=True, text=True,
                                           timeout=60).stdout.splitlines()
                    self.assertEqual(len(names), sum(1 for h in rar_headers(kept) if h["kind"] == "file"), names)
                    subprocess.run(["bsdtar", "-xOf", path], check=True, capture_output=True, timeout=60)

    def test_a_changed_byte_is_never_behind_a_proven_join(self):
        # A bit of the second piece's first byte changed. Deflate's codes often fall back
        # in step a few letters on, and the XML still reads right: the piece is joined,
        # but the CRC-32 at the end comes out wrong, so the file isn't listed; or, cut
        # short before its end, it is listed in part with its joins only likely.
        for data, ext in self.files:
            with self.subTest(ext=ext):
                self.new_search()
                where = self.lay_out([data], seed=79, blocks=(2, 3, 4))
                at = where[0][1][0]
                with open(self.image, "r+b") as f:
                    f.seek(at)
                    byte = f.read(1)[0]
                    f.seek(at)
                    f.write(bytes([byte ^ 0x01]))
                finished = self.scan()
                for e in (e for e in self.listed() if "rebuilt" in e):
                    self.assertEqual(e["rebuilt"]["proven"], 0)
                    self.assertFalse(e["rebuilt"]["to_end"])
                archives = finished["rebuilt"]["archives"]
                self.assertEqual((archives["broken"], archives["files"], archives["proven"]), (1, 0, 0))

    def test_whole_files_photorec_cut_wrong_are_listed_at_their_size(self):
        # PhotoRec takes a gzip file's size from its first block only: one that runs past
        # it is cut at the next file PhotoRec finds. Each is listed again at its size;
        # one that ends in its first block is PhotoRec's already.
        rnd = random.Random(81)
        two = gz(log_text(rnd, 90000), name="a.log") + gz(log_text(rnd, 60000), name="b.log")
        files = [(gz(log_text(rnd, 300000), name="app.log"), "gz"), (tarball(82), "tar.gz"),
                 (tarball(83, form=tarfile.GNU_FORMAT, size=120000), "tar.gz"), (two, "gz")]
        small = gz(b"short note\n" * 40)
        self.assertLess(len(small), 512)
        blank_image(self.image, 16 * MIB)
        starts = []
        with open(self.image, "r+b") as f:
            f.write(rnd.randbytes(16 * MIB))
            at = MIB
            for data, _ in files + [(small, "gz")]:
                f.seek(at)
                f.write(data)
                starts.append(at)
                at += (len(data) // BLOCK + 3) * BLOCK
        finished = self.scan()
        listed = {e["runs"][0][0]: e for e in self.listed()}
        rebuilt = {at: e for at, e in listed.items() if "rebuilt" in e}
        self.assertEqual(sorted(rebuilt), starts[:-1])
        saved = self.save(list(rebuilt.values()))
        for (data, ext), at in zip(files, starts):
            entry = rebuilt[at]
            self.assertEqual(entry["ext"], ext)
            self.assertEqual(entry["runs"], [[at, len(data)]])
            self.assertEqual(saved[entry["id"]], data)
            self.assertEqual(entry["time"], GZ_DATE)
            self.assertIn("replaces", entry)
            self.assertEqual((entry["rebuilt"]["pieces"], entry["rebuilt"]["proven"]), (1, 0))
            self.assertTrue(entry["rebuilt"]["to_end"])
        self.assertEqual(listed[starts[-1]]["size"], len(small))
        archives = finished["rebuilt"]["archives"]
        self.assertEqual((archives["found"], archives["missed"], archives["broken"], archives["files"]), (5, 4, 0, 0))

    def test_plain_text_in_pieces_is_left_to_photorec(self):
        # Random bytes unpacked by codes made for text read as text: nothing turns a wrong
        # piece down for 2 to 30 KiB, so a gzipped log in pieces isn't joined.
        data = gz(log_text(random.Random(84), 400000), name="app.log")
        self.lay_out([data], seed=85, blocks=(2, 3, 4))
        finished = self.scan()
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        archives = finished["rebuilt"]["archives"]
        self.assertEqual((archives["broken"], archives["files"], archives["partial"]), (1, 0, 0))

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.files[0][0]], seed=86)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("archives", finished["rebuilt"])


# ---- SQLite databases ---------------------------------------------------------------------

def database(seed, rows=1500, page_size=4096, index=False, long_rows=0, deleted=None):
    """A database as an app keeps one: a table of notes, some too long for one page (the
    rest of each on overflow pages) when long_rows, an index on their titles when index,
    and the rows numbered in deleted (first, last) taken out again (their pages then on the
    free list), made by SQLite itself."""
    rnd = random.Random(seed)
    vocabulary = words(rnd)
    folder = tempfile.mkdtemp(prefix="salvor-db-")
    try:
        path = os.path.join(folder, "notes.sqlite")
        con = sqlite3.connect(path)
        con.execute(f"PRAGMA page_size={page_size}")
        con.execute("CREATE TABLE notes(id INTEGER PRIMARY KEY, title TEXT, body TEXT, made REAL)")
        if index:
            con.execute("CREATE INDEX notes_by_title ON notes(title)")
        for i in range(rows):
            title = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(2, 6)))
            body = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(5, 60)))
            con.execute("INSERT INTO notes(title, body, made) VALUES (?, ?, ?)", (title, body, 1.7e9 + i * 37.5))
        for i in range(long_rows):
            body = " ".join(rnd.choice(vocabulary) for _ in range(rnd.randint(1500, 3000)))
            con.execute("UPDATE notes SET body = ? WHERE id = ?", (body, rnd.randint(1, rows)))
        if deleted:
            con.execute("DELETE FROM notes WHERE id BETWEEN ? AND ?", deleted)
        con.commit()
        con.close()
        with open(path, "rb") as f:
            return f.read()
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def page_size(data):
    """A database's page size, from its header."""
    size = struct.unpack_from(">H", data, 16)[0]
    return 65536 if size == 1 else size


def rows_of(data):
    """The notes a database holds, read by SQLite: what an app would see."""
    folder = tempfile.mkdtemp(prefix="salvor-db-")
    try:
        path = os.path.join(folder, "back.sqlite")
        with open(path, "wb") as f:
            f.write(data)
        con = sqlite3.connect(path)
        try:
            check = con.execute("PRAGMA integrity_check").fetchall()
            rows = con.execute("SELECT id, title, body, made FROM notes ORDER BY id").fetchall()
        finally:
            con.close()
        return check, rows
    finally:
        shutil.rmtree(folder, ignore_errors=True)


class DatabaseTests(SearchCase):
    """SQLite databases in pieces (rebuild_sqlite.c): each laid out from its header, the
    piece after a break found by the rows its pages must hold, as the pages that name them
    say, among the table pages in the space. Joins are likely: no checksum proves them,
    and a database is called consistent only when every page in use is there, each is
    what the page naming it says, and each index has as many rows as its table.
    Not found: a piece holding only the end of one page and the start of the next (pages
    bigger than a block), and the last page of a long row's overflow chain alone in its
    piece (nothing names where it lies). Two copies of one database are flagged, not
    told apart."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.files = [database(81, rows=1500, long_rows=12), database(82, rows=2500, index=True)]

    def scan(self, formats=("sqlite",), **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where):
        """Each database back byte for byte, from the pieces it lay in, and SQLite reads it."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for data, pieces in zip(files, where):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], "sqlite")
            self.assertEqual(entry["format"], self.index["sqlite"])
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (0, len(runs(pieces)) - 1))
            self.assertEqual(info["pages"], info["pages_total"])
            self.assertEqual(info["pages_total"], len(data) // page_size(data))
            self.assertTrue(info["consistent"])
            self.assertNotIn("blank", info)
            check, rows = rows_of(saved[entry["id"]])
            self.assertEqual(check, [("ok",)])
            self.assertEqual(rows, rows_of(data)[1])
        return rebuilt

    def test_databases_in_pieces_are_joined_back(self):
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out(self.files, seed=85, gap=gap, blocks=(2, 3, 4, 6))
                finished = self.scan()
                self.check(self.files, where)
                databases = finished["rebuilt"]["databases"]
                self.assertEqual((databases["files"], databases["partial"], databases["missed"]), (2, 0, 0))
                self.assertEqual(databases["joins"], sum(len(runs(p)) - 1 for p in where))

    def test_small_and_large_pages(self):
        # 1 KiB pages, four to a block, in trees three deep; 8 KiB pages, each over two
        # blocks, in pieces of whole pages (a piece holding the end of one page and the
        # start of the next has no page whole to check it by).
        small = [database(95, rows=900, page_size=1024, index=True),
                 database(96, rows=700, page_size=1024, long_rows=5)]
        large = [database(97, rows=2000, page_size=8192, index=True, long_rows=8)]
        for files, blocks, seed in ((small, (2, 3, 4, 6), 1), (large, (2, 4, 6), 0)):
            with self.subTest(page_size=page_size(files[0])):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=blocks)
                finished = self.scan()
                self.check(files, where)
                self.assertEqual(finished["rebuilt"]["databases"]["files"], len(files))

    def test_a_lost_piece_is_left_blank(self):
        # What a lost piece held is left blank (spaces when saved), and so are pages only
        # it named: nothing else is put in its place, though pages of the other database
        # fit there, and that one comes back whole. Not every page of the first is there,
        # so it isn't called consistent.
        for seed in (85, 1):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(self.files, seed=seed, blocks=(2, 3, 4, 6), lost={(1, 20)})
                finished = self.scan()
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                self.assertEqual(len(rebuilt), 2, sorted(rebuilt))
                saved = self.save(list(rebuilt.values()))
                whole = rebuilt[where[0][0][0]]
                self.assertTrue(whole["rebuilt"]["consistent"])
                self.assertEqual(saved[whole["id"]], self.files[0])
                data = self.files[1]
                entry = rebuilt[where[1][0][0]]
                info = entry["rebuilt"]
                self.assertFalse(info["consistent"])
                self.assertLess(info["pages"], info["pages_total"])
                self.assertGreaterEqual(info["blank"], where[1][20][1])
                self.assertTrue(any(run[0] == -1 for run in entry["runs"]))
                back = saved[entry["id"]]
                self.assertEqual(len(back), len(data))
                lost_from = sum(length for _, length in where[1][:20])
                lost_to = lost_from + where[1][20][1]
                self.assertEqual(back[lost_from:lost_to], b" " * (lost_to - lost_from))
                self.assertTrue(all(back[i] == 0x20 for i in range(len(data)) if back[i] != data[i]))
                databases = finished["rebuilt"]["databases"]
                self.assertEqual((databases["files"], databases["partial"]), (1, 1))

    def test_deleted_rows_pages_are_left_out(self):
        # Pages freed by deleted rows hold nothing anyone reads: the free list is followed,
        # but the pages it lists needn't be found. Every row left is back, and SQLite finds
        # nothing wrong.
        data = database(93, rows=2000, deleted=(300, 900))
        where = self.lay_out([data], seed=0, blocks=(2, 3, 4, 6))
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        info = rebuilt[0]["rebuilt"]
        self.assertEqual(rebuilt[0]["runs"][0][0], where[0][0][0])
        self.assertTrue(info["consistent"])
        self.assertEqual(info["pages"], info["pages_total"])
        self.assertLess(info["pages_total"], len(data) // BLOCK)
        check, rows = rows_of(self.save(rebuilt)[rebuilt[0]["id"]])
        self.assertEqual(check, [("ok",)])
        self.assertEqual(rows, rows_of(data)[1])
        self.assertEqual(finished["rebuilt"]["databases"]["files"], 1)

    def test_copies_of_one_database_are_never_called_consistent_wrongly(self):
        # Two copies of one database, before and after rows were added: each one's pages
        # fit the other's in the same places. Each is put together from pieces of both,
        # and called consistent only if it came back exactly.
        files = [database(91, rows=1200, index=True), database(91, rows=1300, index=True)]
        for seed in (0, 1):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=(2, 3, 4, 6))
                finished = self.scan()
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                saved = self.save(list(rebuilt.values()))
                consistent = 0
                for data, pieces in zip(files, where):
                    entry = rebuilt.get(pieces[0][0])
                    if entry is not None and entry["rebuilt"]["consistent"]:
                        self.assertEqual(saved[entry["id"]], data)
                        consistent += 1
                self.assertEqual(finished["rebuilt"]["databases"]["files"], consistent)

    def test_a_whole_database_is_photorecs(self):
        data = self.files[1]
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(4).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        listed = self.listed()
        self.assertEqual([e for e in listed if "rebuilt" in e], [])
        self.assertEqual([e["size"] for e in listed if e["runs"][0][0] == MIB], [len(data)])
        databases = finished["rebuilt"]["databases"]
        self.assertEqual((databases["found"], databases["missed"], databases["broken"], databases["files"]), (1, 0, 0, 0))

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.files[0]], seed=86)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("databases", finished["rebuilt"])


# ---- 7z archives --------------------------------------------------------------------------

SZ_DATE = calendar.timegm((2024, 6, 7, 8, 9, 10, 0, 0, 0))
LZMA2, LZMA1, BCJ_LZMA2 = "lzma2", "lzma", "bcj+lzma2"


def sz_number(n):
    """A number as 7z writes one: the first byte's high bits say how many bytes follow."""
    extra = 0
    while extra < 8 and n >= 1 << (7 * (extra + 1)):
        extra += 1
    if extra == 8:
        return b"\xff" + n.to_bytes(8, "little")
    first = ((0xFF << (8 - extra)) & 0xFF) | (n >> (8 * extra))
    return bytes([first]) + (n & ((1 << (8 * extra)) - 1)).to_bytes(extra, "little")


def sz_coders(method, dict_size):
    """The coders of a folder, first to last as 7-Zip lists them: (id, properties)."""
    if method == LZMA1:
        return [(b"\x03\x01\x01", bytes([(2 * 5 + 0) * 9 + 3]) + dict_size.to_bytes(4, "little"))]
    prop = next(p for p in range(41) if (2 | (p & 1)) << (p // 2 + 11) >= dict_size)
    if method == LZMA2:
        return [(b"\x21", bytes([prop]))]
    return [(b"\x21", bytes([prop])), (b"\x03\x03\x01\x03", b"")]


def sz_pack(method, data, dict_size, preset=6):
    lz = {"id": lzma.FILTER_LZMA1 if method == LZMA1 else lzma.FILTER_LZMA2, "preset": preset, "dict_size": dict_size}
    filters = [{"id": lzma.FILTER_X86}, lz] if method == BCJ_LZMA2 else [lz]
    return lzma.compress(data, format=lzma.FORMAT_RAW, filters=filters)


def sz_folder(method, dict_size):
    coders = sz_coders(method, dict_size)
    out = sz_number(len(coders))
    for cid, props in coders:
        out += bytes([len(cid) | (0x20 if props else 0)]) + cid
        if props:
            out += sz_number(len(props)) + props
    if len(coders) == 2:
        out += sz_number(1) + sz_number(0)   # BCJ's input (in 1) is LZMA2's output (out 0)
    return out


def sz_streams(pack_pos, packed, folders, sizes, crcs, sub=None):
    """Streams info: where the packed streams lie and how big they are, each folder's
    coders, what they unpack to and its CRC-32; with sub, the files in each folder."""
    digests = lambda values: b"\x0a\x01" + b"".join(struct.pack("<I", v) for v in values)
    out = (b"\x06" + sz_number(pack_pos) + sz_number(len(packed)) + b"\x09"
           + b"".join(sz_number(n) for n in packed) + b"\x00")
    out += b"\x07\x0b" + sz_number(len(folders)) + b"\x00" + b"".join(sz_folder(m, d) for m, d in folders)
    out += b"\x0c" + b"".join(sz_number(n) for n in sizes)
    if crcs:
        out += digests(crcs)
    out += b"\x00"
    if sub is not None:
        counts, file_sizes, file_crcs = sub
        out += b"\x08"
        if any(c != 1 for c in counts):
            out += b"\x0d" + b"".join(sz_number(c) for c in counts)
        if file_sizes:
            out += b"\x09" + b"".join(sz_number(n) for n in file_sizes)
        if file_crcs:
            out += digests(file_crcs)
        out += b"\x00"
    return out + b"\x00"


def seven_zip(files, method=LZMA2, solid=True, packed_header=True, dict_size=1 << 20, mtime=SZ_DATE):
    """files ([(name, bytes)]) in a 7z archive as 7-Zip writes one: in one folder (solid)
    or one each, its header packed with LZMA after them (as 7-Zip does) or as it is."""
    groups = [files] if solid else [[f] for f in files]
    packed, folders, sizes, crcs = [], [], [], []
    counts, file_sizes, file_crcs = [], [], []
    for group in groups:
        data = b"".join(d for _, d in group)
        packed.append(sz_pack(method, data, dict_size))
        folders.append((method, dict_size))
        sizes += [len(data)] * len(sz_coders(method, dict_size))
        crcs.append(zlib.crc32(data))
        counts.append(len(group))
        file_sizes += [len(d) for _, d in group[:-1]]
        file_crcs += [zlib.crc32(d) for _, d in group]
    one_each = all(c == 1 for c in counts)
    names = b"".join(n.encode("utf-16-le") + b"\0\0" for n, _ in files)
    ticks = (mtime + 11644473600) * 10000000
    times = b"\x01\x00" + b"".join(struct.pack("<Q", ticks + k * 10000000) for k in range(len(files)))
    header = (b"\x01\x04" + sz_streams(0, [len(p) for p in packed], folders, sizes, crcs if one_each else [],
                                       (counts, file_sizes, [] if one_each else file_crcs))
              + b"\x05" + sz_number(len(files)) + b"\x11" + sz_number(len(names) + 1) + b"\0" + names
              + b"\x14" + sz_number(len(times)) + times + b"\x00\x00")
    body = b"".join(packed)
    if packed_header:
        hp = sz_pack(LZMA1, header, 1 << 16)
        header = b"\x17" + sz_streams(len(body), [len(hp)], [(LZMA1, 1 << 16)], [len(header)], [zlib.crc32(header)])
        body += hp
    start = struct.pack("<QQI", len(body), len(header), zlib.crc32(header))
    return b"7z\xbc\xaf\x27\x1c\x00\x04" + struct.pack("<I", zlib.crc32(start)) + start + body + header


def project(seed, size=750000):
    """A folder as someone keeps one: notes, a log, a drawing and a photo."""
    rnd = random.Random(seed)
    return [("notes/report.xml", xml_part(rnd, size * 8 // 15, words(rnd))),
            ("logs/app.log", log_text(rnd, size * 4 // 15)), ("drawings/plan.svg", svg_xml(rnd, size // 5)),
            ("photos/owl.jpg", photo("owl.jpg"))]


def notes(seed, size=400000):
    """Text only: notes and a log, which every way of packing them checks closely."""
    rnd = random.Random(seed)
    return [("notes/report.xml", xml_part(rnd, size, words(rnd))), ("logs/app.log", log_text(rnd, size // 2))]


def program(seed, size=500000):
    """Machine code, roughly as a compiler leaves it: short instructions, constants, and
    calls (E8 and a 32-bit distance) to functions near them, which BCJ makes absolute."""
    rnd = random.Random(seed)
    ops = [bytes.fromhex(h) for h in ("55", "4889e5", "4883ec20", "c3", "31c0", "8b4508", "89c7", "0f1f4000",
                                      "488b45f8", "4c89e7", "85c0", "7405", "eb0e", "5d", "41544155")]
    functions = [0]
    out = bytearray()
    while len(out) < size:
        roll = rnd.random()
        if roll < 0.04:
            functions.append(len(out))
        if roll < 0.16:
            out += b"\xe8" + struct.pack("<i", rnd.choice(functions[-60:]) - (len(out) + 5))
        elif roll < 0.24:
            out += b"\xb8" + struct.pack("<I", rnd.choice((rnd.randrange(256), rnd.getrandbits(32))))
        else:
            out += rnd.choice(ops)
    return bytes(out[:size])


def sz_unpacked(data, method=LZMA2, dict_size=1 << 20):
    """What the one folder of an archive made here unpacks to (its header as it is)."""
    size = struct.unpack_from("<Q", data, 12)[0]
    lz = {"id": lzma.FILTER_LZMA1 if method == LZMA1 else lzma.FILTER_LZMA2, "dict_size": dict_size}
    filters = [{"id": lzma.FILTER_X86}, lz] if method == BCJ_LZMA2 else [lz]
    return lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=filters).decompress(data[32:32 + size])


class SevenZipTests(SearchCase):
    """7z archives in pieces (rebuild_7z.c): the header, found by its CRC-32 a whole
    number of blocks from the archive's start, says where each folder's packed stream
    lies and what it unpacks to. Each is unpacked from the start, a piece at a time: past
    a break, the piece that carries it on is the one whose bytes unpack without error to
    where an LZMA2 chunk ends exactly (or, with LZMA, for 16 KiB), and the CRC-32 of every
    file in it proves the joins. The pieces are tried by a decoder made for this, whose
    state is copied at each break."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.files = [seven_zip(project(91)), seven_zip(project(92), solid=False, packed_header=False),
                     seven_zip([("bin/tool.exe", program(93)), ("bin/README.txt", log_text(random.Random(94), 60000))],
                               method=BCJ_LZMA2)]
        cls.counts = [4, 4, 2]

    def scan(self, formats=("7z",), **options):
        return super().scan(formats=formats, **options)

    def check(self, files, where, counts):
        """Each archive back byte for byte, from the pieces it lay in, every join proven
        by the CRC-32s of the files in it."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        self.assertEqual(len(rebuilt), len(files), sorted(rebuilt))
        saved = self.save(list(rebuilt.values()))
        for data, pieces, count in zip(files, where, counts):
            entry = rebuilt[pieces[0][0]]
            self.assertEqual(entry["ext"], "7z")
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.7z")
            self.assertEqual(entry["format"], self.index["7z"])
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (len(runs(pieces)) - 1, 0))
            self.assertEqual((info["entries"], info["entries_total"]), (count, count))
            self.assertTrue(info["to_end"])
            self.assertNotIn("blank", info)
        return rebuilt

    def test_archives_in_pieces_are_joined_back(self):
        # Solid with its header packed, as 7-Zip writes one; a folder for each file with
        # the header as it is; and a program, packed with BCJ before LZMA2. Pieces of 16
        # to 64 KiB, with other data between them or with none.
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out(self.files, seed=95, gap=gap, blocks=(4, 8, 16))
                finished = self.scan()
                self.check(self.files, where, self.counts)
                stats = finished["rebuilt"]["7z"]
                self.assertEqual((stats["files"], stats["partial"], stats["missed"]), (3, 0, 0))
                self.assertEqual(stats["joins"], sum(len(runs(p)) - 1 for p in where))
                self.assertEqual(stats["proven"], stats["joins"])

    def test_a_big_archive(self):
        # 3 MB of files with a 16 MiB dictionary, as 7-Zip's usual setting packs them. At
        # one break (seed 2001) the right piece unpacks less far than a wrong one; at the
        # last (seed 2002) the photo's end is stored as it is, which only its CRC-32
        # checks.
        files = [seven_zip(project(99, size=3000000), dict_size=16 << 20)]
        for seed in (2001, 2002):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=(4, 8, 16, 32))
                self.scan()
                self.check(files, where, [4])

    def test_lzma_archives(self):
        # LZMA, as older 7-Zip packs: no chunks, so a piece is taken once 16 KiB of it
        # unpack without error, and the CRC-32s prove it at the end.
        files = [seven_zip(notes(96), method=LZMA1), seven_zip(notes(97, size=300000), method=LZMA1, solid=False)]
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                where = self.lay_out(files, seed=98, gap=gap, blocks=(2, 3, 4, 6))
                self.scan()
                self.check(files, where, [2, 2])

    def test_small_blocks(self):
        # 512-byte blocks, pieces of 16 to 64 KiB: eight times as many places a break
        # may be, so text and a program here (in a photo wrong pieces unpack so far that
        # the time allowed runs out first: see the test below).
        files = [seven_zip(notes(12)), self.files[2]]
        for seed in (13, 16):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=(32, 64, 128), block=512)
                self.scan(blocksize=512)
                self.check(files, where, [2, 2])

    def test_pieces_too_small_to_tell_are_never_joined_wrong(self):
        # Several breaks in one LZMA2 chunk, or in data stored as it is (a zip in a 7z):
        # a wrong piece may unpack as far as the right one before its error, and only
        # the CRC-32s can tell. What is rebuilt may be in part, but what it says checks
        # out does.
        files = self.files + [seven_zip([("backup/photos.zip", random.Random(5).randbytes(300000)),
                                         ("notes/log.txt", log_text(random.Random(6), 200000))])]
        for seed, blocks, block in ((21, (2, 3, 4, 6), 4096), (22, (8, 16, 32, 64), 512)):
            with self.subTest(seed=seed):
                self.new_search()
                where = self.lay_out(files, seed=seed, blocks=blocks, block=block)
                self.scan(blocksize=block)
                rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
                saved = self.save(list(rebuilt.values()))
                for data, pieces in zip(files, where):
                    entry = rebuilt.get(pieces[0][0])
                    if entry is None:
                        continue
                    info = entry["rebuilt"]
                    if info["to_end"] or info["proven"]:
                        self.assertEqual(saved[entry["id"]], data)
                    else:
                        self.assertLess(info["entries"], info["entries_total"])

    def test_a_lost_piece_is_left_blank(self):
        # A folder for each file: past a lost piece, the folder it was in can't be
        # unpacked, and is left blank from the block it went wrong in; the folders after
        # it start where the header says, and are followed from there.
        data = self.files[1]
        count = blocks_of(data, 99, (2, 3, 4))
        lost = count // 3
        where = self.lay_out([data], seed=99, blocks=(2, 3, 4), lost={(0, lost)})
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual(len(rebuilt), 1, rebuilt)
        entry = rebuilt[0]
        info = entry["rebuilt"]
        self.assertFalse(info["to_end"])
        self.assertEqual(info["proven"], 0)
        self.assertEqual(info["entries_total"], 4)
        self.assertIn(info["entries"], (2, 3))
        self.assertGreaterEqual(info["blank"], where[0][lost][1])
        self.assertTrue(any(run[0] == -1 for run in entry["runs"]))
        back = self.save(rebuilt)[entry["id"]]
        self.assertEqual(len(back), len(data))
        lost_from = sum(length for _, length in where[0][:lost])
        lost_to = lost_from + where[0][lost][1]
        self.assertEqual(back[lost_from:lost_to], b" " * (lost_to - lost_from))
        self.assertTrue(all(back[i] == 0x20 for i in range(len(data)) if back[i] != data[i]))
        stats = finished["rebuilt"]["7z"]
        self.assertEqual((stats["files"], stats["partial"]), (0, 1))

    def test_a_changed_byte_is_never_behind_a_proven_join(self):
        # A bit of the second piece's first byte changed: what it unpacks to goes wrong
        # there, or at the latest at the CRC-32 of the file it is in.
        for k, data in enumerate(self.files):
            with self.subTest(archive=k):
                self.new_search()
                where = self.lay_out([data], seed=79, blocks=(2, 3, 4))
                at = where[0][1][0]
                with open(self.image, "r+b") as f:
                    f.seek(at)
                    byte = f.read(1)[0]
                    f.seek(at)
                    f.write(bytes([byte ^ 0x01]))
                finished = self.scan()
                for e in (e for e in self.listed() if "rebuilt" in e):
                    self.assertEqual(e["rebuilt"]["proven"], 0)
                    self.assertFalse(e["rebuilt"]["to_end"])
                    self.assertLess(e["rebuilt"]["entries"], e["rebuilt"]["entries_total"])
                stats = finished["rebuilt"]["7z"]
                self.assertEqual((stats["broken"], stats["files"], stats["proven"]), (1, 0, 0))

    def test_a_whole_archive_is_photorecs(self):
        data = self.files[0]
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(4).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        listed = self.listed()
        self.assertEqual([e for e in listed if "rebuilt" in e], [])
        self.assertEqual([e["size"] for e in listed if e["runs"][0][0] == MIB], [len(data)])
        stats = finished["rebuilt"]["7z"]
        self.assertEqual((stats["found"], stats["missed"], stats["broken"], stats["files"]), (1, 0, 0, 0))

    @unittest.skipUnless(shutil.which("bsdtar"), "needs bsdtar")
    def test_the_archives_made_here_are_7z(self):
        # What libarchive reads them as: the files in them, unchanged.
        for k, (data, files) in enumerate(((self.files[0], project(91)), (self.files[1], project(92)))):
            with self.subTest(archive=k):
                path = os.path.join(self.out, "a.7z")
                with open(path, "wb") as f:
                    f.write(data)
                for name, content in files:
                    got = subprocess.run(["bsdtar", "-xOf", path, name], check=True, capture_output=True).stdout
                    self.assertEqual(got, content, name)
        self.assertEqual(sz_unpacked(seven_zip([("a", b"x" * 5000)], packed_header=False)), b"x" * 5000)

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out([self.files[0]], seed=86)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("7z", finished["rebuilt"])


# ---- RAR, from libarchive's test archives and stored ones made here -------------------------

RAR_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "rar")
RAR5_SIGNATURE = b"Rar!\x1a\x07\x01\x00"
RAR4_SIGNATURE = b"Rar!\x1a\x07\x00"
# the end-of-archive headers WinRAR writes, and Salvor after an archive cut short
RAR5_END = bytes.fromhex("1d77565103050400")
RAR4_END = bytes.fromhex("c43d7b00400700")


def rar_fixture(name):
    with open(os.path.join(RAR_DIR, name), "rb") as f:
        return f.read()


def rar_vint(n):
    out = bytearray()
    while True:
        b = n & 0x7f
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def rar_read_vint(b, i):
    x = shift = 0
    while True:
        c = b[i]
        i += 1
        x |= (c & 0x7f) << shift
        shift += 7
        if not c & 0x80:
            return x, i


def rar_headers(data):
    """The headers of a RAR 4 or RAR 5 archive, in order: dicts with kind (main, file,
    service, end, other), at, size (the header's), data (bytes after it) and, for files
    and services, dir, crc (has a CRC-32), stored, split (before, after), encrypted."""
    out = []
    if data.startswith(RAR5_SIGNATURE):
        i = 8
        while i < len(data):
            size, j = rar_read_vint(data, i + 4)
            total = j - i + size
            k = j
            kind, k = rar_read_vint(data, k)
            flags, k = rar_read_vint(data, k)
            extra = length = 0
            if flags & 1:
                extra, k = rar_read_vint(data, k)
            if flags & 2:
                length, k = rar_read_vint(data, k)
            h = {"kind": {1: "main", 2: "file", 3: "service", 5: "end"}.get(kind, "other"), "at": i, "size": total,
                 "data": length}
            if kind in (2, 3):
                file_flags, k = rar_read_vint(data, k)
                for _ in range(2):
                    _, k = rar_read_vint(data, k)
                k += 4 if file_flags & 2 else 0
                k += 4 if file_flags & 4 else 0
                info, k = rar_read_vint(data, k)
                h.update(dir=bool(file_flags & 1), crc=bool(file_flags & 4), stored=(info >> 7) & 7 == 0,
                         split=(bool(flags & 8), bool(flags & 0x10)),
                         encrypted=extra > 0 and data[i + total - extra + 1] == 1)
            out.append(h)
            i += total + length
            if kind == 5:
                break
    else:
        i = 7
        while i < len(data):
            kind, flags, size = struct.unpack_from("<BHH", data, i + 2)
            h = {"kind": {0x73: "main", 0x74: "file", 0x7a: "service", 0x7b: "end"}.get(kind, "other"), "at": i,
                 "size": size, "data": 0}
            if kind in (0x74, 0x7a):
                h["data"] = struct.unpack_from("<I", data, i + 7)[0]
                h.update(dir=kind == 0x74 and flags & 0xe0 == 0xe0, crc=True, stored=data[i + 25] == 0x30,
                         split=(bool(flags & 1), bool(flags & 2)), encrypted=bool(flags & 4))
            elif flags & 0x8000:
                h["data"] = struct.unpack_from("<I", data, i + 7)[0]
            out.append(h)
            i += size + h["data"]
            if kind == 0x7b:
                break
    return out


def rar_length(data):
    """Where an archive ends: after its end header (a volume can have padding after it)."""
    end = rar_headers(data)[-1]
    return end["at"] + end["size"]


def clipped(pieces, length):
    """The pieces of a file, up to length."""
    out = []
    at = 0
    for offset, n in pieces:
        if at < length:
            out.append((offset, min(n, length - at)))
        at += n
    return out


def rar_files(data):
    """The files an archive holds (folders aren't counted), as Salvor counts them."""
    return sum(1 for h in rar_headers(data) if h["kind"] == "file" and not h["dir"])


def rar_checkable(h, unpacks=True):
    """Whether a break in this file's data can be placed: its CRC-32 is of its packed data
    (a part going on in the next volume), or of data stored as it is, or of what it
    unpacks to (with libarchive)."""
    if h["kind"] != "file" or h["dir"] or not h["crc"] or h["encrypted"]:
        return False
    before, after = h["split"]
    return after or (not before and (h["stored"] or unpacks))


def rar_unchecked(data, unpacks=True):
    """The files of an archive nothing can check against a CRC-32: kept as they lie."""
    return sum(1 for h in rar_headers(data) if h["kind"] == "file" and not h["dir"] and not rar_checkable(h, unpacks))


def rar_cuts(data, block, seed, unpacks=True, every=1):
    """Block boundaries (from the archive's start) to cut it at: one in the data of every
    every-th file whose break can be placed, so no file has more than one."""
    rnd = random.Random(seed)
    cuts = []
    files = [h for h in rar_headers(data) if rar_checkable(h, unpacks)]
    for n, h in enumerate(files):
        if n % every:
            continue
        start = h["at"] + h["size"]
        end = start + h["data"]
        first = (start + block - 1) // block * block
        places = list(range(first, end, block))
        if places:
            cuts.append(rnd.choice(places))
    return cuts


def rar_stored(files, v5=True, encrypted=()):
    """An archive of files stored as they are, written as WinRAR writes one; the files
    named in encrypted are marked so (their data isn't)."""
    out = bytearray(RAR5_SIGNATURE if v5 else RAR4_SIGNATURE)
    if v5:
        def header(body):
            size = rar_vint(len(body))
            return struct.pack("<I", zlib.crc32(size + body)) + size + body
        out += header(rar_vint(1) + rar_vint(0) + rar_vint(0))
        for name, content in files:
            raw = name.encode()
            extra = b""
            if name in encrypted:
                # an encryption record: version 0, no flags, KDF count 15, salt, IV
                record = rar_vint(1) + rar_vint(0) + rar_vint(0) + bytes([15]) + bytes(16) + bytes(16)
                extra = rar_vint(len(record)) + record
            flags = 0x02 | (0x01 if extra else 0)
            body = rar_vint(2) + rar_vint(flags) + (rar_vint(len(extra)) if extra else b"") + rar_vint(len(content))
            body += rar_vint(0x04) + rar_vint(len(content)) + rar_vint(0x20) + struct.pack("<I", zlib.crc32(content))
            body += rar_vint(0) + rar_vint(0) + rar_vint(len(raw)) + raw + extra
            out += header(body) + content
        out += RAR5_END
    else:
        def header(kind, flags, rest):
            body = struct.pack("<BHH", kind, flags, 5 + 2 + len(rest)) + rest
            return struct.pack("<H", zlib.crc32(body) & 0xffff) + body
        out += header(0x73, 0, bytes(6))
        for name, content in files:
            raw = name.replace("/", "\\").encode()
            flags = 0x8000 | (0x04 if name in encrypted else 0)
            rest = struct.pack("<IIBIIBBHI", len(content), len(content), 2, zlib.crc32(content), 0x5C216000, 20, 0x30,
                               len(raw), 0x20) + raw
            out += header(0x74, flags, rest) + content
        out += RAR4_END
    return bytes(out)


class RarTests(SearchCase):
    """RAR archives in pieces (rebuild_rar.c): followed header by header from the
    signature; where the next header isn't where the last piece puts it, the piece found
    by that header carries the archive on, and the break is the block of the file's data
    before it with which the file checks out against its CRC-32 (data stored as it is, or
    a volume's part, checked here; packed data unpacked by libarchive). The archives are
    libarchive's own test archives and stored ones made here; each is cut at one block
    boundary in the data of a file, at most, since that is what is followed."""

    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        engine = Engine()
        try:
            cls.unpacks = engine.hello["libraries"].get("archive", "none") != "none"
        finally:
            engine.close()
        rnd = random.Random(31)
        cls.stored5 = rar_stored([("notes/report.xml", xml_part(rnd, 120000, words(rnd))),
                                  ("logs/app.log", log_text(rnd, 60000)), ("photos/owl.jpg", photo("owl.jpg")),
                                  ("empty.txt", b""), ("bin/tool.exe", program(32, 80000))])
        cls.stored4 = rar_stored([("notes/report.xml", xml_part(rnd, 90000, words(rnd))),
                                  ("logs/app.log", log_text(rnd, 70000)), ("bin/tool.exe", program(33, 60000))],
                                 v5=False)

    def scan(self, formats=("rar",), **options):
        return super().scan(formats=formats, **options)

    def lay_out_cut(self, archives, cuts, seed, gap=True, block=BLOCK, lost=()):
        """Each archive cut at its cuts, the pieces of all of them shuffled over an image of
        other data, at block boundaries; with gap, other data between every two. The
        pieces numbered in lost (archive, piece) aren't written. Returns, for each archive,
        where its pieces are: [(offset, length), ...]."""
        rnd = random.Random(seed)
        pieces = []
        for p, (data, at) in enumerate(zip(archives, cuts)):
            edges = [0] + sorted(at) + [len(data)]
            for k in range(len(edges) - 1):
                pieces.append((p, k, data[edges[k]:edges[k + 1]]))
        rnd.shuffle(pieces)
        blank_image(self.image, 16 * MIB)
        where = [dict() for _ in archives]
        at = MIB
        with open(self.image, "r+b") as f:
            f.write(rnd.randbytes(16 * MIB))
            for p, k, chunk in pieces:
                if gap:
                    at += rnd.randint(1, 4) * block
                where[p][k] = (at, len(chunk))
                if (p, k) not in lost:
                    f.seek(at)
                    f.write(chunk)
                at += (len(chunk) + block - 1) // block * block
        return [[w[k] for k in sorted(w)] for w in where]

    def check(self, archives, where):
        """Each archive back byte for byte (to its end header), from the pieces it lay in,
        every join proven by a file's CRC-32. One whose pieces happen to lie one after the
        other, in order, is whole: PhotoRec's, or listed here as it is when PhotoRec kept
        it at another size."""
        rebuilt = {e["runs"][0][0]: e for e in self.listed() if "rebuilt" in e}
        broken = [p[0][0] for p in where if len(runs(p)) > 1]
        self.assertEqual(sorted(set(rebuilt) & set(broken)), sorted(broken))
        self.assertLessEqual(set(rebuilt), set(p[0][0] for p in where))
        saved = self.save(list(rebuilt.values()))
        for data, pieces in zip(archives, where):
            entry = rebuilt.get(pieces[0][0])
            data = data[:rar_length(data)]
            pieces = clipped(pieces, len(data))
            if entry is None:
                continue
            self.assertEqual(entry["ext"], "rar")
            self.assertEqual(entry["name"], f"r{pieces[0][0] // 512}.rar")
            self.assertEqual(entry["format"], self.index["rar"])
            self.assertEqual(entry["runs"], runs(pieces))
            self.assertEqual(saved[entry["id"]], data)
            info = entry["rebuilt"]
            self.assertEqual((info["proven"], info["likely"]), (len(runs(pieces)) - 1, 0))
            self.assertEqual((info["entries"], info["entries_total"]), (rar_files(data), rar_files(data)))
            self.assertEqual(info["unchecked"], rar_unchecked(data, self.unpacks))
            self.assertTrue(info["to_end"])
        return rebuilt

    def run_cut(self, archives, block, seed, gap=True, every=1):
        cuts = [rar_cuts(data, block, seed + k, self.unpacks, every) for k, data in enumerate(archives)]
        for data, at in zip(archives, cuts):
            self.assertTrue(at, "an archive with no place to cut it")
        where = self.lay_out_cut(archives, cuts, seed, gap=gap, block=block)
        finished = self.scan(blocksize=block)
        rebuilt = self.check(archives, where)
        stats = finished["rebuilt"]["rar"]
        broken = sum(1 for p in where if len(runs(p)) > 1)
        whole = [p[0][0] for p in where if len(runs(p)) == 1]
        self.assertEqual((stats["found"], stats["files"], stats["partial"]), (len(archives), broken, 0))
        self.assertEqual(stats["missed"], sum(1 for at in whole if at in rebuilt))
        self.assertEqual(stats["joins"], sum(len(runs(p)) - 1 for p in where))
        self.assertEqual(stats["proven"], stats["joins"])
        self.assertEqual(stats["unchecked"], sum(e["rebuilt"]["unchecked"] for e in self.listed() if "rebuilt" in e))
        return finished

    def test_stored_archives_in_pieces_are_joined_back(self):
        # RAR 5 and RAR 4 archives of files stored as they are, made here: a break in
        # each file's data, the files' own CRC-32s checking each, with other data between
        # the pieces or none.
        for gap in (True, False):
            with self.subTest(gap=gap):
                self.new_search()
                self.run_cut([self.stored5, self.stored4], BLOCK, seed=41, gap=gap)

    @unittest.skipUnless(shutil.which("bsdtar"), "needs bsdtar")
    def test_the_archives_made_here_are_rar(self):
        # What libarchive reads them as: the files in them, unchanged.
        rnd = random.Random(31)
        files = [("notes/report.xml", xml_part(rnd, 120000, words(rnd))), ("logs/app.log", log_text(rnd, 60000))]
        for v5 in (True, False):
            with self.subTest(v5=v5):
                path = os.path.join(self.out, "a.rar")
                with open(path, "wb") as f:
                    f.write(rar_stored(files, v5=v5))
                for name, content in files:
                    got = subprocess.run(["bsdtar", "-xOf", path, name], check=True, capture_output=True).stdout
                    self.assertEqual(got, content, name)

    def test_packed_archives_in_pieces_are_joined_back(self):
        # libarchive's: a program packed with RAR 5, and with RAR 4; RAR 4's text in
        # several LZSS blocks; files, folders and a link at RAR 4's normal setting.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        archives = [rar_fixture(n) for n in ("test_read_format_rar5_arm.rar", "test_read_format_rar_filter.rar",
                                             "test_read_format_rar_multi_lzss_blocks.rar",
                                             "test_read_format_rar_compress_normal.rar")]
        for gap, seed in ((True, 51), (False, 52)):
            with self.subTest(gap=gap):
                self.new_search()
                self.run_cut(archives, BLOCK, seed=seed, gap=gap)

    def test_small_blocks(self):
        # 512-byte blocks: RAR 5 archives of several small packed files, of a folder and
        # files, of stored files; RAR 4 at its best setting.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        archives = [rar_fixture(n) for n in ("test_read_format_rar5_multiple_files.rar",
                                             "test_read_format_rar5_win32.rar",
                                             "test_read_format_rar5_stored_manyfiles.rar",
                                             "test_read_format_rar_compress_best.rar")]
        for seed in (61, 62):
            with self.subTest(seed=seed):
                self.new_search()
                self.run_cut(archives, 512, seed=seed)

    def test_solid_archives(self):
        # Solid: each file unpacked with the files before it, through the pieces found.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        archives = [rar_fixture(n) for n in ("test_read_format_rar5_solid.rar",
                                             "test_read_format_rar5_multiple_files_solid.rar")]
        self.run_cut(archives, 512, seed=71)

    def test_volumes(self):
        # A volume's part of a file that goes on in the next carries the CRC-32 of its
        # own packed data. RAR 5's first and a middle volume, RAR 4's first stored and
        # packed ones, the second stored one (its second file goes on), and the last
        # packed one (the files after its first are whole in it, unpacked from it alone).
        names = ["test_read_format_rar5_multiarchive.part01.rar", "test_read_format_rar5_multiarchive.part02.rar",
                 "test_rar_multivolume_uncompressed_files.part01.rar",
                 "test_rar_multivolume_uncompressed_files.part02.rar"]
        if self.unpacks:
            names += ["test_read_format_rar_multivolume.part0001.rar", "test_read_format_rar_multivolume.part0004.rar"]
        self.run_cut([rar_fixture(n) for n in names], 512, seed=81)

    def test_a_volumes_last_part_of_a_file_isnt_followed(self):
        # The last part of a file split over volumes carries the CRC-32 of the whole
        # file, so a break in it can't be placed: the archive stops before that file,
        # which is its first here, so nothing is listed.
        data = rar_fixture("test_read_format_rar5_multiarchive.part08.rar")
        first = rar_headers(data)[1]
        start = first["at"] + first["size"]
        where = self.lay_out_cut([data], [[(start // 512 + 4) * 512]], seed=82, block=512)
        finished = self.scan(blocksize=512)
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        stats = finished["rebuilt"]["rar"]
        self.assertEqual((stats["found"], stats["broken"], stats["joins"]), (1, 1, 0))
        self.assertTrue(where)

    def test_a_lost_piece_cuts_the_archive_short(self):
        # The piece after the third file's break is lost: the archive keeps its first two
        # files and the third's header is where it ends, with an end header after them.
        for v5, data in ((True, self.stored5), (False, self.stored4)):
            with self.subTest(v5=v5):
                self.new_search()
                cuts = rar_cuts(data, BLOCK, 91)
                where = self.lay_out_cut([data], [cuts], seed=91, lost={(0, 3)})
                finished = self.scan()
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual(len(rebuilt), 1, rebuilt)
                entry = rebuilt[0]
                info = entry["rebuilt"]
                self.assertFalse(info["to_end"])
                self.assertNotIn("entries_total", info)
                self.assertEqual((info["proven"], info["entries"], info["unchecked"]), (2, 2, 0))
                files = [h for h in rar_headers(data) if rar_checkable(h)]
                kept = data[:files[2]["at"]] + (RAR5_END if v5 else RAR4_END)
                back = self.save(rebuilt)[entry["id"]]
                self.assertEqual(back, kept)
                self.assertEqual(entry["size"], len(kept))
                stats = finished["rebuilt"]["rar"]
                self.assertEqual((stats["files"], stats["partial"], stats["joins"]), (0, 1, 2))
                if shutil.which("bsdtar"):
                    path = os.path.join(self.out, "back.rar")
                    with open(path, "wb") as f:
                        f.write(back)
                    names = subprocess.run(["bsdtar", "-tf", path], check=True, capture_output=True,
                                           text=True).stdout.split()
                    self.assertEqual(names, ["notes/report.xml", "logs/app.log"])
                self.assertTrue(where)

    def test_a_packed_file_before_a_lost_piece_is_kept(self):
        # libarchive reads on past a packed file's data before it says the file unpacks.
        # The first file lies whole in the first piece and the piece after the second
        # file's break is lost: the archive is cut short after the first file, which
        # checks out and opens, solid or not.
        if not self.unpacks:
            self.skipTest("built without libarchive")
        for name in ("test_read_format_rar5_multiple_files.rar", "test_read_format_rar5_multiple_files_solid.rar"):
            with self.subTest(archive=name):
                self.new_search()
                data = rar_fixture(name)
                files = [h for h in rar_headers(data) if h["kind"] == "file"]
                second = files[1]["at"] + files[1]["size"]
                self.assertTrue(second < 512 < second + files[1]["data"])
                self.lay_out_cut([data], [[512]], seed=95, block=512, lost={(0, 1)})
                finished = self.scan(blocksize=512)
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual(len(rebuilt), 1, rebuilt)
                entry = rebuilt[0]
                info = entry["rebuilt"]
                self.assertFalse(info["to_end"])
                self.assertEqual((info["entries"], info["unchecked"]), (1, 0))
                kept = data[:files[1]["at"]] + RAR5_END
                back = self.save(rebuilt)[entry["id"]]
                self.assertEqual(back, kept)
                self.assertEqual(finished["rebuilt"]["rar"]["partial"], 1)
                if shutil.which("bsdtar"):
                    path = os.path.join(self.out, "back.rar")
                    with open(path, "wb") as f:
                        f.write(back)
                    names = subprocess.run(["bsdtar", "-tf", path], check=True, capture_output=True, text=True,
                                           timeout=60).stdout.split()
                    self.assertEqual(len(names), 1, names)
                    subprocess.run(["bsdtar", "-xOf", path], check=True, capture_output=True, timeout=60)

    def test_a_changed_byte_is_never_behind_a_proven_join(self):
        # A bit of the second piece's first byte changed: the file it is in no longer
        # checks out, whichever block the break is put at.
        archives = [self.stored5, self.stored4]
        if self.unpacks:
            archives += [rar_fixture("test_read_format_rar5_arm.rar"),
                         rar_fixture("test_read_format_rar_multi_lzss_blocks.rar")]
        for k, data in enumerate(archives):
            with self.subTest(archive=k):
                self.new_search()
                where = self.lay_out_cut([data], [rar_cuts(data, BLOCK, 101)], seed=101)
                at = where[0][1][0]
                with open(self.image, "r+b") as f:
                    f.seek(at)
                    byte = f.read(1)[0]
                    f.seek(at)
                    f.write(bytes([byte ^ 0x01]))
                finished = self.scan()
                for e in (e for e in self.listed() if "rebuilt" in e):
                    self.assertEqual(e["rebuilt"]["proven"], 0)
                    self.assertFalse(e["rebuilt"]["to_end"])
                stats = finished["rebuilt"]["rar"]
                self.assertEqual((stats["broken"], stats["files"], stats["proven"]), (1, 0, 0))

    def test_encrypted_and_blake2_files_arent_followed(self):
        # A file whose data is encrypted, or which has a BLAKE2 hash and no CRC-32, can't
        # be checked: the archive stops before it.
        rnd = random.Random(111)
        files = [("a.txt", log_text(rnd, 30000)), ("secret.bin", rnd.randbytes(30000)), ("c.txt", log_text(rnd, 9000))]
        for v5 in (True, False):
            with self.subTest(v5=v5):
                self.new_search()
                data = rar_stored(files, v5=v5, encrypted={"secret.bin"})
                headers = [h for h in rar_headers(data) if h["kind"] == "file"]
                self.assertTrue(headers[1]["encrypted"])
                start = headers[1]["at"] + headers[1]["size"]
                self.lay_out_cut([data], [[(start // BLOCK + 2) * BLOCK]], seed=112)
                finished = self.scan()
                rebuilt = [e for e in self.listed() if "rebuilt" in e]
                self.assertEqual([(e["rebuilt"]["entries"], e["rebuilt"]["proven"]) for e in rebuilt], [(1, 0)])
                self.assertEqual(finished["rebuilt"]["rar"]["joins"], 0)
        self.new_search()
        data = rar_fixture("test_read_format_rar5_blake2.rar")
        self.lay_out_cut([data], [[512]], seed=113, block=512)
        finished = self.scan(blocksize=512)
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertEqual((finished["rebuilt"]["rar"]["broken"], finished["rebuilt"]["rar"]["joins"]), (1, 0))

    def test_a_whole_archive_is_photorecs(self):
        # PhotoRec keeps a RAR file up to the end header it looks for: one whole archive
        # of each kind is its, at the right size.
        archives = [self.stored5, rar_fixture("test_read_format_rar_compress_normal.rar")]
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(4).randbytes(4 * MIB))
            for k, data in enumerate(archives):
                f.seek(MIB * (k + 1))
                f.write(data)
        finished = self.scan()
        listed = self.listed()
        self.assertEqual([e for e in listed if "rebuilt" in e], [])
        for k, data in enumerate(archives):
            self.assertEqual([e["size"] for e in listed if e["runs"][0][0] == MIB * (k + 1)], [len(data)])
        stats = finished["rebuilt"]["rar"]
        self.assertEqual((stats["found"], stats["missed"], stats["broken"], stats["files"]), (2, 0, 0, 0))

    def test_a_whole_volume_photorec_missed_is_listed(self):
        # A volume's end header says another follows, so it isn't the one PhotoRec looks
        # for: the whole volume is listed here, as it is.
        data = rar_fixture("test_rar_multivolume_uncompressed_files.part01.rar")
        blank_image(self.image, 4 * MIB)
        with open(self.image, "r+b") as f:
            f.write(random.Random(5).randbytes(4 * MIB))
            f.seek(MIB)
            f.write(data)
        finished = self.scan()
        rebuilt = [e for e in self.listed() if "rebuilt" in e]
        self.assertEqual([(e["runs"], e["size"]) for e in rebuilt], [([[MIB, len(data)]], len(data))])
        self.assertEqual((rebuilt[0]["rebuilt"]["proven"], rebuilt[0]["rebuilt"]["unchecked"]), (0, 0))
        self.assertEqual(self.save(rebuilt)[rebuilt[0]["id"]], data)
        stats = finished["rebuilt"]["rar"]
        self.assertEqual((stats["found"], stats["missed"], stats["files"]), (1, 1, 0))

    def test_only_the_formats_searched_are_rebuilt(self):
        self.lay_out_cut([self.stored5], [rar_cuts(self.stored5, BLOCK, 121)], seed=121)
        finished = self.scan(formats=("jpg",))
        self.assertEqual([e for e in self.listed() if "rebuilt" in e], [])
        self.assertNotIn("rar", finished["rebuilt"])


@unittest.skipUnless(shutil.which("mkfs.vfat"), "needs mkfs.vfat")
class FreeSpaceTests(unittest.TestCase):
    def test_pieces_in_a_filesystems_free_space(self):
        out = tempfile.mkdtemp(prefix="salvor-rebuild-fat-")
        engine = Engine()
        try:
            image = os.path.join(out, "card.img")
            blank_image(image, 48 * MIB)
            subprocess.run(["mkfs.vfat", "-F", "16", "-s", "4", "-n", "CARD", image],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            with open(image, "rb") as f:
                boot = f.read(512)
            sector, _, reserved, fats, root_entries = struct.unpack_from("<HBHBH", boot, 11)
            fat_size = struct.unpack_from("<H", boot, 22)[0]
            data_start = (reserved + fats * fat_size) * sector + root_entries * 32
            video = Video(4)
            pieces = cut(video.data, 13)
            scatter(image, pieces, 13, start=data_start + MIB, base=data_start)
            search = os.path.join(out, "search")
            os.mkdir(search)
            # No block size given: the filesystem's own clusters (2 KiB here).
            reply = engine.call("deep_scan", path=image, destination=search, partition=None, space="free",
                                filesystem="other", save="list", rebuild=True)
            self.assertIn("result", reply, reply)
            finished = engine.until_finished(reply["result"]["job"])
            self.assertEqual(finished["result"], "completed", finished)
            self.assertEqual(finished["rebuilt"]["videos"]["files"], 1, finished["rebuilt"]["videos"])
            self.assertEqual(finished["rebuilt"]["videos"]["proven"], len(pieces) - 1)
        finally:
            engine.close()
            shutil.rmtree(out, ignore_errors=True)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_rebuild.py path/to/salvor-engine")
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
