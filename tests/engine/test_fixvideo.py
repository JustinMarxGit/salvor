#!/usr/bin/env python3
"""Fix a video file: fix_video makes a copy of an MKV or WebM video that won't play, or
can't be skipped through, that can: a Duration, a new index (Cues), every Cluster that
holds whole frames, and Segment and Cluster sizes that are known.

    python3 -I tests/engine/test_fixvideo.py path/to/salvor-engine

The videos are made here, byte by byte, as ffmpeg's muxer and browsers write them: raw
16x16 video (V_UNCOMPRESSED, I420) with a keyframe every 1.5 seconds and PCM audio, so
ffmpeg can decode what comes back. Made here: a recording ffmpeg never finished (no
Duration, no index, a Segment of unknown size, its last Cluster cut part-way), a
browser's recording (Clusters of unknown size, no CRC-32), damage in the middle, a piece
without its start, and a finished video that needs nothing. With ffmpeg, a recording
ffmpeg makes itself is cut and fixed too, and the copies are decoded; those checks are
skipped without it.
"""
import json
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ENGINE = None

VIDEO = 1
AUDIO = 2
FRAME = 16 * 16 * 3 // 2      # one I420 frame
SAMPLES = 48000 // 20         # 50 ms of 16-bit mono PCM
UNKNOWN8 = b"\x01\xff\xff\xff\xff\xff\xff\xff"

ID_EBML = 0x1A45DFA3
ID_SEGMENT = 0x18538067
ID_SEEKHEAD = 0x114D9B74
ID_INFO = 0x1549A966
ID_TRACKS = 0x1654AE6B
ID_CUES = 0x1C53BB6B
ID_CLUSTER = 0x1F43B675
ID_VOID = 0xEC
ID_CRC = 0xBF
ID_TIMESTAMP = 0xE7
ID_SIMPLEBLOCK = 0xA3
ID_DURATION = 0x4489
ID_DATE = 0x4461
ID_SEGMENTUID = 0x73A4


# ---- Matroska, written ----------------------------------------------------------------------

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


def void(n):
    """A Void element n bytes long (n >= 9), as ffmpeg reserves room with."""
    return b"\xec" + vint(n - 9, 8) + bytes(n - 9)


class Mkv:
    """seconds of video and sound, a Cluster a second. finished: as ffmpeg leaves a file
    it closed (Segment size, SeekHead, Duration, Cues); otherwise as it leaves one it
    never closed (unknown Segment size, Voids where those go, no Cues). sizes: Clusters
    say how long they are (ffmpeg) or don't (a browser)."""

    def __init__(self, seed=1, seconds=12, crc=True, video=True, finished=False, sizes=True,
                 doctype=b"matroska"):
        rnd = random.Random(seed)
        ebml = element(b"\x1a\x45\xdf\xa3",
                       element(b"\x42\x86", uint(1)) + element(b"\x42\xf7", uint(1)) +
                       element(b"\x42\xf2", uint(4)) + element(b"\x42\xf3", uint(8)) +
                       element(b"\x42\x82", doctype) + element(b"\x42\x87", uint(4)) +
                       element(b"\x42\x85", uint(2)))
        self.duration = seconds * 1000.0
        info_children = (element(b"\x2a\xd7\xb1", uint(1000000)) + element(b"\x73\xa4", rnd.randbytes(16)) +
                         element(b"\x4d\x80", b"salvor-test") + element(b"\x57\x41", b"salvor-test") +
                         element(b"\x44\x61", struct.pack(">q", (seed * 86400 + 3600) * 10 ** 9)))
        if finished:
            info_children += element(b"\x44\x89", struct.pack(">d", self.duration))
        else:
            info_children += void(11)
        info = element(b"\x15\x49\xa9\x66", info_children)
        entries = b""
        if video:
            picture = element(b"\xe0", element(b"\xb0", uint(16)) + element(b"\xba", uint(16)) +
                              element(b"\x2e\xb5\x24", b"I420"))
            entries += element(b"\xae", element(b"\xd7", uint(VIDEO)) + element(b"\x73\xc5", uint(1000 + seed, 8)) +
                               element(b"\x83", uint(1)) + element(b"\x86", b"V_UNCOMPRESSED") +
                               element(b"\x23\xe3\x83", uint(100000000)) + picture)
        sound = element(b"\xe1", element(b"\xb5", struct.pack(">d", 48000.0)) + element(b"\x9f", uint(1)) +
                        element(b"\x62\x64", uint(16)))
        entries += element(b"\xae", element(b"\xd7", uint(AUDIO)) + element(b"\x73\xc5", uint(2000 + seed, 8)) +
                           element(b"\x83", uint(2)) + element(b"\x86", b"A_PCM/INT/LIT") + sound)
        tracks = element(b"\x16\x54\xae\x6b", entries)

        # Each Cluster: its Timestamp, then blocks in time order, video before sound at
        # the same moment. Each block: (offset in the Cluster's body, element, track,
        # time, keyframe, payload).
        bodies = []
        frame = 0
        for second in range(seconds):
            events = []
            for b in range(20):
                events.append((b * 50, 1, AUDIO, rnd.randbytes(SAMPLES * 2), True))
            if video:
                for f in range(10):
                    events.append((f * 100, 0, VIDEO, rnd.randbytes(FRAME), frame % 15 == 0))
                    frame += 1
            events.sort(key=lambda e: (e[0], e[1]))
            body = element(b"\xe7", uint(second * 1000))
            blocks = []
            for rel, _, track, payload, key in events:
                block = element(b"\xa3", bytes([0x80 | track]) + struct.pack(">h", rel) +
                                bytes([0x80 if key else 0]) + payload)
                blocks.append([len(body), block, track, second * 1000 + rel, key, payload])
                body += block
            if crc:
                crc_element = element(b"\xbf", struct.pack("<I", zlib.crc32(body)))
                for b in blocks:
                    b[0] += len(crc_element)
                body = crc_element + body
            bodies.append((second * 1000, body, blocks))

        def seekhead(positions):
            return element(b"\x11\x4d\x9b\x74", b"".join(
                element(b"\x4d\xbb", element(b"\x53\xab", eid) + element(b"\x53\xac", uint(pos, 8)))
                for eid, pos in positions))
        head_len = len(seekhead([(b"\x15\x49\xa9\x66", 0), (b"\x16\x54\xae\x6b", 0), (b"\x1c\x53\xbb\x6b", 0)]))
        info_at = head_len
        tracks_at = info_at + len(info)
        clusters_at = tracks_at + len(tracks)
        segment_start = len(ebml) + 12
        clusters = b""
        self.clusters = []
        cues = b""
        for ts, body, blocks in bodies:
            head = b"\x1f\x43\xb6\x75" + (vint(len(body)) if sizes else UNKNOWN8)
            at = segment_start + clusters_at + len(clusters)
            data_at = at + len(head)
            self.clusters.append({
                "start": at, "data": data_at, "end": data_at + len(body), "time": ts,
                "blocks": [{"offset": data_at + off, "end": data_at + off + len(el), "track": track, "time": t,
                            "key": key, "payload": payload} for off, el, track, t, key, payload in blocks]})
            cues += element(b"\xbb", element(b"\xb3", uint(ts)) +
                            element(b"\xb7", element(b"\xf7", uint(VIDEO if video else AUDIO)) +
                                    element(b"\xf1", uint(at - segment_start, 8))))
            clusters += head + body
        cues_at = clusters_at + len(clusters)
        sh = seekhead([(b"\x15\x49\xa9\x66", info_at), (b"\x16\x54\xae\x6b", tracks_at), (b"\x1c\x53\xbb\x6b", cues_at)])
        if finished:
            contents = sh + info + tracks + clusters + element(b"\x1c\x53\xbb\x6b", cues)
            segment = b"\x18\x53\x80\x67" + vint(len(contents), 8) + contents
        else:
            contents = void(len(sh)) + info + tracks + clusters
            segment = b"\x18\x53\x80\x67" + UNKNOWN8 + contents
        self.data = bytearray(ebml + segment)
        self.video = video

    def blocks(self):
        return [b for c in self.clusters for b in c["blocks"]]


