#!/usr/bin/env python3
"""Files: list_dir and copy_files, a partition's folders and files read by TestDisk's own
code for each filesystem, and copied out.

    python3 -I tests/engine/test_files.py path/to/salvor-engine

The FAT images are made here, byte by byte (fat16_image), so these tests need no
filesystem tools and run on Windows too. ext4 and NTFS images need mkfs.ext4 (-d) and
mkntfs with ntfscp, and are skipped without them. The E01 tests need libewf's
ewfacquire and an engine built with libewf.
"""
import base64
import csv
import datetime
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ENGINE = None
MIB = 1024 * 1024


def have(*tools):
    return all(shutil.which(t) for t in tools)


def needs(*tools):
    """Skips a test class whose filesystem tools aren't here; with SALVOR_TEST_REQUIRE_TOOLS
    set (Linux CI), runs it anyway, so a missing tool fails rather than hides the tests."""
    return unittest.skipUnless(have(*tools) or os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"),
                               "needs " + " and ".join(tools))


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


# ---- a FAT16 image, made by hand -----------------------------------------------------

SECTOR = 512
CLUSTER = 4 * SECTOR
TOTAL = 32768                   # sectors: 16 MiB
FAT_SECTORS = 32
ROOT_ENTRIES = 512
DATA = 1 + 2 * FAT_SECTORS + ROOT_ENTRIES * 32 // SECTOR   # first data sector
WHEN = datetime.datetime(2024, 7, 14, 9, 30, 42)


