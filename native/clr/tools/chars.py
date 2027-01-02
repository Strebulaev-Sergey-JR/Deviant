#!/usr/bin/env python3
"""Writes src/chars.inc: kinds, values and the other case of characters, for the library of old players.
Usage: chars.py > src/chars.inc"""
import unicodedata as unicode

KINDS = "Lu Ll Lt Lm Lo Mn Mc Me Nd Nl No Zs Zl Zp Cc Cf Cs Co Pc Pd Ps Pe Pi Pf Po Sm Sc Sk So Cn".split()


def other(code, change):
    made = change(chr(code))
    return ord(made) if len(made) == 1 and ord(made) < 0x10000 else code


def show(kind, name, values):
    print(f"const {kind} {name}[] = {{")
    line = ""
    for value in values:
        if len(line) + len(str(value)) > 158:
            print(line)
            line = ""
        line += f"{value},"
    print(line + "\n};")


def runs(values):
    out, before = [], None
    for code, value in enumerate(values):
        if value != before:
            out += [code, value]
            before = value
    return out


numbers = [-1.0]
places = []
for code in range(0x10000):
    value = unicode.numeric(chr(code), None)
    if value is None:
        places.append(0)
        continue
    if value not in numbers:
        numbers.append(value)
    places.append(numbers.index(value))

print(f"// Written by tools/chars.py from Unicode {unicode.unidata_version}. Runs: where one begins and what holds from there on.")
show("u16", "KIND_RUNS", runs([KINDS.index(unicode.category(chr(code))) for code in range(0x10000)]))
show("u16", "NUMBER_RUNS", runs(places))
show("double", "NUMBER_VALUES", numbers)
show("u16", "LOWER_RUNS", runs([(other(code, str.lower) - code) & 0xFFFF for code in range(0x10000)]))
show("u16", "UPPER_RUNS", runs([(other(code, str.upper) - code) & 0xFFFF for code in range(0x10000)]))
