"""Makes the archives that ArchiveTest.kt reads. Usage: make.py <output folder> <libarchive sources>.

Needs zip, 7z and rar. The RAR 4 cases come from libarchive's own test files, as no current rar makes them.
"""
import binascii
import os
import random
import shutil
import struct
import subprocess
import sys
import zipfile

out, sources = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
tree = os.path.join(out, "tree")
os.makedirs(os.path.join(tree, "dir", "empty"))
noise = random.Random(1)


def write(path, data):
    with open(path, "wb") as f:
        f.write(data)


def read(path):
    with open(path, "rb") as f:
        return f.read()


def run(folder, *command):
    subprocess.run(command, cwd=folder, check=True, stdout=subprocess.DEVNULL)


def at(name):
    return os.path.join(out, name)


write(os.path.join(tree, "a.txt"), b"alpha " * 20000)
write(os.path.join(tree, "dir", "b.bin"), noise.randbytes(3 * 1024 * 1024 + 17))
write(os.path.join(tree, "dir", "c.txt"), b"")

run(tree, "zip", "-qr", at("normal.zip"), ".")
run(tree, "7z", "a", "-ms=on", at("normal.7z"), ".")
run(tree, "rar", "a", "-r", "-idq", at("normal.rar"), ".")
run(tree, "rar", "a", "-r", "-s", "-idq", at("solid.rar"), ".")
run(tree, "rar", "a", "-r", "-v700k", "-idq", at("volumes.rar"), ".")
# Probes of what a solid rar 5 may hold: only data that packs, and a file that is only stored.
write(os.path.join(tree, "e.txt"), b"beta " * 30000)
run(tree, "rar", "a", "-s", "-idq", at("probe-packed.rar"), "a.txt", "e.txt")
run(tree, "rar", "a", "-s", "-idq", at("probe-stored.rar"), "a.txt", "dir/b.bin", "e.txt")
run(tree, "rar", "a", "-s", "-idq", at("probe-empty.rar"), "a.txt", "dir/c.txt", "e.txt")
os.remove(os.path.join(tree, "e.txt"))
run(tree, "7z", "a", "-v700k", at("split.7z"), ".")

run(tree, "zip", "-qr", "-P", "secret", at("locked.zip"), ".")
run(tree, "7z", "a", "-psecret", at("locked.7z"), ".")
run(tree, "7z", "a", "-psecret", "-mhe=on", at("hidden.7z"), ".")
run(tree, "rar", "a", "-r", "-psecret", "-idq", at("locked.rar"), ".")
run(tree, "rar", "a", "-r", "-hpsecret", "-idq", at("hidden.rar"), ".")

for name in ("normal.zip", "normal.7z", "normal.rar"):
    data = read(at(name))
    write(at("cut-" + name), data[: len(data) // 2])
write(at("junk.zip"), b"not an archive at all\n" * 100)

links = at("links")
os.makedirs(links)
write(os.path.join(links, "target"), b"x")
os.symlink("target", os.path.join(links, "link"))
run(links, "7z", "a", "-snl", at("symlink.7z"), ".")
run(links, "rar", "a", "-r", "-ol", "-idq", at("symlink.rar"), ".")


def zipped(name, entries):
    with zipfile.ZipFile(at(name), "w") as z:
        for entry, data in entries:
            z.writestr(zipfile.ZipInfo(entry), data)


zipped("dotdot.zip", [("ok.txt", b"1"), ("../escape.txt", b"2")])
zipped("absolute.zip", [("/etc/escape.txt", b"1")])
zipped("case.zip", [("Data/a.txt", b"1"), ("data/b.txt", b"2")])
with zipfile.ZipFile(at("symlink.zip"), "w") as z:
    link = zipfile.ZipInfo("link")
    link.create_system = 3
    link.external_attr = 0o120777 << 16
    z.writestr(link, "/etc/passwd")

# A Russian name: flagged as UTF-8 in one zip, bare CP866 bytes in the other.
russian = "\u041f\u0440\u0438\u0432\u0435\u0442.txt"
zipped("utf8.zip", [(russian, b"hi")])
legacy = russian.encode("cp866")
zipped("cp866.zip", [("q" * (len(legacy) - 4) + ".txt", b"hi")])
write(at("cp866.zip"), read(at("cp866.zip")).replace(b"q" * (len(legacy) - 4) + b".txt", legacy))
names = at("names")
os.makedirs(names)
write(os.path.join(names, russian), b"hi")
run(names, "7z", "a", at("utf16.7z"), ".")
run(names, "rar", "a", "-r", "-idq", at("unicode.rar"), ".")

# Headers that give a small size for a large file.
with zipfile.ZipFile(at("lie.zip"), "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("big", bytes(4 * 1024 * 1024))
data = read(at("lie.zip")).replace(struct.pack("<I", 4 * 1024 * 1024), struct.pack("<I", 10))
write(at("lie.zip"), data)


def fixture(name, target=None):
    lines = read(os.path.join(sources, "libarchive", "test", name + ".uu")).split(b"\n")
    start = next(i for i, line in enumerate(lines) if line.startswith(b"begin "))
    data = bytearray()
    for line in lines[start + 1:]:
        if line == b"end":
            break
        data += binascii.a2b_uu(line)
    write(at(target or name), data)
    return data


for name in (
    "test_read_format_rar4_encrypted.rar",
    "test_read_format_rar4_encrypted_filenames.rar",
    "test_read_format_rar5_symlink.rar",
    "test_read_format_rar5_hardlink.rar",
):
    fixture(name)
for part in range(1, 4):
    fixture("test_rar_multivolume_single_file.part%d.rar" % part, "rar4.part%d.rar" % part)
for part in range(1, 5):
    fixture("test_read_format_rar5_multiarchive_solid.part%02d.rar" % part, "solid5.part%d.rar" % part)

# A RAR 4 archive with its second file marked as solid.
data = fixture("test_read_format_rar.rar", "rar4-solid.rar")
position, files = 7, 0
while files < 2:
    kind, flags, size = struct.unpack_from("<BHH", data, position + 2)
    packed = struct.unpack_from("<I", data, position + 7)[0] if flags & 0x8000 or kind == 0x74 else 0
    if kind == 0x74:
        files += 1
        if files == 2:
            struct.pack_into("<H", data, position + 3, flags | 0x10)
            break
    position += size + packed
write(at("rar4-solid.rar"), data)

shutil.rmtree(links)
shutil.rmtree(names)
