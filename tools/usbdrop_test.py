#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/usbdrop-test.sh's cases; its argument is the directory with the programs built there."""
import os
import random
import shutil
import struct
import subprocess
import sys
import warnings
import zipfile

os.chdir(sys.argv[1])
ENV = dict(os.environ, MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8")
random.seed(1)


class Drop:
    """a folder of the phone's, and the volume a computer has"""

    def __init__(self, name, files):
        self.image, self.folder = name + ".img", os.path.abspath(name)
        for path, data in files.items():
            os.makedirs(os.path.dirname(f"{self.folder}/{path}"), exist_ok=True)
            self.write(path, data)
        subprocess.run(["./usb_msc_test", "--image", self.image, "64"], check=True)
        self.phone = subprocess.Popen(["./usbdrop_share_test", self.image, self.folder], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.built = self.phone.stdout.readline()
        self.fsck()

    def write(self, path, data):
        with open(f"{self.folder}/{path}", "wb") as f:
            f.write(data)

    def real(self, path):       # mtools stores a short name in capitals
        folder, name = os.path.split(path)
        names = os.listdir(f"{self.folder}/{folder}") if os.path.isdir(f"{self.folder}/{folder}") else []
        return os.path.join(folder, next((n for n in names if n == name), next((n for n in names if n.lower() == name.lower()), name)))

    def has(self, path):
        return os.path.exists(f"{self.folder}/{self.real(path)}")

    def read(self, path):
        with open(f"{self.folder}/{self.real(path)}", "rb") as f:
            return f.read()

    def fsck(self):
        r = subprocess.run(["fsck.fat", "-n", self.image], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr

    def pc(self, command, *args):
        r = subprocess.run(["mtools", "-c", command, "-i", self.image, *args], capture_output=True, text=True, env=ENV)
        assert r.returncode == 0, (command, args, r.stderr)

    def put(self, path, data):
        with open("put.bin", "wb") as f:
            f.write(data)
        self.pc("mcopy", "-o", "put.bin", "::" + path)

    def sync(self, want):
        came = []
        self.phone.stdin.write("sync\n")
        self.phone.stdin.flush()
        while True:
            line = self.phone.stdout.readline().strip()
            assert line, "the program ended"
            if line.startswith("sync"):
                assert line.split()[1] == str(want), (line, want)
                return came
            came.append(line[8:])

    def entry(self, f, name):
        """where the root directory's entry of this short name lies in the open image, and the first cluster it gives"""
        f.seek(0)
        boot = f.read(512)
        reserved, = struct.unpack_from("<H", boot, 14)
        fat, = struct.unpack_from("<I", boot, 36)
        size, cluster = boot[13] * 512, 2
        while cluster < 0x0ffffff8:             # the directory's clusters need not lie together, nor near the start
            at = (reserved + 2 * fat) * 512 + (cluster - 2) * size
            f.seek(at)
            data = f.read(size)
            for i in range(0, size, 32):
                if data[i:i + 11] == name:
                    return at + i, struct.unpack_from("<H", data, i + 26)[0] | struct.unpack_from("<H", data, i + 20)[0] << 16
            f.seek(reserved * 512 + 4 * cluster)
            cluster = struct.unpack("<I", f.read(4))[0] & 0x0fffffff
        raise AssertionError(f"no {name} in the root directory")

    def end(self):
        self.phone.stdin.write("q\n")
        self.phone.stdin.close()
        assert self.phone.wait() == 0


def share():
    big = random.randbytes(40 << 20)
    files = {"Zażółć gęślą.ipa": random.randbytes(3000001), "pusty.txt": b"", "film.mp4": big, "A.txt": b"one" * 50, "kind": b"file",
             "dwu:kropek?.txt": b"x" * 33, ".hidden": b"x", "x" * 240 + ".txt": b"long", "Dir/Sub/b.bin": random.randbytes(4097)}
    files.update({f"many/file number {i} with a long name.txt": b"n" * i for i in range(300)})
    d = Drop("share", files)
    assert "skipped 1" in d.built, d.built          # the film is over half the volume
    assert d.sync(0) == []
    d.pc("mcopy", "-n", "::Zażółć gęślą.ipa", "back.bin")
    with open("back.bin", "rb") as f:
        assert f.read() == files["Zażółć gęślą.ipa"]

    d.put("New app.ipa", b"app" * 9999)
    d.pc("mdeltree", "::many")
    d.pc("mdel", "::pusty.txt")
    d.write("from the phone.txt", b"mine")
    assert d.sync(0) == ["New app.ipa"] and d.read("New app.ipa") == b"app" * 9999
    assert not d.has("many") and not d.has("pusty.txt") and d.read("from the phone.txt") == b"mine" and d.has(".hidden")
    d.fsck()
    print("both ways: ok")

    d.put("film.mp4", b"another")
    d.sync(0)
    assert d.read("film.mp4") == big and d.read("film 2.mp4") == b"another"
    d.put("film.mp4", b"another!")
    d.sync(0)
    assert d.read("film.mp4") == big and d.read("film 2.mp4") == b"another!" and not d.has("film 3.mp4")
    d.pc("mdel", "::film.mp4")
    d.sync(0)
    assert d.read("film.mp4") == big and not d.has("film 2.mp4")
    print("a file the volume does not have is not written over: ok")

    d.pc("mren", "::A.txt", "::tmp.q")
    d.pc("mren", "::tmp.q", "::a.txt")
    d.sync(0)
    assert d.read("a.txt") == b"one" * 50
    d.sync(0)
    assert d.read("a.txt") == b"one" * 50
    print("another case: ok")

    d.pc("mdel", "::kind")
    d.pc("mmd", "::kind")
    d.put("kind/x", b"in it")
    d.sync(1)
    d.sync(0)
    assert d.read("kind/x") == b"in it"
    print("a file became a directory: ok")

    # a copy cut off: its chain ends too early. What is around it comes, and nothing is deleted meanwhile
    d.put("b1.bin", b"1" * 9000)
    d.put("cut.bin", random.randbytes(50000))
    d.put("b2.bin", b"2" * 9000)
    d.pc("mdel", "::" + os.path.basename(d.real("a.txt")))
    with open(d.image, "r+b") as f:
        boot = f.read(512)
        reserved, = struct.unpack_from("<H", boot, 14)
        at = reserved * 512 + 4 * d.entry(f, b"CUT     BIN")[1]
        f.seek(at)
        chain = f.read(4)
        f.seek(at)
        f.write(bytes(4))
    d.sync(-1)
    assert d.read("b1.bin") == b"1" * 9000 and d.read("b2.bin") == b"2" * 9000 and not d.has("cut.bin") and d.has("a.txt")
    with open(d.image, "r+b") as f:
        f.seek(at)
        f.write(chain)
    d.sync(0)
    assert len(d.read("cut.bin")) == 50000 and not d.has("a.txt")
    print("a copy cut off: ok")

    # the phone's folder is not root's alone: a link in a directory's place must not lead out of it, for writing or deleting
    os.makedirs("outside/Sub", exist_ok=True)
    with open("outside/Sub/b.bin", "wb") as f:
        f.write(files["Dir/Sub/b.bin"])
    real = f"{d.folder}/{d.real('Dir')}"
    os.rename(real, "Dir.aside")
    os.symlink(os.path.abspath("outside"), real)
    d.put("Dir/new.bin", b"new")
    d.sync(-2)
    assert os.listdir("outside") == ["Sub"]
    d.pc("mdeltree", "::Dir")
    d.sync(0)
    assert os.listdir("outside/Sub") == ["b.bin"] and os.path.islink(real)
    os.unlink(real)
    shutil.rmtree("Dir.aside")
    print("a link where a directory was: not followed, ok")

    # a directory that is inside itself, which a computer never makes
    d.pc("mmd", "::loop")
    d.put("loop/one", b"1")
    with open(d.image, "r+b") as f:
        at, first = d.entry(f, b"LOOP       ")
        f.seek(at + 20)
        f.write(bytes(2))
        f.seek(at + 26)
        f.write(struct.pack("<H", 2))
    d.sync(-1)
    assert d.has("b1.bin") and not d.has("loop/loop")
    with open(d.image, "r+b") as f:
        f.seek(at + 20)
        f.write(struct.pack("<H", first >> 16))
        f.seek(at + 26)
        f.write(struct.pack("<H", first & 0xffff))
    d.sync(0)
    assert d.read("loop/one") == b"1"
    print("a directory inside itself: ok")

    with open(d.image, "r+b") as f:
        f.seek(510)
        f.write(bytes(2))
    d.sync(-1)
    assert d.has("b1.bin")
    d.end()
    print("a volume that is none: nothing deleted, ok")


def remove():
    def run(*args):
        return subprocess.run(["./usbdrop_share_test", "remove", "apps", *args], check=False).returncode

    os.makedirs("kept/in")
    for i in range(300):
        os.makedirs(f"apps/A.app/d{i % 7}", exist_ok=True)
        with open(f"apps/A.app/d{i % 7}/{i}", "wb"):
            pass
    os.makedirs("apps/B.app")
    os.symlink(os.path.abspath("kept"), "apps/A.app/link")
    os.symlink(os.path.abspath("kept"), "apps/L.app")
    inode = os.stat("apps/A.app").st_ino
    assert run("A.app", str(inode + 1)) == 1 and os.path.exists("apps/A.app/d0/0")          # another one is in its place
    assert run("A.app", str(inode)) == 0 and run("L.app") == 0 and run("none") == 0
    assert os.listdir("apps") == ["B.app"] and os.listdir("kept") == ["in"]
    print("deleting a bundle: nothing outside it, ok")


FILE, PROGRAM, LINK, DIRECTORY = 0o100644, 0o100755, 0o120777, 0o40755


def ipa(name, items, comment=b"", packed=zipfile.ZIP_DEFLATED):
    with zipfile.ZipFile(name, "w") as z:
        z.comment = comment
        for path, data, mode in items:
            i = zipfile.ZipInfo(path)
            i.create_system, i.external_attr, i.compress_type = 3, mode << 16, packed
            z.writestr(i, data)
    return name


def unpack(name):
    shutil.rmtree("out", ignore_errors=True)
    os.makedirs("out")
    r = subprocess.run(["./ipazip_test", name, "out"], capture_output=True, text=True)
    assert r.returncode in (0, 1), (name, r.returncode, r.stderr[-800:])
    return r.returncode == 0


def archives():
    warnings.simplefilter("ignore")         # names twice, on purpose
    program = random.randbytes(900000) + b"a" * 3000000
    good = [("Payload/", b"", DIRECTORY), ("Payload/A B.app/", b"", DIRECTORY), ("Payload/A B.app/A", program, PROGRAM),
            ("Payload/A B.app/x/ż.txt", b"", FILE), ("Payload/A B.app/F/V/A/b", b"q", FILE), ("Payload/A B.app/F/V/Cur", b"A", LINK),
            ("Payload/A B.app/F/b", b"V/Cur/b", LINK), ("iTunesMetadata.plist", b"z", FILE)]
    for packed in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
        for comment in (b"", b"comment PK\5\6 inside"):
            assert unpack(ipa("good.ipa", good, comment, packed))
            with open("out/A B.app/A", "rb") as f, open("out/A B.app/F/b", "rb") as g:
                assert f.read() == program and g.read() == b"q"
            assert os.stat("out/A B.app/A").st_mode & 0o777 == 0o755
    A = "Payload/A.app/"
    bad = {"up": [(A + "../../e", b"x", FILE)], "absolute": [(A + "/etc/x", b"x", FILE)], "link out": [(A + "l", b"/etc", LINK)],
           "link up": [(A + "d/l", b"../../x", LINK)], "link through": [(A + "l", b"a/../../x", LINK)],
           "link through a link": [(A + "d/up", b"..", LINK), (A + "l", b"d/up/../x", LINK)], "too deep": [(A + "d/" * 200 + "x", b"x", FILE)],
           "twice": [(A + "a", b"x", FILE), (A + "a", b"y", FILE)], "two bundles": [(A + "a", b"x", FILE), ("Payload/B.app/a", b"x", FILE)],
           "no bundle": [("foo", b"x", FILE)], "a pipe": [(A + "a", b"", 0o10644)],
           "through a link": [(A + "l", b"d", LINK), (A + "d/x", b"", FILE), (A + "l/y", b"x", FILE)]}
    for what, items in bad.items():
        assert not unpack(ipa("bad.ipa", items)), what
    with open(ipa("small.ipa", [(A + "A", b"hello" * 500, PROGRAM), (A + "l", b"A", LINK), (A + "d/B", b"zz", FILE)]), "rb") as f:
        small = f.read()
    for i in range(800):
        b = bytearray(small[:random.randrange(len(small))] if i % 8 == 0 else small)
        for _ in range(random.randint(1, 4)):
            if b:
                b[random.randrange(len(b))] = random.randrange(256)
        with open("fuzz.ipa", "wb") as f:
            f.write(b)
        unpack("fuzz.ipa")
    print(f"archives: ok, {len(bad)} hostile ones refused, 800 damaged ones survived")


share()
subprocess.run(["./usb_msc_test", "--image", "fuzz.img", "64"], check=True)
subprocess.run(["./fatdrop_test", "fuzz.img", "fuzz", "3000"], check=True)
remove()
archives()
print("usbdrop-test: ok")
