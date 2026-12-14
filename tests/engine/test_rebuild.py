#!/usr/bin/env python3
"""Rebuild fragmented files (deep_scan's rebuild, docs/research/rebuild-fragmented-files.md):
videos, photos, documents and PDFs in pieces, put back together after PhotoRec's pass.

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
import io
import json
import os
import random
import shutil
import struct
import subprocess
import sys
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
        self.call("hello", protocol=1)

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

    def lay_out(self, files, seed, gap=True, lost=(), blocks=(1, 2, 3), noise=True):
        """Each file cut into pieces of a number of blocks from blocks, the pieces of all
        of them shuffled over an image of other data (random bytes, or zeros without
        noise); with gap, other data between every two pieces. The pieces numbered in
        lost (file, piece) aren't written. Returns, for each file, where its pieces are and
        how long: [(offset, length), ...]."""
        rnd = random.Random(seed)
        pieces = []
        for p, data in enumerate(files):
            at = 0
            k = 0
            while at < len(data):
                n = rnd.choice(blocks) * BLOCK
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
                    at += rnd.randint(1, 4) * BLOCK
                where[p][k] = (at, len(chunk))
                if (p, k) not in lost:
                    f.seek(at)
                    f.write(chunk)
                at += (len(chunk) + BLOCK - 1) // BLOCK * BLOCK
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