def expected_duration(blocks):
    """As ffmpeg works it out, and the engine: the latest moment a track's block starts,
    plus its frame length (100 ms of video) or the gap between its last two blocks."""
    end = 0
    for track in {b["track"] for b in blocks}:
        times = [b["time"] for b in blocks if b["track"] == track]
        step = 100 if track == VIDEO else (times[-1] - times[-2] if len(times) > 1 else 0)
        end = max(end, max(times) + step)
    return float(end)


# ---- Matroska, read ------------------------------------------------------------------------

def read_id(data, at):
    b = data[at]
    n = 1 if b & 0x80 else 2 if b & 0x40 else 3 if b & 0x20 else 4 if b & 0x10 else 0
    if n == 0:
        raise AssertionError(f"no element at {at}")
    return int.from_bytes(data[at:at + n], "big"), n


def read_size(data, at):
    b = data[at]
    n, mask = 1, 0x80
    while not b & mask:
        mask >>= 1
        n += 1
    v = b & (mask - 1)
    for i in range(1, n):
        v = (v << 8) | data[at + i]
    return v, n, v == (1 << (7 * n)) - 1


def elements(data, start, end):
    """(id, start, data start, end) of each element from start to end, which must fill it."""
    out = []
    at = start
    while at < end:
        eid, il = read_id(data, at)
        size, sl, unknown = read_size(data, at + il)
        if unknown:
            raise AssertionError(f"an element of unknown size at {at}")
        out.append((eid, at, at + il + sl, at + il + sl + size))
        at += il + sl + size
    if at != end:
        raise AssertionError(f"elements run past {end}")
    return out


def child_value(data, children, eid):
    for cid, _, s, e in children:
        if cid == eid:
            return data[s:e]
    return None


def parse(path):
    """The fixed copy, read the way a player reads it; every check that needs nothing but
    the bytes is made here."""
    with open(path, "rb") as f:
        data = f.read()
    top = elements(data, 0, len(data))
    assert [t[0] for t in top] == [ID_EBML, ID_SEGMENT], top
    seg_data = top[1][2]
    kids = elements(data, seg_data, len(data))
    out = {"data": data, "seg_data": seg_data, "kids": kids, "clusters": [], "cues": [], "seek": {}}
    assert kids[0][0] == ID_SEEKHEAD, kids[0]
    for sid, _, s, e in elements(data, kids[0][2], kids[0][3]):
        assert sid == 0x4DBB
        seek = elements(data, s, e)
        eid = int.from_bytes(child_value(data, seek, 0x53AB), "big")
        pos = int.from_bytes(child_value(data, seek, 0x53AC), "big")
        out["seek"][eid] = pos
        at = seg_data + pos
        assert read_id(data, at)[0] == eid, (hex(eid), pos)
    for eid, at, s, e in kids:
        if eid == ID_INFO:
            info = elements(data, s, e)
            out["info_ids"] = [c[0] for c in info]
            out["duration"] = struct.unpack(">d", child_value(data, info, ID_DURATION))[0]
        elif eid == ID_CLUSTER:
            body = elements(data, s, e)
            cluster = {"pos": at - seg_data, "data": s, "blocks": [], "crc": False}
            if body[0][0] == ID_CRC:
                want = struct.unpack("<I", data[body[0][2]:body[0][3]])[0]
                cluster["crc"] = True
                cluster["crc_ok"] = zlib.crc32(data[body[0][3]:e]) == want
            ts = int.from_bytes(child_value(data, body, ID_TIMESTAMP), "big")
            cluster["time"] = ts
            for cid, cat, cs, ce in body:
                if cid == ID_SIMPLEBLOCK:
                    track = data[cs] & 0x7F
                    rel = struct.unpack(">h", data[cs + 1:cs + 3])[0]
                    cluster["blocks"].append({"at": cat, "track": track, "time": ts + rel,
                                              "key": bool(data[cs + 3] & 0x80), "payload": data[cs + 4:ce]})
            out["clusters"].append(cluster)
        elif eid == ID_CUES:
            for pid, _, ps, pe in elements(data, s, e):
                point = elements(data, ps, pe)
                time = int.from_bytes(child_value(data, point, 0xB3), "big")
                positions = elements(data, *[(c[2], c[3]) for c in point if c[0] == 0xB7][0])
                out["cues"].append({
                    "time": time,
                    "track": int.from_bytes(child_value(data, positions, 0xF7), "big"),
                    "cluster": int.from_bytes(child_value(data, positions, 0xF1), "big"),
                    "relative": int.from_bytes(child_value(data, positions, 0xF0), "big")})
    return out


# ---- MP4 and MOV, read ----------------------------------------------------------------------

VIDEOS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "videos")


def boxes(data, start, end):
    """(type, start, body, end) of each box from start to end; a size of 0 runs to the end."""
    out = []
    while start + 8 <= end:
        size, kind = struct.unpack(">I4s", data[start:start + 8])
        head = 8
        if size == 1:
            size = struct.unpack(">Q", data[start + 8:start + 16])[0]
            head = 16
        elif size == 0:
            size = end - start
        out.append((kind.decode("latin-1"), start, start + head, start + size))
        start += size
    return out


