#!/usr/bin/env python3
# Turns layouts.txt into the tables a game calls through, and a list of the versions known.
#
#   make.py tables calls.h out.inc    the C++ tables; what calls.h declares is called, the rest answers
#                                     with nothing and is reported as missed
#   make.py versions out.txt          the names of all versions, one to a line
#   make.py order out.txt             every version with its calls in the order they stand in memory
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CALL = re.compile(r'([\w/]+)\(((?:[a-z]|\(s\d+\))*)\)(s\d+|[a-z])$')


def read(path):
    """Every version as (part, name, [(call, arguments, result)]), as the headers order them."""
    parts, version, current = [], {}, None
    part = None
    for number, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.rstrip('\n')
        if not line or line.startswith('#'):
            continue
        if line.startswith('['):
            part = line[1:-1]
        elif not line.startswith(' '):
            name, _, base = line.partition(' from ')
            current = list(version[base]) if base else []
            version[name] = current
            parts.append((part, name, current))
            edit = None
        else:
            words = line.split()
            if words[0] == '-':
                edit, words = 'out', words[1:]
            elif words[0] == '+':
                after = words[2].rstrip(':')
                at = 0 if after == 'start' else 1 + [c[0] for c in current].index(after)
                edit, words = 'in', words[3:]
            elif not line.startswith('    '):
                edit, at = 'in', len(current)
            for word in words:
                if edit == 'out':
                    del current[[c[0] for c in current].index(word)]
                    continue
                call = CALL.match(word)
                if not call:
                    sys.exit(f'layouts.txt:{number}: not a call: {word}')
                current.insert(at, call.groups())
                at += 1
    return parts


def placed(calls):
    """The calls as they stand in memory: one name's together at the first one's place, last one first."""
    order, groups = [], {}
    for call in calls:
        name = call[0].split('/')[0]
        if name not in groups:
            groups[name] = []
            order.append(name)
        groups[name].insert(0, call)
    return [call for name in order for call in groups[name]]


def served(path):
    """The calls calls.h declares, by part, each with how many arguments it takes."""
    found, part = {}, None
    for line in open(path, encoding='utf-8'):
        start = re.match(r'struct (\w+) \{', line)
        if start:
            part = start.group(1)
            found[part] = set()
        elif line.startswith('}'):
            part = None
        elif part:
            call = re.match(r'\s+static [\w *]*?[ *](\w+)\((.*)\);', line)
            if call:
                found[part].add((call.group(1), len(call.group(2).split(',')) if call.group(2) else 0))
    return found


KINDS = {'v': 'void', 'b': 'u8', 'i': 'int', 'l': 'u64', 'f': 'float', 'd': 'double', 'p': 'const void*'}


def tables(calls_path, out_path):
    parts = read(os.path.join(HERE, 'layouts.txt'))
    known = served(calls_path)
    wrappers, missing, faces, listed, used = {}, [], [], [], set()

    def wrapper(part, call):
        name, arguments, result = call
        key = (part, name, arguments, result)
        if key in wrappers:
            return wrappers[key][0]
        plain = name.replace('/', '')
        symbol = f'{part}_{plain}_{len(wrappers)}'
        types = re.findall(r'\(s\d+\)|[a-z]', arguments)
        taken, given = [], []
        for n, kind in enumerate(types):
            if kind[0] == '(':
                taken.append(f'Bytes<{kind[2:-1]}> a{n}')
                given.append(f'a{n}')
            else:
                taken.append(f'{KINDS[kind] if kind != "p" else "void*"} a{n}')
                given.append(f'Any{{a{n}}}' if kind == 'p' else f'a{n}')
        hidden = result[0] == 's'
        head = ['void*'] + ([f'Bytes<{result[1:]}>* out'] if hidden else []) + taken
        kind = 'void*' if hidden else KINDS[result]
        target = plain if (plain, len(types)) in known.get(part, ()) else None
        if target:
            used.add((part, plain, len(types)))
            made = f'{part}::{target}({", ".join(given)})'
            if hidden:
                body = f'const auto value = {made}; static_assert(sizeof value == sizeof *out); memcpy(out, &value, sizeof value); return out;'
            elif result == 'v':
                body = f'{made};'
            else:
                body = f'return {made};'
        else:
            title = f'{part}::{name}'
            if title not in missing:
                missing.append(title)
            body = f'missed({missing.index(title)});'
            if hidden:
                body += ' memset(out, 0, sizeof *out); return out;'
            elif result != 'v':
                body += ' return 0;'
        wrappers[key] = (symbol, f'static {kind} THISCALL {symbol}({", ".join(head)}) {{ {body} }}')
        return symbol

    for part, version, calls in parts:
        rows = [wrapper(part, call) for call in placed(calls)]
        faces.append(f'static const void* const table_{version}[] = {{' +
                     ', '.join(f'(const void*)&{row}' for row in rows) + '};')
        listed.append(f'    {{"{version}", "{part}", {{table_{version}}}}},')
    for part in known:
        for name, count in known[part]:
            if (part, name, count) not in used:
                sys.exit(f'{calls_path}: {part}::{name} with {count} arguments is in no version')
    with open(out_path, 'w', encoding='utf-8') as out:
        out.write('// Made by make.py from layouts.txt.\n')
        out.write('static const char* const missingNames[] = {\n' + ''.join(f'    "{m}",\n' for m in missing) + '};\n')
        out.write('\n'.join(row for _, row in wrappers.values()) + '\n')
        out.write('\n'.join(faces) + '\n')
        out.write('static const Version versions[] = {\n' + '\n'.join(listed) + '\n};\n')


if __name__ == '__main__':
    what = sys.argv[1] if len(sys.argv) > 1 else ''
    if what == 'tables':
        tables(sys.argv[2], sys.argv[3])
    elif what == 'versions':
        with open(sys.argv[2], 'w', encoding='utf-8') as out:
            out.write(''.join(name + '\n' for _, name, _ in read(os.path.join(HERE, 'layouts.txt'))))
    elif what == 'order':
        with open(sys.argv[2], 'w', encoding='utf-8') as out:
            for _, name, calls in read(os.path.join(HERE, 'layouts.txt')):
                out.write(name + '\n' + ''.join(f'  {c}({a}){r}\n' for c, a, r in placed(calls)))
    else:
        sys.exit(__doc__ or 'usage: make.py tables|versions|order')