def fat_time(when):
    date = ((when.year - 1980) << 9) | (when.month << 5) | when.day
    time = (when.hour << 11) | (when.minute << 5) | (when.second // 2)
    return time, date


def short_name(name, n):
    """An 8.3 name for name: the name itself when it fits, else NAME~n.EXT."""
    stem, _, ext = name.rpartition(".") if "." in name else (name, "", "")
    if name == name.upper() and len(stem) <= 8 and len(ext) <= 3 and " " not in name:
        return stem.ljust(8).encode() + ext.ljust(3).encode(), False
    clean = "".join(c for c in stem.upper() if c.isalnum())[:6] or "FILE"
    return f"{clean}~{n}".ljust(8).encode() + ext.upper()[:3].ljust(3).encode(), True


def lfn_entries(name, short):
    checksum = 0
    for b in short:
        checksum = (((checksum & 1) << 7) | (checksum >> 1)) + b & 0xFF
    chars = [ord(c) for c in name] + [0]
    chars += [0xFFFF] * (-len(chars) % 13)
    parts = [chars[i:i + 13] for i in range(0, len(chars), 13)]
    out = []
    for seq, part in enumerate(parts, 1):
        order = seq | (0x40 if seq == len(parts) else 0)
        entry = struct.pack("<B10sBBB12sH4s", order, struct.pack("<5H", *part[0:5]), 0x0F, 0, checksum,
                            struct.pack("<6H", *part[5:11]), 0, struct.pack("<2H", *part[11:13]))
        out.append(entry)
    return list(reversed(out))


def dir_entry(short, attr, cluster, size, when=WHEN):
    t, d = fat_time(when)
    return struct.pack("<11sBBBHHHHHHHI", short, attr, 0, 0, t, d, d, 0, t, d, cluster, size)


class Fat16:
    """tree: {name: bytes for a file, or a dict for a folder}. deleted: {name: bytes}, in
    the root, written then marked deleted, their clusters left free (as after a delete)."""

    def __init__(self, path, tree, deleted=None):
        self.data = bytearray(TOTAL * SECTOR)
        self.fat = [0xFFF8, 0xFFFF] + [0] * (FAT_SECTORS * SECTOR // 2 - 2)
        self.next = 2
        self.serial = 0
        root = self.folder_entries(tree, parent=0)
        for name, content in (deleted or {}).items():
            first = self.store(content, keep_chain=False)
            short, _ = short_name(name, 1)
            root.append(b"\xe5" + dir_entry(short, 0x20, first, len(content))[1:])
        raw = b"".join(root)
        assert len(raw) <= ROOT_ENTRIES * 32
        root_at = (1 + 2 * FAT_SECTORS) * SECTOR
        self.data[root_at:root_at + len(raw)] = raw
        boot = bytearray(SECTOR)
        boot[0:3] = b"\xeb\x3c\x90"
        boot[3:11] = b"MSWIN4.1"
        struct.pack_into("<HBHBHHBHHHII", boot, 11, SECTOR, CLUSTER // SECTOR, 1, 2, ROOT_ENTRIES, TOTAL,
                         0xF8, FAT_SECTORS, 32, 64, 0, 0)
        struct.pack_into("<BBBI11s8s", boot, 36, 0x80, 0, 0x29, 0x1234ABCD, b"CARD       ", b"FAT16   ")
        boot[510:512] = b"\x55\xaa"
        self.data[0:SECTOR] = boot
        fat = struct.pack(f"<{len(self.fat)}H", *self.fat)
        for copy in range(2):
            at = (1 + copy * FAT_SECTORS) * SECTOR
            self.data[at:at + len(fat)] = fat
        with open(path, "wb") as f:
            f.write(self.data)

    def cluster_at(self, cluster):
        return (DATA + (cluster - 2) * (CLUSTER // SECTOR)) * SECTOR

    def store(self, content, keep_chain=True):
        """Writes content to new clusters, one after another; returns the first (0 when
        empty). keep_chain=False leaves them free in the FAT, as a delete does."""
        if not content:
            return 0
        count = -(-len(content) // CLUSTER)
        first = self.next
        for i in range(count):
            c = first + i
            at = self.cluster_at(c)
            piece = content[i * CLUSTER:(i + 1) * CLUSTER]
            self.data[at:at + len(piece)] = piece
            if keep_chain:
                self.fat[c] = c + 1 if i < count - 1 else 0xFFFF
        self.next += count
        return first

    def folder_entries(self, tree, parent):
        entries = []
        n = 0
        for name, content in tree.items():
            n += 1
            short, long_needed = short_name(name, n)
            if long_needed:
                entries += lfn_entries(name, short)
            if isinstance(content, dict):
                first = self.next
                self.next += 1
                self.fat[first] = 0xFFFF
                inside = [dir_entry(b".          ", 0x10, first, 0), dir_entry(b"..         ", 0x10, parent, 0)]
                inside += self.folder_entries(content, parent=first)
                raw = b"".join(inside)
                assert len(raw) <= CLUSTER
                at = self.cluster_at(first)
                self.data[at:at + len(raw)] = raw
                entries.append(dir_entry(short, 0x10, first, 0))
            else:
                entries.append(dir_entry(short, 0x20, self.store(content), len(content)))
        return entries


# ---- the engine ----------------------------------------------------------------------

class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)
        self.next_id = 1
        self.events = []
        self.libraries = self.call("hello", protocol=1)["result"]["libraries"]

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
            self.events.append(msg)

    def until_finished(self, job):
        for event in self.events:
            if event.get("job") == job and event.get("event") == "job_finished":
                return event
        while True:
            line = self.proc.stdout.readline()
            if not line:
                raise AssertionError("the engine stopped")
            msg = json.loads(line)
            self.events.append(msg)
            if msg.get("job") == job and msg.get("event") == "job_finished":
                return msg

    def job(self, method, **params):
        """Starts a job and waits for its job_finished."""
        reply = self.call(method, **params)
        if "error" in reply:
            raise AssertionError(reply)
        return self.until_finished(reply["result"]["job"])

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=30)
        self.proc.stdout.close()


# ---- EnCase images (E01), made by libewf's own ewfacquire -----------------------------

def make_e01(raw, target, compression="deflate:fast", segment="2M"):
    """An EnCase image of the file raw: target.E01, then .E02 and on when it needs more
    segments of the given size. Returns the first file's path."""
    subprocess.run(["ewfacquire", "-u", "-q", "-t", target, "-c", compression, "-S", segment,
                    "-C", "case", "-D", "Salvor test", "-E", "1", "-e", "tester", "-N", "none", raw],
                   check=True, capture_output=True)
    return target + ".E01"


def skip_unless_e01(engine):
    """Skips the calling test class when ewfacquire isn't here or the engine was built
    without libewf (Windows, for now); with SALVOR_TEST_REQUIRE_TOOLS set (Linux CI),
    fails instead."""
    missing = []
    if not have("ewfacquire"):
        missing.append("ewfacquire")
    if engine.libraries.get("ewf", "none") == "none":
        missing.append("an engine built with libewf")
    if missing:
        if os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"):
            raise AssertionError("needs " + " and ".join(missing))
        raise unittest.SkipTest("needs " + " and ".join(missing))


def every_file(folder):
    """{relative path: sha256} under folder, with / between names."""
    found = {}
    for top, dirs, files in os.walk(folder):
        for name in files:
            full = os.path.join(top, name)
            found[os.path.relpath(full, folder).replace(os.sep, "/")] = sha256(full)
    return found


def digest(data):
    return hashlib.sha256(data).hexdigest()


PHOTO = os.urandom(5000)
CLIP = os.urandom(3 * CLUSTER + 100)
NOTES = b"Shopping: bread, milk\n"
OLD_NOTES = b"Minutes of the meeting, 3 March: nothing decided.\n" * 4
GONE = os.urandom(2 * CLUSTER - 7)
TREE = {
    "DCIM": {"100CANON": {"IMG_0001.JPG": PHOTO, "Holiday at the lake.mov": CLIP}},
    "notes.txt": NOTES,
    "EMPTY": {},
}


class FatTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-files-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.image = os.path.join(cls.dir, "card.img")
        Fat16(cls.image, TREE, deleted={"OLDPIC.JPG": GONE})
        cls.before = sha256(cls.image)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        opened = self.engine.call("open_source", path=self.image)
        self.assertIn("result", opened, opened)
        (part,) = opened["result"]["partitions"]
        self.assertEqual(part["fs"], "fat16")
        self.partition = {"start": part["start"], "size": part["size"]}

    def tearDown(self):
        self.engine.close()
        self.assertEqual(sha256(self.image), self.before, "the engine changed the image")

    def ls(self, **params):
        reply = self.engine.call("list_dir", path=self.image, partition=self.partition, **params)
        self.assertIn("result", reply, reply)
        return reply["result"]

    def entry(self, listing, name):
        return next(e for e in listing["entries"] if e["name"] == name)

    def copy(self, items, **params):
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        reply = self.engine.call("copy_files", path=self.image, partition=self.partition, destination=out,
                                 items=items, **params)
        self.assertIn("result", reply, reply)
        return out, self.engine.until_finished(reply["result"]["job"])

    def item(self, listing, name, folder="/"):
        e = self.entry(listing, name)
        item = {k: e[k] for k in ("inode", "name", "kind", "size", "mode") if k in e}
        item["path"] = folder.rstrip("/") + "/" + name
        if "time" in e:
            item["time"] = e["time"]
        if e.get("deleted"):
            item["deleted"] = True
        return item

    def test_folders_and_files(self):
        root = self.ls()
        self.assertEqual(root["inode"], root["root"])
        self.assertEqual({(e["name"], e["kind"]) for e in root["entries"]},
                         {("DCIM", "folder"), ("notes.txt", "file"), ("EMPTY", "folder")})
        self.assertEqual(root["can_show"], {"deleted": True, "streams": False})
        notes = self.entry(root, "notes.txt")
        self.assertEqual(notes["size"], len(NOTES))
        # FAT keeps local time; the engine gives what TestDisk reads.
        self.assertIn("time", notes)
        dcim = self.ls(inode=self.entry(root, "DCIM")["inode"])
        canon = self.ls(inode=self.entry(dcim, "100CANON")["inode"])
        self.assertEqual({e["name"]: e["size"] for e in canon["entries"]},
                         {"IMG_0001.JPG": len(PHOTO), "Holiday at the lake.mov": len(CLIP)})

    def test_deleted_files_only_when_asked(self):
        self.assertNotIn(True, [e.get("deleted") for e in self.ls()["entries"]])
        deleted = [e for e in self.ls(deleted=True)["entries"] if e.get("deleted")]
        self.assertEqual(len(deleted), 1)
        self.assertEqual(deleted[0]["size"], len(GONE))
        # A deleted FAT file's first letter is gone; TestDisk shows _.
        self.assertTrue(deleted[0]["name"].endswith("LDPIC.JPG"), deleted[0]["name"])

    def test_copy_a_folder_keeps_the_tree(self):
        root = self.ls()
        out, finished = self.copy([self.item(root, "DCIM")])
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual((finished["copied"], finished["failures"], finished["files"]), (2, 0, 2))
        self.assertEqual(finished["bytes"], len(PHOTO) + len(CLIP))
        self.assertEqual(every_file(out), {"DCIM/100CANON/IMG_0001.JPG": digest(PHOTO),
                                           "DCIM/100CANON/Holiday at the lake.mov": digest(CLIP)})
        # The file's own date comes with it; nothing of Salvor's is left behind.
        copied = os.path.join(out, "DCIM", "100CANON", "IMG_0001.JPG")
        self.assertEqual(datetime.datetime.fromtimestamp(os.path.getmtime(copied)).date(), WHEN.date())
        self.assertEqual(os.listdir(out), ["DCIM"])
        progress = [e for e in self.engine.events if e.get("event") == "job_progress"]
        self.assertTrue(progress)
        self.assertEqual(progress[-1]["files_done"], 2)

    def test_files_from_inside_a_folder(self):
        root = self.ls()
        dcim = self.ls(inode=self.entry(root, "DCIM")["inode"])
        canon = self.ls(inode=self.entry(dcim, "100CANON")["inode"])
        photo = self.item(canon, "IMG_0001.JPG", "/DCIM/100CANON")
        out, finished = self.copy([photo])
        self.assertEqual(every_file(out), {"DCIM/100CANON/IMG_0001.JPG": digest(PHOTO)})
        # Without their folders: straight into the destination.
        out, finished = self.copy([photo, self.item(root, "notes.txt")], keep_folders=False)
        self.assertEqual(every_file(out), {"IMG_0001.JPG": digest(PHOTO), "notes.txt": digest(NOTES)})

    def test_nothing_is_written_over(self):
        root = self.ls()
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        with open(os.path.join(out, "notes.txt"), "wb") as f:
            f.write(b"mine")
        for _ in range(2):
            reply = self.engine.call("copy_files", path=self.image, partition=self.partition, destination=out,
                                     items=[self.item(root, "notes.txt"), self.item(root, "EMPTY")])
            self.assertEqual(self.engine.until_finished(reply["result"]["job"])["result"], "completed")
        self.assertEqual(every_file(out), {"notes.txt": digest(b"mine"), "notes (2).txt": digest(NOTES),
                                           "notes (3).txt": digest(NOTES)})
        # An empty folder is made once, and used again.
        self.assertTrue(os.path.isdir(os.path.join(out, "EMPTY")))
        self.assertFalse(os.path.exists(os.path.join(out, "EMPTY (2)")))

    def test_a_deleted_file_can_be_copied(self):
        gone = next(e for e in self.ls(deleted=True)["entries"] if e.get("deleted"))
        item = {"inode": gone["inode"], "name": gone["name"], "path": "/" + gone["name"], "kind": "file",
                "size": gone["size"], "deleted": True}
        out, finished = self.copy([item])
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(list(every_file(out).values()), [digest(GONE)])

    def test_treat_as(self):
        # Read as what it is: the same folders. As ext4, it isn't one.
        self.assertEqual({e["name"] for e in self.ls(treat_as="fat16")["entries"]}, {"DCIM", "notes.txt", "EMPTY"})
        reply = self.engine.call("list_dir", path=self.image, partition=self.partition, treat_as="ext4")
        if self.engine.libraries.get("ext2fs", "none") == "none":
            # A build without libext2fs (Windows, so far) can't read ext at all.
            self.assertEqual(reply["error"]["code"], "not_built", reply)
        else:
            self.assertEqual(reply["error"]["code"], "damaged", reply)
            self.assertIn("you chose", reply["error"]["message"])
        reply = self.engine.call("list_dir", path=self.image, partition=self.partition, treat_as="xfs")
        self.assertEqual(reply["error"]["code"], "bad_params", reply)

    def test_a_list_of_every_file(self):
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        listed = os.path.join(out, "card files.csv")
        finished = self.engine.job("save_file_list", path=self.image, partition=self.partition, file=listed,
                                   deleted=True)
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual((finished["files"], finished["folders"]), (4, 3))
        with open(listed, encoding="utf-8-sig", newline="") as f:
            rows = list(csv.reader(f))
        self.assertEqual(rows[0], ["Path", "Size", "Modified", "Kind", "Deleted"])
        by_path = {r[0]: r for r in rows[1:]}
        self.assertEqual(set(by_path), {"/DCIM", "/DCIM/100CANON", "/DCIM/100CANON/IMG_0001.JPG",
                                        "/DCIM/100CANON/Holiday at the lake.mov", "/notes.txt", "/EMPTY",
                                        "/_LDPIC.JPG"})
        self.assertEqual(by_path["/DCIM/100CANON/IMG_0001.JPG"][1:5],
                         [str(len(PHOTO)), WHEN.strftime("%Y-%m-%d %H:%M:%S"), "file", ""])
        self.assertEqual(by_path["/DCIM"][1], "")
        self.assertEqual(by_path["/DCIM"][3], "folder")
        self.assertEqual(by_path["/_LDPIC.JPG"][4], "yes")
        # It goes where it's asked, and nowhere that doesn't exist.
        reply = self.engine.call("save_file_list", path=self.image, partition=self.partition,
                                 file=os.path.join(out, "missing", "x.csv"))
        self.assertEqual(reply["error"]["code"], "bad_params", reply)

    def test_ntfs_deleted_is_only_for_ntfs(self):
        finished = self.engine.job("ntfs_deleted", path=self.image, partition=self.partition)
        self.assertEqual(finished["result"], "failed", finished)
        self.assertIn("only works on NTFS", finished["message"])

    def test_mistakes_are_refused(self):
        for params in ({}, {"path": self.image}, {"path": self.image, "partition": {"start": 0}},
                       {"path": self.image, "partition": self.partition, "inode": -1},
                       {"path": self.image, "partition": self.partition, "table": "dos"},
                       {"path": self.image, "partition": self.partition, "deleted": "yes"}):
            with self.subTest(params=params):
                self.assertEqual(self.engine.call("list_dir", **params)["error"]["code"], "bad_params")
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        good = {"inode": 2, "name": "x", "path": "/x", "kind": "file"}
        for params in ({"destination": out, "items": []},
                       {"destination": os.path.join(out, "missing"), "items": [good]},
                       {"destination": out, "items": [dict(good, kind="link")]},
                       {"destination": out, "items": [dict(good, path="x")]},
                       {"destination": out, "items": [dict(good, inode="2")]}):
            with self.subTest(params=params):
                reply = self.engine.call("copy_files", path=self.image, partition=self.partition, **params)
                self.assertEqual(reply["error"]["code"], "bad_params", reply)

    def test_a_partition_that_isnt_there(self):
        reply = self.engine.call("list_dir", path=self.image, partition={"start": 2048, "size": MIB})
        self.assertEqual(reply["error"]["code"], "no_partition", reply)

    def test_what_cant_be_listed_says_why(self):
        # An MBR with one Linux partition that holds nothing Salvor can read.
        blank = os.path.join(self.dir, "blank.img")
        with open(blank, "wb") as f:
            f.truncate(8 * MIB)
            f.seek(446)
            f.write(struct.pack("<B3sB3sII", 0, b"\xfe\xff\xff", 0x83, b"\xfe\xff\xff", 2048, 4096))
            f.seek(510)
            f.write(b"\x55\xaa")
        (part,) = self.engine.call("open_source", path=blank)["result"]["partitions"]
        reply = self.engine.call("list_dir", path=blank, partition={"start": part["start"], "size": part["size"]})
        self.assertEqual(reply["error"]["code"], "unsupported", reply)
        self.assertIn("Deep scan", reply["error"]["message"])


@needs("mkfs.ext4")
class Ext4Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-files-ext-", dir=os.environ.get("SALVOR_TEST_DIR"))
        tree = os.path.join(cls.dir, "tree")
        os.makedirs(os.path.join(tree, "home", "sam", "Pictures"))
        with open(os.path.join(tree, "home", "sam", "Pictures", "cat.png"), "wb") as f:
            f.write(PHOTO)
        # Fine on ext4, but not on Windows or a FAT stick.
        with open(os.path.join(tree, "home", "sam", "plan: v2?.txt"), "wb") as f:
            f.write(NOTES)
        cls.image = os.path.join(cls.dir, "ext.img")
        with open(cls.image, "wb") as f:
            f.truncate(32 * MIB)
        subprocess.run(["mkfs.ext4", "-q", "-F", "-d", tree, cls.image], check=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()
        (part,) = self.engine.call("open_source", path=self.image)["result"]["partitions"]
        self.partition = {"start": part["start"], "size": part["size"]}

    def tearDown(self):
        self.engine.close()

    def ls(self, inode=None):
        params = {"inode": inode} if inode is not None else {}
        reply = self.engine.call("list_dir", path=self.image, partition=self.partition, **params)
        self.assertIn("result", reply, reply)
        return {e["name"]: e for e in reply["result"]["entries"]}

    def test_names_windows_refuses_are_made_safe(self):
        home = self.ls(self.ls()["home"]["inode"])
        sam = home["sam"]
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        reply = self.engine.call("copy_files", path=self.image, partition=self.partition, destination=out,
                                 items=[{"inode": sam["inode"], "name": "sam", "path": "/home/sam", "kind": "folder"}])
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual(finished["result"], "completed", finished)
        self.assertEqual(every_file(out), {"home/sam/Pictures/cat.png": digest(PHOTO),
                                           "home/sam/plan_ v2_.txt": digest(NOTES)})


def ntfs_delete(image, name):
    """Deletes name from an NTFS image as far as NTFS undelete can tell: its MFT record
    no longer in use, in the record and in $MFT's bitmap. Windows would also take the
    name out of the folder's index; here it stays, as in a damaged folder, so the
    listing must step over a name whose record can't be opened. Returns the record."""
    with open(image, "r+b") as f:
        boot = f.read(512)
        sector = struct.unpack_from("<H", boot, 0x0B)[0]
        cluster = sector * boot[0x0D]
        mft = struct.unpack_from("<Q", boot, 0x30)[0] * cluster
        mirror = struct.unpack_from("<Q", boot, 0x38)[0] * cluster
        per = struct.unpack_from("<b", boot, 0x40)[0]
        size = per * cluster if per > 0 else 1 << -per

        def record(n):
            f.seek(mft + n * size)
            raw = bytearray(f.read(size))
            # The update sequence: the real last two bytes of each sector.
            usa, count = struct.unpack_from("<HH", raw, 4)
            for i in range(1, count):
                raw[i * sector - 2:i * sector] = raw[usa + 2 * i:usa + 2 * i + 2]
            return raw

        def attributes(raw):
            at = struct.unpack_from("<H", raw, 0x14)[0]
            while at + 8 <= len(raw):
                kind, length = struct.unpack_from("<II", raw, at)
                if kind == 0xFFFFFFFF or length == 0:
                    return
                yield at, kind
                at += length

        def clear_bit(where, bit):
            f.seek(where)
            byte = f.read(1)[0]
            f.seek(where)
            f.write(bytes([byte & ~(1 << bit) & 0xFF]))

        target = None
        for n in range(16, 512):
            raw = record(n)
            if raw[:4] != b"FILE" or not struct.unpack_from("<H", raw, 0x16)[0] & 1:
                continue
            for at, kind in attributes(raw):
                if kind == 0x30 and raw[at + 8] == 0:
                    value = at + struct.unpack_from("<H", raw, at + 0x14)[0]
                    length = raw[value + 0x40]
                    if raw[value + 0x42:value + 0x42 + 2 * length].decode("utf-16-le") == name:
                        target = n
            if target is not None:
                break
        assert target is not None, "no record for " + name
        clear_bit(mft + target * size + 0x16, 0)
        raw = record(0)
        for at, kind in attributes(raw):
            if kind != 0xB0:
                continue
            if raw[at + 8] == 0:
                # In $MFT's own record, which $MFTMirr copies.
                offset = at + struct.unpack_from("<H", raw, at + 0x14)[0] + target // 8
                assert offset % sector < sector - 2
                for base in (mft, mirror):
                    clear_bit(base + offset, target % 8)
            else:
                runs = at + struct.unpack_from("<H", raw, at + 0x20)[0]
                lengths, offsets = raw[runs] & 0xF, raw[runs] >> 4
                lcn = int.from_bytes(raw[runs + 1 + lengths:runs + 1 + lengths + offsets], "little", signed=True)
                clear_bit(lcn * cluster + target // 8, target % 8)
            break
        return target


@needs("mkntfs", "ntfscp")
class NtfsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-files-ntfs-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.image = os.path.join(cls.dir, "ntfs.img")
        with open(cls.image, "wb") as f:
            f.truncate(32 * MIB)
        subprocess.run(["mkntfs", "-q", "-F", "-L", "BACKUP", cls.image], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        source = os.path.join(cls.dir, "report.docx")
        with open(source, "wb") as f:
            f.write(CLIP)
        subprocess.run(["ntfscp", "-q", cls.image, source, "Quarterly report.docx"], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        # Small enough to live in its MFT record, so its data survives the delete whole.
        small = os.path.join(cls.dir, "old.txt")
        with open(small, "wb") as f:
            f.write(OLD_NOTES)
        subprocess.run(["ntfscp", "-q", cls.image, small, "Old notes.txt"], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        ntfs_delete(cls.image, "Old notes.txt")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def test_list_and_copy(self):
        engine = Engine()
        try:
            (part,) = engine.call("open_source", path=self.image)["result"]["partitions"]
            partition = {"start": part["start"], "size": part["size"]}
            reply = engine.call("list_dir", path=self.image, partition=partition)
            self.assertIn("result", reply, reply)
            entries = {e["name"]: e for e in reply["result"]["entries"]}
            self.assertEqual(reply["result"]["can_show"], {"deleted": False, "streams": True})
            # "Old notes.txt" is still in the folder's index but its record isn't in use:
            # it's left out, and the names after it are still listed.
            self.assertNotIn("Old notes.txt", entries)
            self.assertIn("Quarterly report.docx", entries, sorted(entries))
            report = entries["Quarterly report.docx"]
            self.assertEqual(report["size"], len(CLIP))
            # NTFS's own files ($MFT…) only in Expert mode.
            self.assertNotIn("$MFT", entries)
            system = engine.call("list_dir", path=self.image, partition=partition, system=True)["result"]
            self.assertIn("$MFT", [e["name"] for e in system["entries"]])
            out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
            reply = engine.call("copy_files", path=self.image, partition=partition, destination=out,
                                items=[{"inode": report["inode"], "name": report["name"], "kind": "file",
                                        "path": "/Quarterly report.docx", "size": report["size"]}])
            finished = engine.until_finished(reply["result"]["job"])
            self.assertEqual(finished["result"], "completed", finished)
            self.assertEqual(every_file(out), {"Quarterly report.docx": digest(CLIP)})
        finally:
            engine.close()

    def test_deleted_files_found_and_recovered(self):
        engine = Engine()
        try:
            (part,) = engine.call("open_source", path=self.image)["result"]["partitions"]
            partition = {"start": part["start"], "size": part["size"]}
            finished = engine.job("ntfs_deleted", path=self.image, partition=partition)
            self.assertEqual(finished["result"], "completed", finished)
            found = [e for e in finished["entries"] if e["name"] == "Old notes.txt"]
            self.assertEqual(len(found), 1, finished["entries"])
            old = found[0]
            self.assertEqual((old["kind"], old["size"]), ("file", len(OLD_NOTES)))
            self.assertNotIn("Quarterly report.docx", [e["name"] for e in finished["entries"]])
            out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
            finished = engine.job("copy_files", path=self.image, partition=partition, destination=out,
                                  keep_folders=False,
                                  items=[{"inode": old["inode"], "name": old["name"], "kind": "file",
                                          "path": "/" + old["name"], "size": old["size"], "undelete": True}])
            self.assertEqual(finished["result"], "completed", finished)
            self.assertEqual(finished["copied"], 1, finished)
            self.assertEqual(every_file(out), {"Old notes.txt": digest(OLD_NOTES)})
        finally:
            engine.close()


class EwfTests(unittest.TestCase):
    """The FAT16 card as an EnCase image cut into 2 MiB segments (.E01 to .E09), read
    through libewf: the same folders and files as the raw image. Salvor only reads an
    E01: its file holds compressed chunks, not the drive's sectors."""

    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-e01-", dir=os.environ.get("SALVOR_TEST_DIR"))
        engine = Engine()
        try:
            skip_unless_e01(engine)
        except BaseException:
            shutil.rmtree(cls.dir, ignore_errors=True)
            raise
        finally:
            engine.close()
        cls.raw = os.path.join(cls.dir, "card.img")
        Fat16(cls.raw, TREE, deleted={"OLDPIC.JPG": GONE})
        # Uncompressed, so the 16 MiB card needs several segments.
        cls.image = make_e01(cls.raw, os.path.join(cls.dir, "card"), compression="deflate:none")
        cls.segments = sorted(n for n in os.listdir(cls.dir) if n.startswith("card.E"))
        cls.before = {n: sha256(os.path.join(cls.dir, n)) for n in cls.segments}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.dir, ignore_errors=True)

    def setUp(self):
        self.engine = Engine()

    def tearDown(self):
        self.engine.close()
        self.assertEqual({n: sha256(os.path.join(self.dir, n)) for n in self.segments}, self.before,
                         "the engine changed the E01")

    def test_opened_as_a_drive_that_is_only_read(self):
        self.assertGreater(len(self.segments), 2, self.segments)
        reply = self.engine.call("open_source", path=self.image)
        self.assertIn("result", reply, reply)
        opened = reply["result"]
        source = opened["source"]
        self.assertEqual(source["size"], TOTAL * SECTOR)
        self.assertEqual((source["image"], source["ewf"], source["read_only"]), (True, True, True))
        codes = [w["code"] for w in opened["warnings"]]
        self.assertIn("ewf", codes)
        self.assertNotIn("read_only", codes)
        self.assertEqual([p["fs"] for p in opened["partitions"]], ["fat16"])
        # The raw image is a plain one.
        raw = self.engine.call("open_source", path=self.raw)["result"]
        self.assertFalse(raw["source"]["ewf"])
        self.assertNotIn("ewf", [w["code"] for w in raw["warnings"]])

    def test_files_read_across_the_segments(self):
        (part,) = self.engine.call("open_source", path=self.image)["result"]["partitions"]
        partition = {"start": part["start"], "size": part["size"]}

        def ls(**params):
            reply = self.engine.call("list_dir", path=self.image, partition=partition, **params)
            self.assertIn("result", reply, reply)
            return reply["result"]

        root = ls(deleted=True)
        names = {e["name"]: e for e in root["entries"]}
        self.assertTrue({"DCIM", "notes.txt", "EMPTY"} <= set(names), sorted(names))
        gone = next(e for e in root["entries"] if e.get("deleted"))
        items = []
        for e, deleted in ((names["DCIM"], False), (names["notes.txt"], False), (gone, True)):
            item = {k: e[k] for k in ("inode", "name", "kind", "size", "mode") if k in e}
            item["path"] = "/" + e["name"]
            if deleted:
                item["deleted"] = True
            items.append(item)
        out = tempfile.mkdtemp(prefix="out-", dir=self.dir)
        reply = self.engine.call("copy_files", path=self.image, partition=partition, destination=out, items=items)
        self.assertIn("result", reply, reply)
        finished = self.engine.until_finished(reply["result"]["job"])
        self.assertEqual((finished["result"], finished["failures"]), ("completed", 0), finished)
        self.assertEqual(every_file(out), {"DCIM/100CANON/IMG_0001.JPG": digest(PHOTO),
                                           "DCIM/100CANON/Holiday at the lake.mov": digest(CLIP),
                                           "notes.txt": digest(NOTES),
                                           gone["name"]: digest(GONE)})

    def test_copied_to_a_plain_image(self):
        # What Overview advises before a repair: Create image, from the E01 to a plain one.
        out = os.path.join(tempfile.mkdtemp(prefix="out-", dir=self.dir), "card copy.img")
        done = self.engine.job("create_image", path=self.image, destination=out)
        self.assertEqual((done["result"], done["read_errors"]), ("completed", 0), done)
        self.assertEqual(sha256(out), sha256(self.raw))

    def test_nothing_is_written_to_it(self):
        with open(self.raw, "rb") as f:
            boot = f.read(SECTOR)
        changed = bytearray(boot)
        changed[3:11] = b"SALVOR  "
        change = {"offset": 0, "old": base64.b64encode(boot).decode(),
                  "new": base64.b64encode(bytes(changed)).decode()}
        backup = os.path.join(self.dir, "backup.json")
        reply = self.engine.call("commit", path=self.image, changes=[change], backup=backup)
        self.assertEqual(reply.get("error", {}).get("code"), "ewf_image", reply)
        self.assertIn("Create image", reply["error"]["message"])
        self.assertFalse(os.path.exists(backup))
        reply = self.engine.call("undo", path=self.image, changes=[change])
        self.assertEqual(reply.get("error", {}).get("code"), "ewf_image", reply)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