def box(data, start, end, *path):
    """The body and end of the box at this path, or None."""
    for kind, _, body, stop in boxes(data, start, end):
        if kind == path[0]:
            return (body, stop) if len(path) == 1 else box(data, body, stop, *path[1:])
    return None


def times(data, b):
    """A mvhd's or mdhd's timescale and duration."""
    if data[b[0]] == 1:
        return struct.unpack(">IQ", data[b[0] + 20:b[0] + 32])
    return struct.unpack(">II", data[b[0] + 12:b[0] + 20])


def table(data, b, fmt, head=8):
    """A sample table's entries: after version, flags and a count."""
    count = struct.unpack(">I", data[b[0] + head - 4:b[0] + head])[0]
    size = struct.calcsize(fmt)
    return [struct.unpack(fmt, data[b[0] + head + i * size:b[0] + head + (i + 1) * size]) for i in range(count)]


def read_mp4(path):
    """Its top-level boxes, where its mdat's body starts, the movie's timescale and duration,
    and each track's handler, codec, timescale, the start of its edit, and its samples:
    offset, size, decoding time, showing time (with the edit's start taken off), key."""
    with open(path, "rb") as f:
        data = f.read()
    top = boxes(data, 0, len(data))
    out = {"top": [(k, at, end - at) for k, at, _, end in top], "tracks": []}
    mdat = [t for t in top if t[0] == "mdat"][0]
    moov = [t for t in top if t[0] == "moov"][0]
    out["data"] = mdat[2]
    out["timescale"], out["duration"] = times(data, box(data, moov[2], moov[3], "mvhd"))
    for kind, _, body, stop in boxes(data, moov[2], moov[3]):
        if kind != "trak":
            continue
        mdia = box(data, body, stop, "mdia")
        stbl = box(data, mdia[0], mdia[1], "minf", "stbl")
        hdlr = box(data, mdia[0], mdia[1], "hdlr")
        stsd = box(data, stbl[0], stbl[1], "stsd")
        track = {"handler": data[hdlr[0] + 8:hdlr[0] + 12].decode("latin-1"),
                 "codec": data[stsd[0] + 12:stsd[0] + 16].decode("latin-1"),
                 "timescale": times(data, box(data, mdia[0], mdia[1], "mdhd"))[0], "start": 0}
        elst = box(data, body, stop, "edts", "elst")
        if elst:
            entries = table(data, elst, ">qqi" if data[elst[0]] == 1 else ">Iii")
            track["start"] = entries[-1][1]
        get = lambda name: box(data, stbl[0], stbl[1], name)
        deltas = [d for c, d in table(data, get("stts"), ">II") for _ in range(c)]
        offsets = [o for c, o in table(data, get("ctts"), ">Ii") for _ in range(c)] if get("ctts") else None
        keys = {k for (k,) in table(data, get("stss"), ">I")} if get("stss") else None
        stsz = get("stsz")
        fixed, count = struct.unpack(">II", data[stsz[0] + 4:stsz[0] + 12])
        sizes = [fixed] * count if fixed else list(struct.unpack(">%dI" % count, data[stsz[0] + 12:stsz[0] + 12 + 4 * count]))
        chunks = [o for (o,) in table(data, get("stco"), ">I")] if get("stco") else \
            [o for (o,) in table(data, get("co64"), ">Q")]
        stsc = table(data, get("stsc"), ">III")
        samples, n, dts = [], 0, 0
        for c, at in enumerate(chunks, 1):
            per = [e[1] for e in stsc if e[0] <= c][-1]
            for _ in range(per):
                pts = dts + (offsets[n] if offsets else 0) - track["start"]
                samples.append((at, sizes[n], dts, pts, keys is None or n + 1 in keys))
                at += sizes[n]
                dts += deltas[n]
                n += 1
        assert n == count, (n, count)
        track["samples"] = samples
        out["tracks"].append(track)
    return out


def runs(samples, upto=None):
    """Byte ranges the samples cover, those that touch joined, cut at upto."""
    out = []
    for at, size, *_ in samples:
        end = at + size if upto is None else min(at + size, upto)
        if end <= at:
            continue
        if out and out[-1][1] == at:
            out[-1][1] = end
        else:
            out.append([at, end])
    return out


def moov_first(data):
    """The video with its moov moved before its mdat (as "faststart" does), its chunk
    offsets moved on by the moov's size."""
    top = boxes(data, 0, len(data))
    moov = [t for t in top if t[0] == "moov"][0]
    m = bytearray(data[moov[1]:moov[3]])
    shift = len(m)

    def walk(start, end):
        for kind, _, body, stop in boxes(m, start, end):
            if kind in ("trak", "mdia", "minf", "stbl"):
                walk(body, stop)
            elif kind == "stco":
                count = struct.unpack(">I", m[body + 4:body + 8])[0]
                for i in range(count):
                    at = body + 8 + 4 * i
                    m[at:at + 4] = struct.pack(">I", struct.unpack(">I", m[at:at + 4])[0] + shift)
    walk(8, len(m))
    mdat = [t for t in top if t[0] == "mdat"][0]
    return data[:mdat[1]] + bytes(m) + data[mdat[1]:moov[1]]


# ---- the engine -----------------------------------------------------------------------------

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


def have_ffmpeg():
    return shutil.which("ffmpeg") is not None and shutil.which("ffprobe") is not None


def decodes(path):
    """ffmpeg's errors while decoding the whole file ("" when there are none)."""
    run = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-f", "null", "-"],
                         stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=120)
    return run.stderr.decode(errors="replace") + ("" if run.returncode == 0 else f"exit {run.returncode}")


def discarded(path):
    """How many video frames ffprobe marks to be dropped (shown outside the edit). Sound
    has one: the AAC encoder's priming, which the original skips too."""
    run = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries", "packet=flags",
                          "-of", "csv=p=0", path],
                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=60)
    return sum(1 for line in run.stdout.decode().splitlines() if "D" in line)


def probe_duration(path):
    run = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                         stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=60)
    text = run.stdout.decode().strip()
    return float(text) if text not in ("", "N/A") else None


