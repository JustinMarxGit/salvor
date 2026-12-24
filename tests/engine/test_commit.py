#!/usr/bin/env python3
"""commit and undo: the only requests that write to a drive. Changes are written to disk
images with a backup first, put back with undo, and refused whenever the image isn't
what they were made against or something else is using it.

    python3 -I tests/engine/test_commit.py path/to/salvor-engine

Images only: no test here touches a real drive.
"""
import base64
import hashlib
import json
import os
import random
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

ENGINE = None
SIZE = 4 * 1024 * 1024


def b64(data):
    return base64.b64encode(data).decode()


def change(offset, old, new):
    return {"offset": offset, "old": b64(old), "new": b64(new)}


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


class Engine:
    def __init__(self):
        self.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.DEVNULL)
        self.next_id = 1
        assert "result" in self.call("hello", protocol=1)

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

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(timeout=30)
        self.proc.stdout.close()


class CommitTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="salvor-commit-", dir=os.environ.get("SALVOR_TEST_DIR"))
        cls.engine = Engine()

    @classmethod
    def tearDownClass(cls):
        cls.engine.close()
        shutil.rmtree(cls.dir)

    def setUp(self):
        self.image = os.path.join(self.dir, f"{self.id().rsplit('.', 1)[-1]}.img")
        self.original = random.Random(self.id()).randbytes(SIZE)
        with open(self.image, "wb") as f:
            f.write(self.original)
        self.backup = self.image + ".backup.json"

    def tearDown(self):
        for path in (self.image, self.backup):
            if os.path.exists(path):
                os.chmod(path, stat.S_IRUSR | stat.S_IWUSR)
                os.remove(path)

    def image_bytes(self):
        with open(self.image, "rb") as f:
            return f.read()

    def some_changes(self, seed=1, count=5):
        """count changes of whole sectors, apart, made against the image."""
        rng = random.Random(seed)
        sectors = sorted(rng.sample(range(SIZE // 512 // 8), count))
        out = []
        for s in sectors:
            at = s * 8 * 512
            size = 512 * rng.randint(1, 8)
            out.append(change(at, self.original[at:at + size], rng.randbytes(size)))
        return out

    def expected(self, changes, base=None):
        data = bytearray(base if base is not None else self.original)
        for c in changes:
            new = base64.b64decode(c["new"])
            data[c["offset"]:c["offset"] + len(new)] = new
        return bytes(data)

    def assertUntouched(self):
        self.assertEqual(self.image_bytes(), self.original, "the image changed")

    def commit(self, changes, **extra):
        params = {"path": self.image, "changes": changes, "backup": self.backup}
        params.update(extra)
        return self.engine.call("commit", **params)

    def test_commit_writes_the_changes_with_a_backup_first(self):
        changes = self.some_changes()
        drive = {"model": "Test image", "serial": "1234"}
        reply = self.commit(changes, drive=drive)
        self.assertIn("result", reply, reply)
        result = reply["result"]
        self.assertEqual(result["changes"], len(changes))
        self.assertEqual(result["already"], 0)
        self.assertEqual(result["written"], sum(len(base64.b64decode(c["new"])) for c in changes))
        self.assertEqual(result["backup"], self.backup)
        self.assertEqual(result["reread"], "not_needed")
        self.assertEqual(self.image_bytes(), self.expected(changes))
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        self.assertEqual(backup["salvor_backup"], 1)
        self.assertEqual(backup["device"], self.image)
        self.assertEqual(backup["size"], SIZE)
        self.assertEqual(backup["drive"], drive)
        self.assertRegex(backup["made"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
        self.assertEqual(backup["changes"], changes)

    def test_undo_puts_back_identical_bytes(self):
        changes = self.some_changes(seed=2, count=9)
        self.assertIn("result", self.commit(changes))
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        reply = self.engine.call("undo", path=self.image, changes=backup["changes"], size=backup["size"])
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["already"], 0)
        self.assertNotIn("backup", reply["result"])
        self.assertUntouched()
        # Undone already: nothing to write, and nothing changes.
        reply = self.engine.call("undo", path=self.image, changes=backup["changes"])
        self.assertEqual(reply["result"]["written"], 0)
        self.assertEqual(reply["result"]["already"], len(changes))
        self.assertUntouched()

    def test_read_only_mode_refuses_every_write(self):
        changes = self.some_changes(seed=11)
        try:
            reply = self.engine.call("set_safety", read_only=True)
            self.assertEqual(reply.get("result"), {"read_only": True}, reply)
            reply = self.commit(changes)
            self.assertEqual(reply.get("error", {}).get("code"), "read_only", reply)
            self.assertIn("Settings", reply["error"]["message"])
            self.assertUntouched()
            self.assertFalse(os.path.exists(self.backup), "a backup was made")
            reply = self.engine.call("undo", path=self.image, changes=changes)
            self.assertEqual(reply.get("error", {}).get("code"), "read_only", reply)
            self.assertUntouched()
            # Making changes writes nothing, so it still works.
            self.assertIn("result", self.engine.call("list_formats"))
        finally:
            reply = self.engine.call("set_safety", read_only=False)
        self.assertEqual(reply.get("result"), {"read_only": False}, reply)
        self.assertIn("result", self.commit(changes))
        self.assertEqual(self.image_bytes(), self.expected(changes))

    def test_read_only_mode_from_hello(self):
        e = Engine.__new__(Engine)
        e.proc = subprocess.Popen([ENGINE, "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL)
        e.next_id = 1
        try:
            reply = e.call("hello", protocol=1, read_only=True)
            self.assertIs(reply.get("result", {}).get("read_only"), True, reply)
            reply = e.call("commit", path=self.image, changes=self.some_changes(seed=12), backup=self.backup)
            self.assertEqual(reply.get("error", {}).get("code"), "read_only", reply)
            self.assertUntouched()
            self.assertFalse(os.path.exists(self.backup))
            for bad in ({}, {"read_only": 1}, {"read_only": "yes"}):
                reply = e.call("set_safety", **bad)
                self.assertEqual(reply.get("error", {}).get("code"), "bad_params", (bad, reply))
            # A bad value changes nothing: still read-only.
            reply = e.call("commit", path=self.image, changes=self.some_changes(seed=12), backup=self.backup)
            self.assertEqual(reply.get("error", {}).get("code"), "read_only", reply)
        finally:
            e.close()
        # Off unless asked: the hello in setUpClass didn't say.
        self.assertIs(self.engine.call("set_safety", read_only=False)["result"]["read_only"], False)

    def test_a_drive_that_changed_is_refused(self):
        changes = self.some_changes(seed=3)
        with open(self.image, "r+b") as f:
            f.seek(changes[2]["offset"] + 100)
            f.write(b"\x00\x01\x02\x03")
        changed = self.image_bytes()
        reply = self.commit(changes)
        self.assertEqual(reply.get("error", {}).get("code"), "drive_changed", reply)
        self.assertEqual(self.image_bytes(), changed, "something was written")
        self.assertFalse(os.path.exists(self.backup), "a backup was made for a refused commit")

    def test_a_commit_that_stopped_part_way_finishes(self):
        changes = self.some_changes(seed=4, count=6)
        # As if the write stopped after the first three.
        part = self.expected(changes[:3])
        with open(self.image, "wb") as f:
            f.write(part)
        reply = self.commit(changes)
        self.assertIn("result", reply, reply)
        self.assertEqual(reply["result"]["already"], 3)
        self.assertEqual(reply["result"]["written"], sum(len(base64.b64decode(c["new"])) for c in changes[3:]))
        self.assertEqual(self.image_bytes(), self.expected(changes))

    def test_undo_after_newer_writes_is_refused(self):
        changes = self.some_changes(seed=5)
        self.assertIn("result", self.commit(changes))
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        at = changes[1]["offset"]
        with open(self.image, "r+b") as f:
            f.seek(at)
            f.write(b"newer")
        newer = self.image_bytes()
        reply = self.engine.call("undo", path=self.image, changes=backup["changes"])
        self.assertEqual(reply.get("error", {}).get("code"), "drive_changed", reply)
        self.assertEqual(self.image_bytes(), newer)

    def test_undo_on_a_drive_of_another_size_is_refused(self):
        changes = self.some_changes(seed=6)
        self.assertIn("result", self.commit(changes))
        written = self.image_bytes()
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        reply = self.engine.call("undo", path=self.image, changes=backup["changes"], size=SIZE * 2)
        self.assertEqual(reply.get("error", {}).get("code"), "drive_changed", reply)
        self.assertEqual(self.image_bytes(), written)

    def test_no_write_without_a_backup(self):
        changes = self.some_changes(seed=7)
        with open(self.backup, "w", encoding="utf-8") as f:
            f.write("an older backup")
        reply = self.commit(changes)
        self.assertEqual(reply.get("error", {}).get("code"), "backup_failed", reply)
        self.assertUntouched()
        with open(self.backup, encoding="utf-8") as f:
            self.assertEqual(f.read(), "an older backup", "an existing file was overwritten")
        os.remove(self.backup)
        reply = self.commit(changes, backup=os.path.join(self.dir, "no such folder", "backup.json"))
        self.assertEqual(reply.get("error", {}).get("code"), "backup_failed", reply)
        self.assertUntouched()

    def test_bad_changes_are_refused(self):
        sector = self.original[:512]
        cases = {
            "no changes": [],
            "lengths differ": [change(0, sector, sector[:500] + b"x" * 13)],
            "overlap": [change(0, sector, b"\x00" * 512), change(256, self.original[256:768], b"\x01" * 512)],
            "not base64": [{"offset": 0, "old": "***", "new": "***"}],
            "past the end": [change(SIZE - 256, self.original[-256:] + b"\x00" * 256, b"\x01" * 512)],
            "empty": [change(0, b"", b"")],
        }
        for why, changes in cases.items():
            with self.subTest(why):
                reply = self.commit(changes)
                self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        self.assertUntouched()
        reply = self.engine.call("commit", path=self.image, changes=self.some_changes())
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", "commit without a backup")
        self.assertUntouched()
        self.assertFalse(os.path.exists(self.backup))

    def test_too_much_at_once_is_refused(self):
        size = 5 * 1024 * 1024 + 512
        big = random.Random(8).randbytes(size)
        image = bytearray(self.original) + big
        with open(self.image, "wb") as f:
            f.write(image)
        reply = self.commit([change(SIZE, big, bytes(size))])
        self.assertEqual(reply.get("error", {}).get("code"), "bad_params", reply)
        self.assertIn("larger", reply["error"]["message"])
        self.assertEqual(self.image_bytes(), bytes(image))

    def test_a_large_commit(self):
        # Four MiB in 512 changes of a sector to 16 KiB: a long request line each way.
        rng = random.Random(9)
        changes = []
        at = 0
        while len(changes) < 512:
            size = 512 * rng.randint(1, 32)
            if at + size > SIZE:
                break
            changes.append(change(at, self.original[at:at + size], rng.randbytes(size)))
            at += size + 512 * rng.randint(1, 4)
        reply = self.commit(changes)
        self.assertIn("result", reply, reply)
        self.assertEqual(self.image_bytes(), self.expected(changes))
        with open(self.backup, encoding="utf-8") as f:
            backup = json.load(f)
        self.assertIn("result", self.engine.call("undo", path=self.image, changes=backup["changes"]))
        self.assertUntouched()

    @unittest.skipIf(sys.platform == "win32", "Linux: an image locked by another program")
    def test_an_image_in_use_is_refused(self):
        import fcntl
        with open(self.image, "rb") as f:
            fcntl.flock(f, fcntl.LOCK_EX)
            reply = self.commit(self.some_changes(seed=10))
        self.assertEqual(reply.get("error", {}).get("code"), "in_use", reply)
        self.assertUntouched()
        self.assertFalse(os.path.exists(self.backup))

    @unittest.skipUnless(sys.platform == "win32", "Windows: an image open in another program")
    def test_an_image_open_elsewhere_is_refused(self):
        with open(self.image, "rb"):
            reply = self.commit(self.some_changes(seed=10))
        self.assertEqual(reply.get("error", {}).get("code"), "in_use", reply)
        self.assertUntouched()

    @unittest.skipUnless(sys.platform == "win32", "Windows: drives aren't written yet")
    def test_windows_drives_are_refused(self):
        reply = self.engine.call("commit", path="\\\\.\\PhysicalDrive99", changes=self.some_changes(),
                                 backup=self.backup)
        self.assertEqual(reply.get("error", {}).get("code"), "open_failed", reply)
        self.assertIn("only to disk images", reply["error"]["message"])
        self.assertFalse(os.path.exists(self.backup))

    @unittest.skipIf(sys.platform == "win32", "Linux: something that is neither a drive nor an image")
    def test_not_a_drive_is_refused(self):
        reply = self.engine.call("commit", path="/dev/null", changes=self.some_changes(), backup=self.backup)
        self.assertEqual(reply.get("error", {}).get("code"), "open_failed", reply)
        self.assertFalse(os.path.exists(self.backup))

    @unittest.skipIf(sys.platform == "win32" or os.geteuid() == 0, "a read-only file (root can write to it)")
    def test_a_read_only_image_is_refused(self):
        os.chmod(self.image, stat.S_IRUSR)
        reply = self.commit(self.some_changes(seed=11))
        self.assertEqual(reply.get("error", {}).get("code"), "open_failed", reply)
        self.assertUntouched()
        self.assertFalse(os.path.exists(self.backup))


def namespace():
    """The command that runs a program as root in a user namespace where this user keeps
    their own uid (and root is one of their subordinate uids), as pkexec would run the
    engine: None when this machine can't make one (no newuidmap, no /etc/subuid entry,
    util-linux before 2.39)."""
    if sys.platform != "linux" or not shutil.which("unshare") or not shutil.which("newuidmap"):
        return None
    import pwd
    uid, gid = os.getuid(), os.getgid()
    if uid == 0:
        return None
    names = {str(uid), pwd.getpwuid(uid).pw_name}

    def first(path):
        try:
            with open(path, encoding="utf-8") as f:
                for line in f:
                    parts = line.strip().split(":")
                    if len(parts) == 3 and parts[0] in names:
                        return int(parts[1])
        except OSError:
            pass
        return None

    sub_uid, sub_gid = first("/etc/subuid"), first("/etc/subgid")
    if sub_uid is None or sub_gid is None:
        return None
    cmd = ["unshare", f"--map-users={uid}:{uid}:1", f"--map-users=0:{sub_uid}:1",
           f"--map-groups={gid}:{gid}:1", f"--map-groups=0:{sub_gid}:1", "--setuid=0", "--setgid=0", "--"]
    probe = subprocess.run(cmd + [sys.executable, "-I", "-c", "import os; assert os.geteuid() == 0"],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return cmd if probe.returncode == 0 else None


class AsUserTests(unittest.TestCase):
    """Run as root through pkexec, commit writes the drive as root but its backup file as
    the person (PKEXEC_UID), so the file is theirs and a folder only they can reach works."""

    @classmethod
    def setUpClass(cls):
        cls.cmd = namespace()
        if cls.cmd is None:
            raise unittest.SkipTest("needs a user namespace with subordinate uids (newuidmap, /etc/subuid)")
        cls.dir = tempfile.mkdtemp(prefix="salvor-commit-user-", dir=os.environ.get("SALVOR_TEST_DIR"))

    @classmethod
    def tearDownClass(cls):
        for top, dirs, _ in os.walk(cls.dir):
            for d in dirs:
                os.chmod(os.path.join(top, d), stat.S_IRWXU)
        shutil.rmtree(cls.dir)

    def test_the_backup_is_the_users_and_the_drive_is_written_as_root(self):
        image = os.path.join(self.dir, "disk.img")
        data = random.Random(12).randbytes(1024 * 1024)
        with open(image, "wb") as f:
            f.write(data)
        # Only root may write the image, as with a drive: the user can't.
        os.chmod(image, stat.S_IRUSR)
        out = os.path.join(self.dir, "out")
        os.mkdir(out)
        locked = os.path.join(self.dir, "locked")
        os.mkdir(locked, stat.S_IRUSR | stat.S_IXUSR)
        engine = subprocess.Popen(self.cmd + [ENGINE, "serve"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, env=dict(os.environ, PKEXEC_UID=str(os.getuid())))
        e = Engine.__new__(Engine)
        e.proc, e.next_id = engine, 1
        try:
            self.assertIn("result", e.call("hello", protocol=1))
            backup = os.path.join(out, "backup.json")
            changes = [change(4096, data[4096:8192], b"\x07" * 4096)]
            reply = e.call("commit", path=image, changes=changes, backup=backup)
            self.assertIn("result", reply, reply)
            self.assertEqual(os.stat(backup).st_uid, os.getuid(), "the backup isn't the user's")
            with open(image, "rb") as f:
                self.assertEqual(f.read(), data[:4096] + b"\x07" * 4096 + data[8192:])
            # A folder only root could write to: the backup fails, so nothing is written.
            more = [change(0, data[:512], b"\x09" * 512)]
            reply = e.call("commit", path=image, changes=more, backup=os.path.join(locked, "backup.json"))
            self.assertEqual(reply.get("error", {}).get("code"), "backup_failed", reply)
            with open(image, "rb") as f:
                self.assertEqual(f.read(512), data[:512], "written without a backup")
        finally:
            e.close()


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    ENGINE = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
