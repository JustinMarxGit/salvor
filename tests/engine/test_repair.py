#!/usr/bin/env python3
"""Repair: TestDisk's boot sector tools run on a staging disk (check_boot, stage_repair,
ext_superblocks). Filesystems made by mkfs inside an MBR image are damaged on purpose;
each repair must come back as changes that, written to the image, put back what mkfs
wrote (or, for a rebuilt boot sector, the fields that matter).

    python3 -I tests/engine/test_repair.py path/to/salvor-engine

Needs sfdisk, plus mkfs.vfat and mtools, mkfs.exfat, mkntfs and ntfscp, or mkfs.ext4
for each filesystem's tests; those are skipped without them unless
SALVOR_TEST_REQUIRE_TOOLS is set. FAT and NTFS filesystems get files (mtools, ntfscp):
TestDisk rebuilds a boot sector and picks a side in Repair MFT from what it finds, and an
empty filesystem gives it nothing to go on.
"""
import base64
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
SECTOR = 512
START = 2048            # the partition's first sector
FS_MIB = 64


def have(*tools):
    return all(shutil.which(t) for t in tools)


def needs(*tools):
    return unittest.skipUnless(have(*tools) or os.environ.get("SALVOR_TEST_REQUIRE_TOOLS"),
                               "needs " + " and ".join(tools))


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


def apply(image, changes):
    """Writes changes to an image, as commit would."""
    with open(image, "r+b") as f:
        for c in changes:
            f.seek(c["offset"])
            f.write(base64.b64decode(c["new"]))


def read(image, offset, size):
    with open(image, "rb") as f:
        f.seek(offset)
        return f.read(size)


def write(image, offset, data):
    with open(image, "r+b") as f:
        f.seek(offset)
        f.write(data)


def fat32_fields(bs):
    """The fields a FAT32 boot sector needs for the filesystem to open."""
    return {
        "bytes_per_sector": struct.unpack_from("<H", bs, 0x0B)[0],
        "sectors_per_cluster": bs[0x0D],
        "reserved": struct.unpack_from("<H", bs, 0x0E)[0],
        "fats": bs[0x10],
        "fat_length": struct.unpack_from("<I", bs, 0x24)[0],
        "root_cluster": struct.unpack_from("<I", bs, 0x2C)[0],
    }


def fat16_fields(bs):
    return {
        "bytes_per_sector": struct.unpack_from("<H", bs, 0x0B)[0],
        "sectors_per_cluster": bs[0x0D],
        "reserved": struct.unpack_from("<H", bs, 0x0E)[0],
        "fats": bs[0x10],
        "dir_entries": struct.unpack_from("<H", bs, 0x11)[0],
        "fat_length": struct.unpack_from("<H", bs, 0x16)[0],
    }


def ntfs_fields(bs):
    return {
        "bytes_per_sector": struct.unpack_from("<H", bs, 0x0B)[0],
        "sectors_per_cluster": bs[0x0D],
        "mft_lcn": struct.unpack_from("<Q", bs, 0x30)[0],
        "mftmirr_lcn": struct.unpack_from("<Q", bs, 0x38)[0],
        "clusters_per_mft_record": bs[0x40],
    }


