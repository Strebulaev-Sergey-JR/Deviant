#!/usr/bin/env python3
"""Writes src/unicode.inc: how Unicode takes characters apart. Usage: unicode.py > src/unicode.inc"""
import unicodedata as unicode

COMPOSES, STAYS_APART, ONLY_ALIKE, COMPOSES_UNLESS_ALIKE = range(4)


def words(text):
    data = text.encode("utf-16-le")
    return [data[n] | data[n + 1] << 8 for n in range(0, len(data), 2)]


def show(name, values):
    print(f"const u16 {name}[] = {{")
    line = ""
    for value in values:
        if len(line) + len(str(value)) > 158:
            print(line)
            line = ""
        line += f"{value},"
    print(line + "\n};")


parts, classes = [], []
for code in range(0x10000):
    if 0xAC00 <= code <= 0xD7A3 or 0xD800 <= code <= 0xDFFF:
        continue
    char = chr(code)
    order = unicode.combining(char)
    if order:
        if classes and classes[-1][1] == code - 1 and classes[-1][2] == order:
            classes[-1][1] = code
        else:
            classes.append([code, code, order])
    found = unicode.decomposition(char).split()
    if not found:
        continue
    alike = found[0].startswith("<")
    if alike:
        kind = ONLY_ALIKE
    elif unicode.normalize("NFC", char) != char:
        kind = STAYS_APART
    else:
        kind = COMPOSES if unicode.normalize("NFKC", char) == char else COMPOSES_UNLESS_ALIKE
    into = words("".join(chr(int(one, 16)) for one in found[alike:]))
    parts += [code, kind << 8 | len(into), *into]
print(f"// Written by tools/unicode.py from Unicode {unicode.unidata_version}. Each: the character, its kind and how many follow, and those.")
show("PARTS", parts)
print("// Each: the first and the last character, and the order in which they stand behind a letter.")
show("ORDERS", [value for one in classes for value in one])