class FixVideoTests(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("SALVOR_TEST_DIR") or None
        self.dir = tempfile.mkdtemp(prefix="salvor-fixvideo-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.out = os.path.join(self.dir, "out")
        os.mkdir(self.out)
        self.engine = Engine()
        self.addCleanup(self.engine.close)

    def write(self, name, data):
        path = os.path.join(self.dir, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def fix(self, path, **params):
        with open(path, "rb") as f:
            before = f.read()
        done = self.engine.job("fix_video", file=path, destination=self.out, **params)
        with open(path, "rb") as f:
            self.assertEqual(f.read(), before, "the video changed")
        return done

    def check_copy(self, done, blocks, video=True):
        """The copy holds exactly these blocks, says how long it is, and its index points
        at keyframes."""
        self.assertEqual(done["result"], "completed", done)
        self.assertFalse(done["fine"], done)
        self.assertEqual(os.path.dirname(done["path"]), self.out)
        got = parse(done["path"])
        self.assertEqual(os.path.getsize(done["path"]), done["size"])
        found = [(b["track"], b["time"], b["payload"]) for c in got["clusters"] for b in c["blocks"]]
        self.assertEqual(found, [(b["track"], b["time"], b["payload"]) for b in blocks])
        self.assertAlmostEqual(got["duration"], expected_duration(blocks), places=3)
        self.assertAlmostEqual(done["duration"], expected_duration(blocks) / 1000, places=3)
        self.assertEqual(done["clusters"], len(got["clusters"]))
        self.assertIn(ID_CUES, got["seek"])
        # Each index point: a Cluster, and in it a keyframe of the first video track (or
        # the sound's first block in a Cluster), at the time it says.
        cue_track = VIDEO if video else AUDIO
        by_pos = {c["pos"]: c for c in got["clusters"]}
        for cue in got["cues"]:
            cluster = by_pos[cue["cluster"]]
            block = [b for b in cluster["blocks"] if b["at"] == cluster["data"] + cue["relative"]]
            self.assertEqual(len(block), 1, cue)
            self.assertEqual((block[0]["track"], block[0]["time"]), (cue_track, cue["time"]))
            self.assertTrue(block[0]["key"])
        self.assertEqual(done["index"], len(got["cues"]))
        keys = [b["time"] for b in blocks if b["track"] == cue_track and b["key"]]
        if video:
            self.assertEqual([c["time"] for c in got["cues"]], keys)
        else:
            self.assertEqual([c["time"] for c in got["cues"]], [c["time"] for c in got["clusters"]])
        if have_ffmpeg():
            self.assertEqual(decodes(done["path"]), "")
            self.assertAlmostEqual(probe_duration(done["path"]), expected_duration(blocks) / 1000, delta=0.002)
        return got

    def test_a_recording_that_never_finished(self):
        # As a crash leaves one: no Duration, no index, the Segment's size unknown, and the
        # file ends part-way through the tenth second's Cluster.
        mkv = Mkv(seed=1)
        cut_in = mkv.clusters[9]["blocks"][7]
        data = mkv.data[:cut_in["offset"] + 100]
        path = self.write("recording.mkv", data)
        done = self.fix(path)
        kept = [b for b in mkv.blocks() if b["end"] <= len(data)]
        self.assertEqual(len(kept), 9 * 30 + 7)
        got = self.check_copy(done, kept)
        self.assertEqual(done["name"], "recording (fixed).mkv")
        self.assertEqual(done["format"], "mkv")
        self.assertEqual(done["header"], "own")
        self.assertIsNone(done["duration_before"])
        self.assertEqual(sorted(done["changes"]), ["cut", "duration", "index", "sizes"])
        self.assertAlmostEqual(done["cut"]["after"], expected_duration(kept) / 1000, places=3)
        self.assertEqual(done["cut"]["bytes"], len(data) - mkv.clusters[9]["blocks"][7]["offset"])
        self.assertEqual((done["skipped"], done["damaged"]), ([], []))
        self.assertEqual([(t["number"], t["type"], t["codec"]) for t in done["tracks"]],
                         [(VIDEO, "video", "V_UNCOMPRESSED"), (AUDIO, "audio", "A_PCM/INT/LIT")])
        # The whole Clusters are copied byte for byte, CRC-32 and all; the cut one is
        # written anew without its CRC-32, which no longer matches.
        for c in got["clusters"][:9]:
            self.assertTrue(c["crc"] and c["crc_ok"])
        self.assertFalse(got["clusters"][9]["crc"])
        # Info keeps what it had, Duration added.
        self.assertIn(ID_DATE, got["info_ids"])
        self.assertIn(ID_SEGMENTUID, got["info_ids"])
        # A second fix of the copy finds nothing to do.
        again = self.engine.job("fix_video", file=done["path"], destination=self.out)
        self.assertEqual(again["result"], "completed", again)
        self.assertTrue(again["fine"], again)
        self.assertNotIn("path", again)

    def test_a_browser_recording(self):
        # As MediaRecorder writes WebM: Clusters that don't say how long they are, no
        # CRC-32, no Duration, no index. Nothing is missing, but players can't skip.
        mkv = Mkv(seed=3, seconds=8, crc=False, sizes=False, doctype=b"webm")
        path = self.write("call.webm", bytes(mkv.data))
        done = self.fix(path)
        got = self.check_copy(done, mkv.blocks())
        self.assertEqual(done["name"], "call (fixed).webm")
        self.assertEqual(done["format"], "webm")
        self.assertEqual(sorted(done["changes"]), ["duration", "index", "sizes"])
        self.assertNotIn("cut", done)
        self.assertEqual(len(got["clusters"]), 8)

    def test_damage_in_the_middle(self):
        mkv = Mkv(seed=4, video=False)
        data = bytearray(mkv.data)
        # In the fifth second's Cluster, bytes inside a block's sound are overwritten: every
        # element still reads, but its CRC-32 doesn't match. It is kept as it is.
        hit = mkv.clusters[4]["blocks"][3]
        data[hit["offset"] + 100:hit["offset"] + 1100] = random.Random(9).randbytes(1000)
        # In the eighth's, 4 KiB from its eleventh block on are zeros, as a block the disk
        # never wrote. The block before them may run into them, so only the nine before
        # that are kept, and reading carries on at the next Cluster.
        zero = mkv.clusters[7]["blocks"][10]
        data[zero["offset"]:zero["offset"] + 4096] = bytes(4096)
        path = self.write("damaged.mkv", bytes(data))
        done = self.fix(path)
        kept = []
        for i, c in enumerate(mkv.clusters):
            blocks = c["blocks"][:9] if i == 7 else c["blocks"]
            for b in blocks:
                b = dict(b)
                b["payload"] = bytes(data[b["end"] - len(b["payload"]):b["end"]])
                kept.append(b)
        got = self.check_copy(done, kept, video=False)
        self.assertEqual(sorted(done["changes"]), ["damaged", "duration", "index", "sizes", "skipped"])
        self.assertEqual(done["damaged"], [4.0])
        self.assertEqual(len(done["skipped"]), 1)
        skip = done["skipped"][0]
        self.assertAlmostEqual(skip["from"], 7.4, places=3)
        self.assertAlmostEqual(skip["to"], 8.0, places=3)
        self.assertEqual(skip["bytes"], mkv.clusters[8]["start"] - mkv.clusters[7]["blocks"][9]["offset"])
        self.assertTrue(got["clusters"][4]["crc"])
        self.assertFalse(got["clusters"][4]["crc_ok"])
        self.assertFalse(got["clusters"][7]["crc"])

    def test_a_finished_video_needs_nothing(self):
        mkv = Mkv(seed=5, seconds=6, finished=True)
        path = self.write("good.mkv", bytes(mkv.data))
        done = self.fix(path)
        self.assertEqual(done["result"], "completed", done)
        self.assertTrue(done["fine"], done)
        self.assertNotIn("path", done)
        self.assertEqual(done["changes"], [])
        self.assertAlmostEqual(done["duration"], 6.0, places=3)
        self.assertAlmostEqual(done["duration_before"], 6.0, places=3)
        self.assertEqual(os.listdir(self.out), [])

    def test_a_piece_without_its_start(self):
        # A piece a deep scan found: from part-way through the third second's Cluster.
        mkv = Mkv(seed=6)
        start = mkv.clusters[3]["start"] - 1000
        piece = self.write("f123456.mkv", bytes(mkv.data[start:]))
        done = self.fix(piece)
        self.assertEqual(done["result"], "failed", done)
        self.assertEqual(done["needs"], "reference")
        self.assertEqual(os.listdir(self.out), [])
        # A working video from the same "camera" lends its start: its EBML header, Info
        # without what names it (date, IDs, title) and its Tracks.
        reference = self.write("working.mkv", bytes(Mkv(seed=7, seconds=3, finished=True).data))
        done = self.fix(piece, reference=reference)
        kept = [b for c in mkv.clusters[3:] for b in c["blocks"]]
        got = self.check_copy(done, kept)
        self.assertEqual(done["header"], "borrowed")
        self.assertIn("header", done["changes"])
        self.assertEqual(done["skipped"], [{"from": None, "to": 3.0, "bytes": 1000}])
        self.assertNotIn(ID_DATE, got["info_ids"])
        self.assertNotIn(ID_SEGMENTUID, got["info_ids"])
        self.assertEqual(done["name"], "f123456 (fixed).mkv")

    def test_a_reference_with_other_tracks(self):
        # Sound only in the reference: the piece's video blocks belong to no track it has.
        mkv = Mkv(seed=8, seconds=4)
        piece = self.write("piece.mkv", bytes(mkv.data[mkv.clusters[1]["start"]:]))
        mkv_other = Mkv(seed=9, seconds=2, finished=True, video=False)
        reference = self.write("other.mkv", bytes(mkv_other.data))
        done = self.fix(piece, reference=reference)
        self.assertEqual((done["result"], done["needs"], done["format"]), ("failed", "other_reference", "mkv"), done)
        self.assertNotIn("why", done)
        self.assertIn("same camera or app", done["message"])
        self.assertEqual(os.listdir(self.out), [])
        # A working video that is itself missing its start, or is an MP4: another is asked for.
        cut = self.write("cut.mkv", bytes(mkv_other.data[mkv_other.clusters[0]["start"]:]))
        done = self.fix(piece, reference=cut)
        self.assertEqual((done["result"], done["needs"], done["why"]), ("failed", "other_reference", "not_whole"), done)
        done = self.fix(piece, reference=os.path.join(VIDEOS, "h264-aac-working.mp4"))
        self.assertEqual((done["result"], done["needs"], done["why"]), ("failed", "other_reference", "other_format"), done)
        self.assertEqual(os.listdir(self.out), [])

    def test_names_and_refusals(self):
        mkv = Mkv(seed=10, seconds=3)
        path = self.write("clip.mkv", bytes(mkv.data))
        done = self.fix(path, name="Holiday.mkv")
        self.assertEqual(done["name"], "Holiday.mkv")
        done = self.fix(path, name="Holiday.mkv")
        self.assertEqual(done["name"], "Holiday (2).mkv")
        for params, words in [
            ({"file": os.path.join(self.dir, "gone.mkv"), "destination": self.out}, "isn't there"),
            ({"file": path, "destination": os.path.join(self.dir, "nowhere")}, "doesn't exist"),
            ({"file": path, "destination": self.out, "name": "a/b.mkv"}, "can't have that name"),
            ({"file": path, "destination": self.out, "reference": os.path.join(self.dir, "x.mkv")}, "isn't there"),
        ]:
            reply = self.engine.call("fix_video", **params)
            self.assertEqual(reply["error"]["code"], "bad_params", reply)
            self.assertIn(words, reply["error"]["message"])
        mp4 = self.write("phone.mp4", b"\x00\x00\x00\x18ftypisom" + bytes(4096))
        done = self.fix(mp4)
        self.assertEqual(done["result"], "failed", done)
        self.assertIn("mdat", done["message"])
        noise = self.write("noise.mkv", random.Random(11).randbytes(65536))
        done = self.fix(noise)
        self.assertEqual(done["result"], "failed", done)
        self.assertNotIn("needs", done)

    @unittest.skipIf(os.name == "nt", "needs a sparse file")
    def test_stop(self):
        # Two seconds of video, then 16 GiB of nothing (a sparse file): Stop comes while
        # Salvor reads through it looking for more video. Nothing is kept.
        mkv = Mkv(seed=12, seconds=2)
        path = self.write("long.mkv", bytes(mkv.data))
        with open(path, "r+b") as f:
            f.truncate(16 << 30)
        job = self.engine.start("fix_video", file=path, destination=self.out)
        self.engine.call("job_stop", job=job)
        done = self.engine.until(job, "job_finished")
        self.assertEqual(done["result"], "stopped", done)
        self.assertEqual(os.listdir(self.out), [])

    @unittest.skipUnless(have_ffmpeg(), "needs ffmpeg")
    def test_a_recording_ffmpeg_made(self):
        # ffmpeg writing to a pipe can't go back to finish the file: no index, and the
        # Segment's size unknown. Its Duration is the one it was asked for (-t 12), which
        # the cut file, as a crash would leave it, no longer has.
        whole = os.path.join(self.dir, "made.mkv")
        with open(whole, "wb") as f:
            subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                            "testsrc=size=160x120:rate=25", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
                            "-t", "12", "-c:v", "mpeg4", "-g", "25", "-c:a", "pcm_s16le", "-f", "matroska", "pipe:1"],
                           stdout=f, check=True, timeout=120)
        with open(whole, "rb") as f:
            data = f.read()
        path = self.write("crashed.mkv", data[:len(data) * 7 // 10])
        self.assertAlmostEqual(probe_duration(path), 12.0, delta=0.05)
        done = self.fix(path)
        self.assertEqual(done["result"], "completed", done)
        self.assertIn("cut", done["changes"])
        self.assertIn("duration", done["changes"])
        self.assertAlmostEqual(done["duration_before"], 12.0, delta=0.05)
        self.assertLess(done["duration"], 9.0)
        self.assertEqual(decodes(done["path"]), "")
        self.assertAlmostEqual(probe_duration(done["path"]), done["duration"], delta=0.05)
        self.assertGreater(done["duration"], 7.0)
        self.assertGreater(done["index"], 6)
        # Skipping to the middle works: one frame from 5 seconds in.
        run = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-ss", "5", "-i", done["path"], "-frames:v", "1",
                              "-f", "null", "-"], stderr=subprocess.PIPE, timeout=60)
        self.assertEqual((run.returncode, run.stderr), (0, b""))
        got = parse(done["path"])
        self.assertEqual(len(got["cues"]), done["index"])


class Mp4Tests(unittest.TestCase):
    """MP4 and MOV videos keep the index of their frames (the moov box) at the end, written
    when recording stops; one cut short has frames and no index. The copy gets a new index
    built from a working video with the same settings: every frame where it was, shown when
    it was shown, B-frames in order. The videos are in tests/engine/videos (make-videos.sh
    made them), each with a shorter working video beside it."""

    def setUp(self):
        base = os.environ.get("SALVOR_TEST_DIR") or None
        self.dir = tempfile.mkdtemp(prefix="salvor-fixmp4-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.out = os.path.join(self.dir, "out")
        os.mkdir(self.out)
        self.engine = Engine()
        self.addCleanup(self.engine.close)

    def video(self, name):
        with open(os.path.join(VIDEOS, name), "rb") as f:
            return f.read()

    def write(self, name, data):
        path = os.path.join(self.dir, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def fix(self, path, **params):
        with open(path, "rb") as f:
            before = f.read()
        done = self.engine.job("fix_video", file=path, destination=self.out, **params)
        with open(path, "rb") as f:
            self.assertEqual(f.read(), before, "the video changed")
        if any(t.get("why") == "aac" for t in done.get("left_out", [])):
            if os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"):
                self.fail("this salvor-engine was built without FAAD2")
            self.skipTest("this salvor-engine was built without FAAD2, so it can't find AAC sound")
        return done

    def cut_short(self, name, keep):
        """The video as a crash leaves it: no moov, and only keep of what came before it."""
        data = self.video(name)
        top = boxes(data, 0, len(data))
        self.assertEqual([t[0] for t in top][-2:], ["mdat", "moov"])
        data = data[:top[-1][1]]
        return data[:int(len(data) * keep)]

    def check_copy(self, done, original, upto):
        """Every sample of the original that ends by upto is in the copy, where it was,
        shown when it was shown; the copy's index says so, and it plays."""
        self.assertEqual(done["result"], "completed", done)
        self.assertFalse(done["fine"], done)
        self.assertEqual(os.path.dirname(done["path"]), self.out)
        self.assertEqual(os.path.getsize(done["path"]), done["size"])
        got = read_mp4(done["path"])
        want = read_mp4(original)
        shift = got["data"] - want["data"]
        left = {t["number"] for t in done.get("left_out", [])}
        kept = [t for n, t in enumerate(want["tracks"], 1) if t["handler"] in ("vide", "soun") and n not in left]
        self.assertEqual([(t["handler"], t["codec"]) for t in got["tracks"]],
                         [(t["handler"], t["codec"]) for t in kept])
        ends = []
        for g, w in zip(got["tracks"], kept):
            moved = [(at - shift, size, pts, key) for at, size, _, pts, key in g["samples"]]
            if w["codec"] in ("sowt", "twos", "lpcm"):
                # PCM: one sample a sound frame; compared as the bytes they cover
                self.assertEqual(runs([(a, s) for a, s, *_ in moved]),
                                 runs([x for x in w["samples"] if x[0] + x[1] <= upto]))
                self.assertEqual([p for _, _, p, _ in moved], [p for _, _, _, p, _ in w["samples"][:len(moved)]])
            else:
                whole = [(at, size, pts, key) for at, size, _, pts, key in w["samples"] if at + size <= upto]
                self.assertEqual(moved, whole, w["codec"])
            ends.append(max(a + s for a, s, *_ in moved))
        blocks = [len(t["samples"]) for t in got["tracks"]]
        self.assertEqual([t["blocks"] for t in done["tracks"]], blocks)
        self.assertAlmostEqual(done["duration"], got["duration"] / got["timescale"], places=6)
        # every video frame is shown: none falls outside the edit, which runs from the
        # first frame in showing order to the end of the last
        for g in got["tracks"]:
            if g["handler"] == "vide":
                delta = g["samples"][1][2] - g["samples"][0][2]
                pts = [p for _, _, _, p, _ in g["samples"]]
                self.assertEqual(min(pts), 0)
                self.assertAlmostEqual((max(pts) + delta) / g["timescale"], got["duration"] / got["timescale"],
                                       delta=1 / got["timescale"] + 1e-9)
        keys = [s for t in got["tracks"][:1] if t["handler"] == "vide" for s in t["samples"] if s[4]]
        self.assertEqual(done["index"], len(keys))
        # ffmpeg plays the copy through without an error (where it's installed; it must be
        # where SALVOR_TEST_REQUIRE_TOOLS says the tools are)
        if have_ffmpeg() or os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"):
            self.assertEqual(decodes(done["path"]), "")
            # ffprobe drops no frame as outside the edit; its length adds up the frames'
            # durations, so a frame cut off before the last one shown (a hole the one
            # before it is held over) makes it a frame or two shorter
            self.assertEqual(discarded(done["path"]), 0)
            probed = probe_duration(done["path"])
            self.assertLessEqual(probed, done["duration"] + 0.002)
            self.assertGreaterEqual(probed, done["duration"] - 0.1)
        return got, max(ends)

    def check_borrowed(self, name, keep=0.6):
        stem, ext = os.path.splitext(name)
        path = self.write("recording" + ext, self.cut_short(name, keep))
        # Without a working video, it says what it needs.
        done = self.fix(path)
        self.assertEqual((done["result"], done["needs"], done["format"]), ("failed", "reference", ext[1:]), done)
        self.assertIn("same phone, camera or app", done["message"])
        self.assertEqual(os.listdir(self.out), [])
        done = self.fix(path, reference=os.path.join(VIDEOS, stem + "-working" + ext))
        with open(path, "rb") as f:
            size = len(f.read())
        _, end = self.check_copy(done, os.path.join(VIDEOS, name), size)
        self.assertEqual(done["name"], "recording (fixed)" + ext)
        self.assertEqual(done["format"], ext[1:])
        self.assertEqual(done["header"], "borrowed")
        self.assertIsNone(done["duration_before"])
        self.assertEqual(sorted(done["changes"]), ["cut", "duration", "header", "index"])
        self.assertEqual(done["cut"], {"after": done["duration"], "bytes": size - end})
        self.assertEqual((done["skipped"], done["damaged"]), ([], []))
        # A second fix of the copy finds nothing to do.
        again = self.engine.job("fix_video", file=done["path"], destination=self.out)
        self.assertEqual(again["result"], "completed", again)
        self.assertTrue(again["fine"], again)
        self.assertNotIn("path", again)
        return done

    def test_h264_and_aac(self):
        done = self.check_borrowed("h264-aac.mp4")
        self.assertEqual([(t["number"], t["type"], t["codec"]) for t in done["tracks"]],
                         [(1, "video", "avc1"), (2, "audio", "mp4a")])
        self.assertEqual(done["left_out"], [])

    def test_hevc_and_aac(self):
        done = self.check_borrowed("hevc-aac.mp4", keep=0.7)
        self.assertEqual([t["codec"] for t in done["tracks"]], ["hvc1", "mp4a"])

    def test_quicktime_with_pcm_and_timecode(self):
        done = self.check_borrowed("h264-pcm.mov", keep=0.55)
        self.assertEqual([t["codec"] for t in done["tracks"]], ["avc1", "sowt"])
        self.assertEqual(done["left_out"], [{"number": 3, "type": "other", "codec": "tmcd", "why": "unknown"}])

    def test_sound_it_cant_read_between_frames(self):
        # Every frame has an Opus packet after it: each is stepped over, not taken for
        # damage, and the copy has every whole frame, without the sound.
        done = self.check_borrowed("h264-opus.mp4", keep=0.7)
        self.assertEqual([t["codec"] for t in done["tracks"]], ["avc1"])
        self.assertEqual(done["left_out"], [{"number": 2, "type": "audio", "codec": "Opus", "why": "unknown"}])
        self.assertEqual(done["skipped"], [])

    def test_sound_alone(self):
        done = self.check_borrowed("aac.m4a")
        self.assertEqual([(t["type"], t["codec"]) for t in done["tracks"]], [("audio", "mp4a")])
        self.assertEqual(done["index"], 0)

    def test_a_recording_that_was_killed(self):
        # As ffmpeg (and many cameras) leave a recording killed part-way: the mdat's size
        # still 0, "to the end of the file", which ends at a sample's end.
        data = bytearray(self.cut_short("h264-aac.mp4", 1.0))
        mdat = [t for t in boxes(data, 0, len(data)) if t[0] == "mdat"][0]
        self.assertNotEqual(data[mdat[1]:mdat[1] + 4], bytes(4))
        want = read_mp4(os.path.join(VIDEOS, "h264-aac.mp4"))
        ends = sorted(a + s for t in want["tracks"] for a, s, *_ in t["samples"])
        end = ends[len(ends) // 2]
        data[mdat[1]:mdat[1] + 4] = bytes(4)
        path = self.write("killed.mp4", bytes(data[:end]))
        done = self.fix(path, reference=os.path.join(VIDEOS, "h264-aac-working.mp4"))
        self.check_copy(done, os.path.join(VIDEOS, "h264-aac.mp4"), end)
        self.assertNotIn("cut", done["changes"])
        self.assertNotIn("cut", done)

    def test_index_first_and_cut(self):
        # A video whose moov comes first ("faststart"), cut: its own moov says what the
        # tracks are, so no working video is needed. The old moov becomes free space, so
        # every frame stays where it was.
        data = moov_first(self.video("h264-aac.mp4"))
        whole = self.write("whole.mp4", data)
        path = self.write("upload.mp4", data[:len(data) * 6 // 10])
        done = self.fix(path)
        got, end = self.check_copy(done, whole, len(data) * 6 // 10)
        self.assertEqual(done["header"], "own")
        self.assertAlmostEqual(done["duration_before"], 8.0, places=2)
        self.assertEqual(sorted(done["changes"]), ["cut", "duration", "index"])
        moov = [t for t in boxes(data, 0, len(data)) if t[0] == "moov"][0]
        self.assertEqual([k for k, *_ in got["top"]], ["ftyp", "free", "free", "mdat", "moov"])
        self.assertEqual(got["top"][2][1:], (moov[1], moov[3] - moov[1]))

    def test_an_index_short_of_the_frames(self):
        # Some cameras write an index as they record and bring it up to date now and then;
        # a crash leaves it whole but short of the frames after it. Made here: the index of
        # the first half of a recording, first in the file, then all of the recording's
        # frames. The copy has them all, from the video's own index.
        half = self.write("half.mp4", self.cut_short("h264-aac.mp4", 0.5))
        first = self.fix(half, reference=os.path.join(VIDEOS, "h264-aac-working.mp4"))
        with open(first["path"], "rb") as f:
            early = moov_first(f.read())
        whole = self.video("h264-aac.mp4")
        top = boxes(whole, 0, len(whole))
        mdat = [t for t in top if t[0] == "mdat"][0]
        etop = boxes(early, 0, len(early))
        emdat = [t for t in etop if t[0] == "mdat"][0]
        data = early[:emdat[1]] + whole[mdat[1]:mdat[3]]
        path = self.write("camera.mp4", data)
        done = self.fix(path)
        self.assertEqual(done["header"], "own")
        self.assertAlmostEqual(done["duration_before"], first["duration"], places=3)
        original = self.write("original.mp4", moov_first(whole))
        self.check_copy(done, original, os.path.getsize(original))
        self.assertNotIn("cut", done["changes"])
        self.assertEqual([t["blocks"] for t in done["tracks"]],
                         [len(t["samples"]) for t in read_mp4(original)["tracks"]])

    def test_frames_salvor_cant_find(self):
        done = self.fix(os.path.join(VIDEOS, "mpeg4.mp4"))
        self.assertEqual((done["result"], done["fine"]), ("completed", True), done)
        path = self.write("old.mp4", self.cut_short("mpeg4.mp4", 0.5))
        done = self.fix(path, reference=os.path.join(VIDEOS, "mpeg4.mp4"))
        self.assertEqual(done["result"], "failed", done)
        # another working video from that camera would be of the same kind: none is asked for
        self.assertNotIn("needs", done)
        self.assertEqual((done["why"], done["of"], done["kinds"]), ("kind", "reference", "mp4v"), done)
        self.assertIn("can't find yet (mp4v)", done["message"])
        # its own index, first in the file and cut, says the same
        data = moov_first(self.video("mpeg4.mp4"))
        path = self.write("upload.mp4", data[:len(data) // 2])
        done = self.fix(path)
        self.assertEqual(done["result"], "failed", done)
        self.assertEqual((done["why"], done["of"], done["kinds"]), ("kind", "video", "mp4v"), done)
        self.assertIn("can't find yet (mp4v)", done["message"])

    def test_a_whole_video_needs_nothing(self):
        done = self.fix(os.path.join(VIDEOS, "hevc-aac.mp4"))
        self.assertEqual(done["result"], "completed", done)
        self.assertTrue(done["fine"], done)
        self.assertNotIn("path", done)
        self.assertEqual(done["changes"], [])
        self.assertAlmostEqual(done["duration"], 8.0, places=2)
        self.assertEqual([t["codec"] for t in done["tracks"]], ["hvc1", "mp4a"])
        self.assertEqual(done["tracks"][0]["blocks"], 200)
        self.assertEqual(os.listdir(self.out), [])

    def test_damage_in_the_middle(self):
        # 20 KB of noise over the middle of a recording that lost its moov: the frames in
        # it are passed over, and the copy goes on from the next video frame.
        data = bytearray(self.cut_short("h264-aac.mp4", 1.0))
        hole = (len(data) // 2, len(data) // 2 + 20000)
        data[hole[0]:hole[1]] = random.Random(7).randbytes(hole[1] - hole[0])
        path = self.write("damaged.mp4", bytes(data))
        done = self.fix(path, reference=os.path.join(VIDEOS, "h264-aac-working.mp4"))
        want = read_mp4(os.path.join(VIDEOS, "h264-aac.mp4"))
        video = want["tracks"][0]["samples"]
        before = max(a + s for t in want["tracks"] for a, s, *_ in t["samples"] if a + s <= hole[0])
        after = min(a for a, *_ in video if a >= hole[1])
        self.assertEqual(done["result"], "completed", done)
        got = read_mp4(done["path"])
        for g, w in zip(got["tracks"], want["tracks"]):
            have = [(a, s) for a, s, *_ in g["samples"]]
            self.assertEqual(have, [(a, s) for a, s, *_ in w["samples"] if a + s <= before or a >= after])
        self.assertEqual(len(done["skipped"]), 1)
        self.assertEqual(done["skipped"][0]["bytes"], after - before)
        self.assertIn("skipped", done["changes"])
        self.assertNotIn("cut", done["changes"])
        frame = want["tracks"][0]["samples"][1][2] / want["tracks"][0]["timescale"]
        kept = sum(1 for a, s, *_ in video if a + s <= before)
        self.assertAlmostEqual(done["skipped"][0]["from"], kept * frame, places=6)

    def test_a_working_video_at_another_frame_rate(self):
        # Recorded at 30 frames a second, borrowed from one at 25: the frames are timed
        # from the sound, so the picture lasts as long as it and plays at its own speed,
        # to within where the cut falls among sound and picture (2% on a clip this short).
        path = self.write("recording.mp4", self.cut_short("h264-aac.mp4", 0.6))
        done = self.fix(path, reference=os.path.join(VIDEOS, "h264-aac-25fps.mp4"))
        self.assertEqual(done["result"], "completed", done)
        got = read_mp4(done["path"])
        want = read_mp4(os.path.join(VIDEOS, "h264-aac.mp4"))
        video, sound = got["tracks"]
        frame = (video["samples"][1][2] - video["samples"][0][2]) / video["timescale"]
        self.assertAlmostEqual(1 / frame, 30, delta=0.6)
        shift = got["data"] - want["data"]
        self.assertEqual([(a - shift, n) for a, n, *_ in video["samples"]],
                         [(a, n) for a, n, *_ in want["tracks"][0]["samples"][:len(video["samples"])]])
        heard = len(sound["samples"]) * (sound["samples"][1][2] - sound["samples"][0][2]) / sound["timescale"]
        self.assertAlmostEqual(len(video["samples"]) * frame, heard, delta=0.1)

    def test_the_wrong_working_video(self):
        path = self.write("recording.mp4", self.cut_short("h264-aac.mp4", 0.6))
        done = self.fix(path, reference=os.path.join(VIDEOS, "hevc-aac-working.mp4"))
        self.assertEqual((done["result"], done["needs"], done["format"]), ("failed", "other_reference", "mp4"), done)
        self.assertNotIn("why", done)
        self.assertIn("same phone, camera or app", done["message"])
        # One cut short itself has no index to lend.
        cut = self.write("cut.mp4", self.cut_short("h264-aac-working.mp4", 0.8))
        done = self.fix(path, reference=cut)
        self.assertEqual((done["result"], done["needs"], done["why"], done["format"]),
                         ("failed", "other_reference", "not_whole", "mp4"), done)
        # The same picture settings, but PCM sound where this video has AAC: the sound is
        # never taken from what isn't sound.
        done = self.fix(path, reference=os.path.join(VIDEOS, "h264-pcm-working.mov"))
        self.assertEqual((done["result"], done["needs"]), ("failed", "other_reference"), done)
        self.assertIn("sound", done["message"])
        mkv = self.write("other.mkv", bytes(Mkv(seed=20, seconds=2, finished=True).data))
        done = self.fix(path, reference=mkv)
        self.assertEqual((done["result"], done["needs"], done["why"]), ("failed", "other_reference", "other_format"), done)
        self.assertIn("isn't an MP4 or MOV video", done["message"])
        self.assertEqual(os.listdir(self.out), [])

    @unittest.skipIf(os.name == "nt", "needs a sparse file")
    def test_stop(self):
        # A recording, then 16 GiB of nothing (a sparse file): Stop comes while Salvor reads
        # through it looking for more frames. Nothing is kept.
        path = self.write("long.mp4", self.cut_short("h264-aac.mp4", 0.6))
        with open(path, "r+b") as f:
            f.truncate(16 << 30)
        job = self.engine.start("fix_video", file=path, destination=self.out,
                                reference=os.path.join(VIDEOS, "h264-aac-working.mp4"))
        self.engine.call("job_stop", job=job)
        done = self.engine.until(job, "job_finished")
        self.assertEqual(done["result"], "stopped", done)
        self.assertEqual(os.listdir(self.out), [])


if __name__ == "__main__":
    ENGINE = sys.argv.pop(1)
    unittest.main()