class RepairTests(unittest.TestCase):
    def setUp(self):
        base = os.environ.get("SALVOR_TEST_DIR") or None
        self.dir = tempfile.mkdtemp(prefix="salvor-repair-", dir=base)
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.engine = Engine()
        self.addCleanup(self.engine.close)

    def image(self, part_type, *mkfs, size_mib=FS_MIB, files=False):
        """An MBR image with one partition of part_type at sector START, formatted by mkfs,
        with folders and files when files is set (FAT, by mtools)."""
        image = os.path.join(self.dir, "disk.img")
        fs = os.path.join(self.dir, "fs.img")
        with open(image, "wb") as f:
            f.truncate((size_mib + 2) * MIB)
        subprocess.run(["sfdisk", "-q", image], input=f"start={START}, size={size_mib * MIB // SECTOR}, type={part_type}\n",
                       text=True, check=True, capture_output=True)
        with open(fs, "wb") as f:
            f.truncate(size_mib * MIB)
        if mkfs:
            subprocess.run([*mkfs, fs], check=True, capture_output=True)
        if files:
            (self.fill_ntfs if mkfs[0] == "mkntfs" else self.fill_fat)(fs)
        with open(fs, "rb") as src, open(image, "r+b") as dst:
            dst.seek(START * SECTOR)
            shutil.copyfileobj(src, dst)
        os.remove(fs)
        self.part_offset = START * SECTOR
        return image

    def fill_fat(self, fs):
        note = os.path.join(self.dir, "note.txt")
        with open(note, "w") as f:
            f.write("Salvor keeps what it finds.\n" * 400)
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
        for folder in ("::/Photos", "::/Photos/2026", "::/Documents", "::/Music"):
            subprocess.run(["mmd", "-i", fs, folder], check=True, capture_output=True, env=env)
        for target in ("::/readme.txt", "::/Documents/letter.txt", "::/Photos/2026/list.txt"):
            subprocess.run(["mcopy", "-i", fs, note, target], check=True, capture_output=True, env=env)

    def fill_ntfs(self, fs):
        # Repair MFT only takes a side when one copy lists more than "." and ".." in the root.
        note = os.path.join(self.dir, "note.txt")
        with open(note, "w") as f:
            f.write("Salvor keeps what it finds.\n" * 400)
        for name in ("readme.txt", "letter.txt", "list.txt"):
            subprocess.run(["ntfscp", "-q", fs, note, name], check=True, capture_output=True)

    def partition(self, image):
        reply = self.engine.call("check_partitions", path=image)
        self.assertIn("result", reply, reply)
        parts = reply["result"]["partitions"]
        self.assertEqual(len(parts), 1, parts)
        return parts[0]

    def check(self, image, part, **params):
        reply = self.engine.call("check_boot", path=image, partition=part, **params)
        self.assertIn("result", reply, reply)
        return reply["result"]

    def stage(self, image, part, action, **params):
        done = self.engine.job("stage_repair", path=image, partition=part, action=action, **params)
        return done

    def repaired(self, image, part, action, **params):
        with open(image, "rb") as f:
            before = f.read()
        done = self.stage(image, part, action, **params)
        self.assertEqual(done.get("result"), "completed", done)
        self.assertTrue(done["changed"], done)
        with open(image, "rb") as f:
            self.assertEqual(f.read(), before, "staging wrote to the image")
        apply(image, done["changes"])
        return done

    # ---- FAT32 -------------------------------------------------------------------------

    @needs("sfdisk", "mkfs.vfat")
    def test_fat32_healthy_offers_what_testdisk_offers(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        state = self.check(image, self.partition(image))
        self.assertEqual(state["kind"], "fat32")
        self.assertEqual((state["boot"], state["backup"], state["identical"]), ("ok", "ok", True), state)
        self.assertTrue(state["fs_known"], state)
        # TestDisk's "DRCL": both copies agree, so neither is offered over the other.
        self.assertEqual(state["actions"], ["dump", "rebuild", "repair_fat", "list"])
        self.assertIn("Sectors are identical.", state["lines"])
        boot, backup = state["sectors"]
        self.assertEqual((boot["name"], boot["offset"]), ("boot", self.part_offset))
        self.assertEqual((backup["name"], backup["offset"]), ("backup", self.part_offset + 6 * SECTOR))
        self.assertEqual(base64.b64decode(boot["bytes"]), read(image, self.part_offset, 3 * SECTOR))

    @needs("sfdisk", "mkfs.vfat")
    def test_a_partition_named_by_its_place_in_the_table(self):
        # As the Repair tab sends it, from open_source: the first sector and the size.
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        write(image, self.part_offset, bytes(SECTOR))
        place = {"start": START, "size": FS_MIB * MIB}
        state = self.check(image, place)
        self.assertEqual((state["kind"], state["boot"], state["backup"]), ("fat32", "bad", "ok"), state)
        # The table's type says FAT32, but the boot sector that would say which FAT it
        # is is the damaged one: TestDisk won't put the backup back until it's told.
        self.assertFalse(state["fs_known"], state)
        self.assertNotIn("copy_from_backup", state["actions"])
        state = self.check(image, place, treat_as="fat32")
        self.assertTrue(state["fs_known"], state)
        self.assertIn("copy_from_backup", state["actions"])
        self.repaired(image, place, "copy_from_backup", treat_as="fat32")
        state = self.check(image, place)
        self.assertEqual(state["boot"], "ok")
        self.assertTrue(state["fs_known"], state)
        reply = self.engine.call("check_boot", path=image, partition={"start": START + 8, "size": FS_MIB * MIB})
        self.assertEqual(reply["error"]["code"], "no_partition", reply)

    @needs("sfdisk", "mkfs.vfat", "mmd", "mcopy")
    def test_files_read_through_a_repair_before_it_is_written(self):
        # The Repair tab's preview: the partition's files, read with the prepared changes.
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR", files=True)
        write(image, self.part_offset, bytes(SECTOR))
        with open(image, "rb") as f:
            damaged = f.read()
        place = {"start": START, "size": FS_MIB * MIB}
        reply = self.engine.call("list_dir", path=image, partition=place)
        self.assertIn("error", reply, reply)
        done = self.stage(image, place, "copy_from_backup", treat_as="fat32")
        self.assertEqual(done.get("result"), "completed", done)
        reply = self.engine.call("list_dir", path=image, partition=place, changes=done["changes"],
                                 treat_as="fat32")
        self.assertIn("result", reply, reply)
        names = {e["name"] for e in reply["result"]["entries"] if not e.get("deleted")}
        self.assertTrue({"Photos", "Documents", "Music"} <= {n for n in names}, names)
        self.assertTrue(any(n.lower() == "readme.txt" for n in names), names)
        with open(image, "rb") as f:
            self.assertEqual(f.read(), damaged, "the preview wrote to the image")

    @needs("sfdisk", "mkfs.vfat")
    def test_fat32_boot_sector_from_its_backup(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        part = self.partition(image)
        good = read(image, self.part_offset, 3 * SECTOR)
        write(image, self.part_offset, bytes(SECTOR))
        state = self.check(image, part)
        self.assertEqual((state["boot"], state["backup"]), ("bad", "ok"), state)
        self.assertIn("copy_from_backup", state["actions"])
        self.assertNotIn("copy_to_backup", state["actions"])
        done = self.repaired(image, part, "copy_from_backup")
        self.assertEqual(read(image, self.part_offset, 3 * SECTOR), good)
        self.assertEqual(done["after"]["boot"], "ok", done["after"])
        self.assertTrue(done["after"]["identical"], done["after"])
        self.assertEqual([a["site"] for a in done["asked"]], ["fat32.copy_from_backup"])
        self.assertTrue(all(a["answer"] for a in done["asked"]))

    @needs("sfdisk", "mkfs.vfat")
    def test_a_repair_written_then_undone(self):
        # As the app writes one: commit with a backup, then undo from that backup.
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        part = self.partition(image)
        write(image, self.part_offset, bytes(SECTOR))
        with open(image, "rb") as f:
            damaged = f.read()
        done = self.stage(image, part, "copy_from_backup")
        self.assertEqual(done.get("result"), "completed", done)
        backup = os.path.join(self.dir, "repair-backup.json")
        reply = self.engine.call("commit", path=image, changes=done["changes"], backup=backup)
        self.assertIn("result", reply, reply)
        self.assertEqual(self.check(image, part)["boot"], "ok")
        with open(backup, encoding="utf-8") as f:
            saved = json.load(f)
        reply = self.engine.call("undo", path=image, changes=saved["changes"], size=saved["size"])
        self.assertIn("result", reply, reply)
        with open(image, "rb") as f:
            self.assertEqual(f.read(), damaged)

    @needs("sfdisk", "mkfs.vfat")
    def test_fat32_backup_from_the_boot_sector(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        part = self.partition(image)
        good = read(image, self.part_offset + 6 * SECTOR, 3 * SECTOR)
        write(image, self.part_offset + 6 * SECTOR, bytes(SECTOR))
        state = self.check(image, part)
        self.assertEqual((state["boot"], state["backup"]), ("ok", "bad"), state)
        self.repaired(image, part, "copy_to_backup")
        self.assertEqual(read(image, self.part_offset + 6 * SECTOR, 3 * SECTOR), good)

    @needs("sfdisk", "mkfs.vfat")
    def test_what_isnt_offered_is_refused(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        part = self.partition(image)
        done = self.stage(image, part, "copy_to_backup")
        self.assertEqual((done["result"], done["code"]), ("failed", "not_offered"), done)
        done = self.stage(image, part, "repair_mft")
        self.assertEqual((done["result"], done["code"]), ("failed", "not_offered"), done)

    @needs("sfdisk", "mkfs.vfat", "mmd", "mcopy")
    def test_fat32_rebuilt_from_the_filesystem(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR", files=True)
        part = self.partition(image)
        good = fat32_fields(read(image, self.part_offset, SECTOR))
        write(image, self.part_offset, bytes(SECTOR))
        write(image, self.part_offset + 6 * SECTOR, bytes(SECTOR))
        state = self.check(image, part)
        self.assertEqual((state["boot"], state["backup"]), ("bad", "bad"), state)
        self.assertEqual(state["actions"], ["dump", "rebuild"])
        done = self.stage(image, part, "rebuild")
        self.assertEqual(done["result"], "completed", done)
        self.assertTrue(done["changed"], done)
        # Before writing, the staged result already reads as a good boot sector.
        staged = self.check(image, part, changes=done["changes"])
        self.assertEqual(staged["boot"], "ok", staged)
        apply(image, done["changes"])
        self.assertEqual(fat32_fields(read(image, self.part_offset, SECTOR)), good)

    @needs("sfdisk", "mkfs.vfat", "mmd", "mcopy")
    def test_fat32_rebuild_settings_in_expert_mode(self):
        # numbers (here empty) runs Rebuild in Expert mode: TestDisk's questions for its
        # settings come back with what it found, and where it found FATs.
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR", files=True)
        part = self.partition(image)
        good = fat32_fields(read(image, self.part_offset, SECTOR))
        write(image, self.part_offset, bytes(SECTOR))
        write(image, self.part_offset + 6 * SECTOR, bytes(SECTOR))
        done = self.stage(image, part, "rebuild", numbers={})
        self.assertEqual(done["result"], "completed", done)
        found = {n["site"]: n for n in done["numbers"]}
        self.assertEqual(list(found)[:2], ["fat.fat1", "fat.fat2"], done["numbers"])
        self.assertEqual(found["fat.fat1"]["found"], good["reserved"])
        self.assertEqual(found["fat.fat2"]["found"], good["reserved"] + good["fat_length"])
        self.assertEqual(found["fat.cluster_size"]["found"], good["sectors_per_cluster"])
        self.assertEqual((found["fat.cluster_size"]["min"], found["fat.cluster_size"]["max"]), (0, 128))
        self.assertEqual(found["fat.root_cluster"]["found"], good["root_cluster"])
        for n in done["numbers"]:
            self.assertEqual(n["used"], n["found"], n)
            self.assertTrue(n["question"], n)
        self.assertIn({"fat": 32, "sector": good["reserved"]},
                      [{"fat": f["fat"], "sector": f["sector"]} for f in done["fat_locations"]])
        apply(image, done["changes"])
        self.assertEqual(fat32_fields(read(image, self.part_offset, SECTOR)), good)

    @needs("sfdisk", "mkfs.vfat", "mmd", "mcopy")
    def test_fat32_rebuilt_with_a_chosen_cluster_size(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR", files=True)
        part = self.partition(image)
        good = fat32_fields(read(image, self.part_offset, SECTOR))
        write(image, self.part_offset, bytes(SECTOR))
        write(image, self.part_offset + 6 * SECTOR, bytes(SECTOR))
        chosen = good["sectors_per_cluster"] * 2
        done = self.stage(image, part, "rebuild", numbers={"fat.cluster_size": chosen})
        self.assertEqual(done["result"], "completed", done)
        size = next(n for n in done["numbers"] if n["site"] == "fat.cluster_size")
        self.assertEqual((size["found"], size["used"]), (good["sectors_per_cluster"], chosen))
        staged = {c["offset"]: base64.b64decode(c["new"]) for c in done["changes"]}
        self.assertEqual(staged[self.part_offset][0x0D], chosen)
        # A number past TestDisk's limits is not used: TestDisk's own is.
        done = self.stage(image, part, "rebuild", numbers={"fat.cluster_size": 300})
        size = next(n for n in done["numbers"] if n["site"] == "fat.cluster_size")
        self.assertEqual(size["used"], good["sectors_per_cluster"])

    @needs("sfdisk", "mkfs.vfat", "mmd", "mcopy", "mdir")
    def test_fat32_rebuilt_with_a_new_root_folder(self):
        # With the root folder gone too, TestDisk offers (in Expert mode) a new one made
        # from the first-level folders it finds. It's a choice, so it's answered no
        # unless the request says yes.
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR", files=True)
        part = self.partition(image)
        good = fat32_fields(read(image, self.part_offset, SECTOR))
        data = self.part_offset + (good["reserved"] + good["fats"] * good["fat_length"]) * SECTOR
        root = data + (good["root_cluster"] - 2) * good["sectors_per_cluster"] * SECTOR
        write(image, root, bytes(good["sectors_per_cluster"] * SECTOR))
        write(image, self.part_offset, bytes(SECTOR))
        write(image, self.part_offset + 6 * SECTOR, bytes(SECTOR))
        done = self.stage(image, part, "rebuild", numbers={})
        asked = {a["site"]: a["answer"] for a in done.get("asked", [])}
        self.assertIs(asked.get("fat.new_root_cluster"), False, done)
        self.assertNotIn("fat.new_root_cluster.write", asked)
        done = self.stage(image, part, "rebuild", numbers={},
                          answers={"fat.new_root_cluster": True, "fat.new_root_cluster.write": True})
        self.assertEqual(done["result"], "completed", done)
        asked = {a["site"]: a["answer"] for a in done["asked"]}
        self.assertEqual((asked["fat.new_root_cluster"], asked["fat.new_root_cluster.write"]), (True, True), done)
        apply(image, done["changes"])
        rebuilt = fat32_fields(read(image, self.part_offset, SECTOR))
        self.assertNotEqual(rebuilt["root_cluster"], good["root_cluster"])
        env = dict(os.environ, MTOOLS_SKIP_CHECK="1")
        listing = subprocess.run(["mdir", "-/", "-b", "-i", f"{image}@@{self.part_offset}", "::/"],
                                 check=True, capture_output=True, text=True, env=env).stdout.split()
        # The folders' names were in the old root: TestDisk names them DIR00001… The files
        # in them are reachable again (an empty folder has nothing to be found by).
        self.assertIn("::/DIR00001/", listing)
        files = sorted(name.split("/")[-1] for name in listing if name.endswith(".txt"))
        self.assertEqual(files, ["letter.txt", "list.txt"], listing)

    def test_numbers_are_for_rebuild_only(self):
        image = os.path.join(self.dir, "plain.img")
        with open(image, "wb") as f:
            f.truncate(4 * MIB)
        for action, numbers in (("copy_from_backup", {}), ("rebuild", {"fat.cluster_size": "8"}),
                                ("rebuild", {"fat.cluster_size": -1}), ("rebuild", [8])):
            reply = self.engine.call("stage_repair", path=image, partition={"start": 0, "size": 4 * MIB},
                                     action=action, numbers=numbers)
            self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (action, numbers, reply))

    @needs("sfdisk", "mkfs.vfat")
    def test_fat_tables_put_back_in_agreement(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        part = self.partition(image)
        bs = read(image, self.part_offset, SECTOR)
        reserved = struct.unpack_from("<H", bs, 0x0E)[0]
        fat_length = struct.unpack_from("<I", bs, 0x24)[0]
        fat1 = self.part_offset + reserved * SECTOR
        fat2 = fat1 + fat_length * SECTOR
        good = read(image, fat1, SECTOR)
        # Cluster numbers past the end of this small filesystem: FAT 1 is the damaged one.
        write(image, fat1 + 16 * 4, struct.pack("<8I", *([0x0FFFFF00] * 8)))
        done = self.repaired(image, part, "repair_fat")
        self.assertEqual(read(image, fat1, SECTOR), good)
        self.assertEqual(read(image, fat1, SECTOR), read(image, fat2, SECTOR))
        self.assertIn("fat_repair.copy_fat", [a["site"] for a in done["asked"]], done["asked"])

    @needs("sfdisk", "mkfs.vfat")
    def test_pending_changes_are_seen(self):
        image = self.image("c", "mkfs.vfat", "-F", "32", "-n", "SALVOR")
        part = self.partition(image)
        write(image, self.part_offset, bytes(SECTOR))
        done = self.stage(image, part, "copy_from_backup")
        # A second repair starts from the first one's changes, and returns both.
        state = self.check(image, part, changes=done["changes"])
        self.assertEqual(state["boot"], "ok", state)
        again = self.stage(image, part, "rebuild", changes=done["changes"])
        self.assertEqual(again["result"], "completed", again)
        self.assertGreaterEqual(len(again["changes"]), 1)
        covered = {c["offset"] for c in again["changes"]}
        self.assertIn(self.part_offset, covered)

    # ---- FAT16 -------------------------------------------------------------------------

    @needs("sfdisk", "mkfs.vfat", "mmd", "mcopy")
    def test_fat16_rebuilt(self):
        image = self.image("6", "mkfs.vfat", "-F", "16", "-n", "SALVOR", files=True)
        part = self.partition(image)
        good = fat16_fields(read(image, self.part_offset, SECTOR))
        state = self.check(image, part)
        self.assertEqual(state["kind"], "fat12_16")
        self.assertEqual((state["boot"], state["backup"], state["identical"]), ("ok", None, None), state)
        self.assertEqual(state["actions"], ["dump", "rebuild", "repair_fat", "list"])
        self.assertEqual(len(state["sectors"]), 1)
        write(image, self.part_offset, bytes(SECTOR))
        self.repaired(image, part, "rebuild")
        self.assertEqual(fat16_fields(read(image, self.part_offset, SECTOR)), good)

    @needs("sfdisk", "mkfs.vfat")
    def test_fat16_root_directory_cleared_in_expert_mode(self):
        image = self.image("6", "mkfs.vfat", "-F", "16", "-n", "SALVOR")
        part = self.partition(image)
        bs = read(image, self.part_offset, SECTOR)
        reserved, fats = struct.unpack_from("<H", bs, 0x0E)[0], bs[0x10]
        dir_entries, fat_length = struct.unpack_from("<H", bs, 0x11)[0], struct.unpack_from("<H", bs, 0x16)[0]
        root = self.part_offset + (reserved + fats * fat_length) * SECTOR
        root_size = dir_entries * 32
        self.assertNotIn("init_root", self.check(image, part)["actions"])
        self.assertIn("init_root", self.check(image, part, expert=True)["actions"])
        # An entry whose name starts with a space is one TestDisk calls broken.
        write(image, root, b" " * root_size)
        done = self.repaired(image, part, "init_root", expert=True)
        self.assertEqual(read(image, root, root_size), bytes(root_size))
        self.assertEqual([a["site"] for a in done["asked"]], ["fat.init_root"])

    # ---- NTFS --------------------------------------------------------------------------

    @needs("sfdisk", "mkntfs", "ntfscp")
    def test_ntfs_boot_sector_from_its_backup(self):
        image = self.image("7", "mkntfs", "-q", "-F", "-L", "SALVOR", files=True)
        part = self.partition(image)
        good = read(image, self.part_offset, SECTOR)
        state = self.check(image, part)
        self.assertEqual(state["kind"], "ntfs")
        self.assertEqual((state["boot"], state["backup"], state["identical"]), ("ok", "ok", True), state)
        self.assertEqual(state["actions"], ["dump", "rebuild", "repair_mft", "list"])
        write(image, self.part_offset, bytes(SECTOR))
        state = self.check(image, part)
        self.assertEqual((state["boot"], state["backup"]), ("bad", "ok"), state)
        self.repaired(image, part, "copy_from_backup")
        self.assertEqual(read(image, self.part_offset, SECTOR), good)

    @needs("sfdisk", "mkntfs", "ntfscp")
    def test_ntfs_rebuilt_from_the_mft(self):
        image = self.image("7", "mkntfs", "-q", "-F", "-L", "SALVOR", files=True)
        part = self.partition(image)
        good = ntfs_fields(read(image, self.part_offset, SECTOR))
        end = self.part_offset + FS_MIB * MIB - SECTOR
        write(image, self.part_offset, bytes(SECTOR))
        write(image, end, bytes(SECTOR))
        done = self.stage(image, part, "rebuild")
        self.assertEqual(done["result"], "completed", done)
        self.assertTrue(done["changed"], done)
        apply(image, done["changes"])
        self.assertEqual(ntfs_fields(read(image, self.part_offset, SECTOR)), good)
        self.assertEqual(self.check(image, part)["boot"], "ok")

    @needs("sfdisk", "mkntfs", "ntfscp")
    def test_ntfs_rebuild_settings_in_expert_mode(self):
        image = self.image("7", "mkntfs", "-q", "-F", "-L", "SALVOR", files=True)
        part = self.partition(image)
        good = ntfs_fields(read(image, self.part_offset, SECTOR))
        end = self.part_offset + FS_MIB * MIB - SECTOR
        write(image, self.part_offset, bytes(SECTOR))
        write(image, end, bytes(SECTOR))
        done = self.stage(image, part, "rebuild", numbers={})
        self.assertEqual(done["result"], "completed", done)
        found = {n["site"]: n["found"] for n in done["numbers"]}
        self.assertEqual(list(found), ["ntfs_adv.sectors_per_cluster", "ntfs_adv.mft_lcn",
                                       "ntfs_adv.mftmirr_lcn", "ntfs_adv.mft_record_size"], done["numbers"])
        self.assertEqual(found["ntfs_adv.sectors_per_cluster"], good["sectors_per_cluster"])
        self.assertEqual(found["ntfs_adv.mft_lcn"], good["mft_lcn"])
        self.assertEqual(found["ntfs_adv.mftmirr_lcn"], good["mftmirr_lcn"])
        self.assertEqual(found["ntfs_adv.mft_record_size"], 1024)
        # The MFT TestDisk finds first is taken, as without Expert mode.
        self.assertTrue(any(a["site"].startswith("ntfs_adv.use_mft") and a["answer"] for a in done["asked"]), done["asked"])
        self.assertNotIn("fat_locations", done)
        apply(image, done["changes"])
        self.assertEqual(ntfs_fields(read(image, self.part_offset, SECTOR)), good)
        self.assertEqual(self.check(image, part)["boot"], "ok")

    @needs("sfdisk", "mkntfs", "ntfscp")
    def test_ntfs_mft_mirror_put_back_from_the_mft(self):
        image = self.image("7", "mkntfs", "-q", "-F", "-L", "SALVOR", files=True)
        part = self.partition(image)
        f = ntfs_fields(read(image, self.part_offset, SECTOR))
        cluster = f["bytes_per_sector"] * f["sectors_per_cluster"]
        mft = self.part_offset + f["mft_lcn"] * cluster
        mirror = self.part_offset + f["mftmirr_lcn"] * cluster
        good = read(image, mirror, 4096)
        self.assertEqual(good, read(image, mft, 4096))
        write(image, mirror, b"\x5A" * 1024)       # its $MFT record
        done = self.repaired(image, part, "repair_mft")
        self.assertEqual(read(image, mirror, 4096), good)
        self.assertIn("ntfs_fix.mirror_from_mft", [a["site"] for a in done["asked"]], done)

    def ntfs_copies(self):
        """An NTFS image with files: its partition, and where its MFT and the mirror are."""
        image = self.image("7", "mkntfs", "-q", "-F", "-L", "SALVOR", files=True)
        f = ntfs_fields(read(image, self.part_offset, SECTOR))
        cluster = f["bytes_per_sector"] * f["sectors_per_cluster"]
        return (image, self.partition(image), self.part_offset + f["mft_lcn"] * cluster,
                self.part_offset + f["mftmirr_lcn"] * cluster)

    @needs("sfdisk", "mkntfs", "ntfscp")
    def test_ntfs_mft_side_chosen_when_both_copies_read(self):
        # The copies differ in the unused end of a record, so TestDisk lists the files with
        # either and can't tell which is right. In Expert mode it asks; nothing is taken
        # for granted.
        image, part, mft, mirror = self.ntfs_copies()
        write(image, mirror + 1024 + 900, b"\x5A" * 8)
        first, second = read(image, mft, 4096), read(image, mirror, 4096)
        self.assertNotEqual(first, second)
        words = "Both MFT seems ok but they don't match, use chkdsk."
        done = self.stage(image, part, "repair_mft")
        self.assertEqual((done["result"], done["changed"], done["asked"]), ("completed", False, []), done)
        self.assertIn(words, " ".join(done["messages"]))
        done = self.stage(image, part, "repair_mft", expert=True)
        self.assertEqual((done["result"], done["changed"]), ("completed", False), done)
        self.assertIn(words, " ".join(done["messages"]))
        self.assertEqual([(a["site"], a["answer"]) for a in done["asked"]],
                         [("ntfs_fix.choose_mirror", False), ("ntfs_fix.choose_mft", False)])
        # Outside Expert mode TestDisk doesn't ask, so an answer changes nothing.
        done = self.stage(image, part, "repair_mft", answers={"ntfs_fix.choose_mirror": True})
        self.assertFalse(done["changed"], done)
        for site, at, wanted in (("ntfs_fix.choose_mirror", mft, second), ("ntfs_fix.choose_mft", mirror, first)):
            with self.subTest(site=site):
                write(image, mft, first)
                write(image, mirror, second)
                self.repaired(image, part, "repair_mft", expert=True, answers={site: True})
                self.assertEqual(read(image, at, 4096), wanted)
                self.assertEqual(read(image, mft, 4096), read(image, mirror, 4096))

    @needs("sfdisk", "mkntfs", "ntfscp")
    def test_ntfs_mft_side_chosen_when_neither_copy_reads(self):
        image, part, mft, mirror = self.ntfs_copies()
        write(image, mft, bytes(1024))
        write(image, mirror, b"\x5A" * 1024)
        done = self.stage(image, part, "repair_mft", expert=True)
        self.assertFalse(done["changed"], done)
        self.assertIn("MFT and MFT mirror are bad", " ".join(done["messages"]))
        self.assertEqual([a["site"] for a in done["asked"]], ["ntfs_fix.choose_mirror", "ntfs_fix.choose_mft"])
        self.repaired(image, part, "repair_mft", expert=True, answers={"ntfs_fix.choose_mirror": True})
        self.assertEqual(read(image, mft, 1024), b"\x5A" * 1024)

    # ---- exFAT -------------------------------------------------------------------------

    @needs("sfdisk", "mkfs.exfat")
    def test_exfat_boot_record_from_its_backup(self):
        image = self.image("7", "mkfs.exfat", "-L", "SALVOR")
        part = self.partition(image)
        good = read(image, self.part_offset, 12 * SECTOR)
        state = self.check(image, part)
        self.assertEqual(state["kind"], "exfat")
        self.assertEqual((state["boot"], state["backup"], state["identical"]), ("ok", "ok", True), state)
        self.assertEqual(state["actions"], ["dump"])
        write(image, self.part_offset, bytes(SECTOR))
        state = self.check(image, part)
        self.assertEqual((state["boot"], state["backup"]), ("bad", "ok"), state)
        self.assertEqual(state["actions"], ["dump", "copy_from_backup"])
        done = self.repaired(image, part, "copy_from_backup")
        self.assertEqual(read(image, self.part_offset, 12 * SECTOR), good)
        self.assertEqual([a["site"] for a in done["asked"]], ["exfat.copy_from_backup"])

    # ---- ext2/3/4 ----------------------------------------------------------------------

    @needs("sfdisk", "mkfs.ext4")
    def test_ext4_backup_superblocks_listed(self):
        image = self.image("83", "mkfs.ext4", "-q", "-F", "-b", "1024", "-L", "SALVOR")
        part = self.partition(image)
        self.assertEqual(self.check(image, part)["kind"], "ext")
        reply = self.engine.call("ext_superblocks", path=image, partition=part)
        self.assertIn("result", reply, reply)
        result = reply["result"]
        found = {s["superblock"] for s in result["superblocks"]}
        # Groups of 8192 1 KiB blocks: backups in groups 1, 3, 5 and 7 (sparse_super).
        self.assertTrue({8193, 24577, 40961, 57345} <= found, found)
        self.assertTrue(all(s["blocksize"] == 1024 for s in result["superblocks"]))
        self.assertEqual(result["fsck"], "fsck.ext4")
        self.assertIn("fsck.ext4 -p -b superblock -B blocksize device", result["lines"])
        # The main superblock is listed as 0 while it reads as ext; damaged, it isn't, and
        # the backups still are. (The Repair tab tells the two apart this way.)
        self.assertIn(0, found)
        write(image, self.part_offset + 1024, bytes(1024))
        result = self.engine.call("ext_superblocks", path=image, partition=part)["result"]
        found = {s["superblock"] for s in result["superblocks"]}
        self.assertNotIn(0, found)
        self.assertTrue({8193, 24577} <= found, found)

    @needs("sfdisk", "mkfs.vfat")
    def test_superblocks_only_for_linux_partitions(self):
        image = self.image("c", "mkfs.vfat", "-F", "32")
        reply = self.engine.call("ext_superblocks", path=image, partition=self.partition(image))
        self.assertEqual(reply.get("error", {}).get("code"), "not_offered", reply)

    # ---- the drive's own boot code and table -------------------------------------------

    @needs("sfdisk")
    def test_mbr_boot_code_written_around_the_table(self):
        image = self.image("c")
        table = read(image, 446, 66)
        write(image, 0, b"\xCC" * 446)
        done = self.engine.job("stage_repair", path=image, action="mbr_code")
        self.assertEqual(done["result"], "completed", done)
        apply(image, done["changes"])
        self.assertEqual(read(image, 446, 66), table)
        code = read(image, 0, 446)
        self.assertNotEqual(code, b"\xCC" * 446)
        self.assertNotEqual(code[:16], bytes(16))

    @needs("sfdisk")
    def test_partition_table_cleared(self):
        image = self.image("c")
        done = self.engine.job("stage_repair", path=image, action="delete_table")
        self.assertEqual(done["result"], "completed", done)
        apply(image, done["changes"])
        self.assertEqual(read(image, 446, 64), bytes(64))

    @needs("sfdisk")
    def test_a_partition_without_a_boot_sector_screen(self):
        image = self.image("c")
        state = self.check(image, self.partition(image))
        # Type 0x0C (FAT32) with nothing in it still gets TestDisk's FAT32 screen.
        self.assertEqual(state["kind"], "fat32")
        self.assertEqual((state["boot"], state["backup"]), ("bad", "bad"), state)


if __name__ == "__main__":
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
