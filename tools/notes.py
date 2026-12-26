"""Writes what is new beside notes.txt once for each translation of the app, as notes-<language>.txt.

A translation's words are the string release_notes of its strings.xml. Where the change being built
did not write them anew they are an older change's, and the file gets what notes.txt says instead.
"""

import glob
import re
import shutil
import subprocess
import xml.etree.ElementTree as ElementTree


def strings(text):
    return {one.get("name"): "".join(one.itertext()) for one in ElementTree.fromstring(text).iter("string")}


def plain(words):
    return re.sub(r"\\(.)", lambda found: "\n" if found[1] == "n" else found[1], words.strip().strip('"'))


for path in glob.glob("app/src/main/res/values-*/strings.xml"):
    with open(path, encoding="utf-8") as file:
        now = strings(file.read().encode())
    name = now.get("release_notes_file", "")
    if not re.fullmatch(r"notes-[\w-]+\.txt", name):
        continue
    before = subprocess.run(["git", "show", "HEAD^1:" + path], capture_output=True)
    old = strings(before.stdout).get("release_notes") if before.returncode == 0 else None
    words = now.get("release_notes")
    if before.returncode == 0 and words and words != old:
        with open(name, "w", encoding="utf-8") as file:
            file.write(plain(words) + "\n")
    else:
        shutil.copyfile("notes.txt", name)
