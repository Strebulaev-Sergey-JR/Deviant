#!/usr/bin/env python3
"""Compares layouts.txt with what Microsoft's compiler makes of Valve's public headers.

    layout.py HEADERS CLANG

HEADERS holds a folder steamworks_sdk_* for every release of Steamworks. Clang, told to lay out
classes as Microsoft's compiler does, says where every call stands and what it takes.
"""
import os
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import make  # noqa: E402

# The little of the standard library that the headers use.
STUBS = {
    'string.h': '''#pragma once
        typedef decltype(sizeof 0) size_t;
        extern "C" { void* memcpy(void*, const void*, size_t); void* memset(void*, int, size_t); int memcmp(const void*, const void*, size_t);
        void* memmove(void*, const void*, size_t); size_t strlen(const char*); int strcmp(const char*, const char*); char* strcpy(char*, const char*);
        char* strncpy(char*, const char*, size_t); char* strcat(char*, const char*); int strncmp(const char*, const char*, size_t); }''',
    'stdio.h': '''#pragma once
        typedef decltype(sizeof 0) size_t;
        extern "C" { int snprintf(char*, size_t, const char*, ...); int _snprintf(char*, size_t, const char*, ...);
        int sprintf(char*, const char*, ...); int printf(const char*, ...); }''',
    'assert.h': '#pragma once\n#define assert(x) ((void)0)',
}
# The same call under the name it had in some releases.
RENAMED = {'SetGameType': 'SetGameTags', 'GetISteamUnifiedMessages': 'DEPRECATED_GetISteamUnifiedMessages',
           'Set_SteamAPI_CPostAPIResultInProcess': 'DEPRECATED_Set_SteamAPI_CPostAPIResultInProcess',
           'InitiateGameConnection': 'InitiateGameConnection_DEPRECATED'}
ALSO = ('isteam', 'steam_gameserver', 'steamnetworkingfakeip')
NEWEST = 'steamworks_sdk_165'
# It was gone before Steam opened to games of others.
GONE = ('ISteamBilling',)


def compile(clang, folder, stubs, bits, source, *more):
    target = {64: 'x86_64', 32: 'i686'}[bits] + '-pc-windows-msvc'
    command = [clang, f'--target={target}', '-std=c++14', '-ffreestanding', '-fno-access-control', '-w',
               '-D_WINDOWS', '-DNULL=0', '-I', stubs, '-I', folder,
               '-x', 'c++', '-', *more]
    return subprocess.run(command, input=source, capture_output=True, text=True)


def main(headers, clang):
    known = {name: calls for _, name, calls in make.read(os.path.join(make.HERE, 'layouts.txt'))}
    wrong, compared, seen = [], 0, set()
    sizes, included = {}, {}
    with tempfile.TemporaryDirectory() as stubs:
        for name, text in STUBS.items():
            with open(os.path.join(stubs, name), 'w') as out:
                out.write(text)
        for sdk in sorted(os.listdir(headers)):
            folder = os.path.join(headers, sdk)
            if not sdk.startswith('steamworks_sdk_'):
                continue
            files = [f for f in sorted(os.listdir(folder)) if f.endswith('.h') and 'ps3' not in f]
            texts = {f: open(os.path.join(folder, f), encoding='latin-1').read() for f in files}
            texts = {f: text for f, text in texts.items() if not text.lstrip().startswith('#error')}
            # Each part's class and the version its header says it is.
            parts = {}
            versions = {}
            for file, text in texts.items():
                for version in re.findall(r'#define\s+\w*INTERFACE_VERSION\w*\s+"(\w+)"', text):
                    versions.setdefault(file, []).append(version)
                for found in re.finditer(r'^class (ISteam\w+)\s*(?:\n\s*)?\{', text, re.M):
                    # Not what a game makes itself, nor what it cannot ask for by a name.
                    if not found.group(1).endswith(('Response', 'Signaling', 'RecvContext')) and found.group(1) not in GONE and versions.get(file):
                        parts[found.group(1)] = file
            includes = included[sdk] = '#include "steam_api.h"\n' + ''.join(f'#include "{f}"\n' for f in texts if f.startswith(ALSO))
            for part, file in parts.items():
                body = re.sub(r'//[^\n]*|/\*.*?\*/', '', texts[file][texts[file].index('class ' + part):], flags=re.S)
                first = re.search(r'virtual [^;(]*?(\w+)\s*\(', body)
                names = [n for n in re.findall(r'virtual [^;(]*?(\w+)\s*\(', body[:body.index('\n}')])]
                single = next((n for n in names if names.count(n) == 1 and n != part), None)
                if not first or not single:
                    continue
                for bits in (64, 32):
                    source = f'{includes}\nauto used = &{part}::{single};\n'
                    made = compile(clang, folder, stubs, bits, source, '-S', '-emit-llvm', '-o', os.devnull, '-Xclang', '-fdump-vtable-layouts')
                    if made.returncode:
                        wrong.append(f'{sdk}: {part} does not compile: ' + error(made))
                        break
                    block = re.search(rf"VFTable indices for '{part}' \((\d+) entr.*?\n(.*?)\n\n", made.stdout + '\n\n', re.S)
                    if not block:
                        wrong.append(f'{sdk}: nothing said of {part}: ' + made.stdout[:300])
                        break
                    real = []
                    for line in block.group(2).split('\n'):
                        call = re.match(r"\s*\d+ \| (.*?)(\w+)::(~?\w+)\((.*)\)", line)
                        if call:
                            real.append((call.group(3), split(call.group(4)), call.group(1).strip()))
                    # One header may hold more than one part.
                    match = [v for v in versions.get(file, []) if v in known and v not in seen and similar(known[v], real)] or \
                        [v for v in versions.get(file, []) if v in known and similar(known[v], real)]
                    if not match:
                        wrong.append(f'{sdk}: {part}, {versions.get(file)}: ' + differs(known, versions.get(file, []), real))
                        break
                    seen.add(match[0])
                    compared += 1
                    for (_, arguments, _), (_, types, _) in zip(make.placed(known[match[0]]), real):
                        for code, kind in zip(re.findall(r'\(s\d+\)|[a-z]', arguments), types):
                            # Some kinds are declared inside the part itself.
                            inside = re.search(rf'enum {re.escape(kind)}\b', body)
                            sizes.setdefault((sdk, bits), {})[f'{part}::{kind}' if inside else kind] = code
        for (sdk, bits), kinds in sizes.items():
            folder = os.path.join(headers, sdk)
            source = included[sdk]
            for kind, code in kinds.items():
                if '*' in kind or '&' in kind or '(' in kind:
                    if code != 'p':
                        wrong.append(f'{sdk}: {kind} is not {code}')
                    continue
                # What does not fit a register is handed over by its address in 64 bits, so there any size will do.
                size = '> 8' if bits == 64 and code.startswith('(') and int(code[2:-1]) > 8 else {'b': '== 1', 'i': '<= 4', 'l': '== 8', 'f': '== 4', 'd': '== 8', 'p': '== sizeof(void*)'}.get(code) or f'== {code[2:-1]}'
                source += f'static_assert(sizeof({kind}) {size}, "{code}");\n'
                source += f'static_assert(__is_floating_point({kind}) == {"true" if code in "fd" else "false"}, "{code}");\n'
            made = compile(clang, folder, stubs, bits, source, '-fsyntax-only')
            if made.returncode:
                wrong.append(f'{sdk}, {bits} bits: ' + error(made))
        wrong += records(clang, os.path.join(headers, NEWEST), stubs, included[NEWEST])
    for line in wrong:
        print(line)
    missing = sorted(set(known) - seen)
    print(f'{compared} parts compared, {len(seen)} of {len(known)} versions seen, {len(wrong)} wrong')
    if missing:
        print('Not seen in any header:', ' '.join(missing))
    return 1 if wrong or missing else 0


def records(clang, folder, stubs, source):
    """What is wrong with the records in records.h, which the test's game reads."""
    mine = os.path.join(make.HERE, 'test', 'records.h')
    names = re.findall(r'^struct (\w+) \{', open(mine).read(), re.M)
    source += f'#include "{mine}"\n' + ''.join(f'static_assert(sizeof({name}) == sizeof({name}_t), "{name}");\n' for name in names)
    found = []
    for bits in (64, 32):
        made = compile(clang, folder, stubs, bits, source, '-fsyntax-only')
        if made.returncode:
            found.append(f'records.h, {bits} bits: ' + error(made))
    return found


def error(made):
    return '; '.join(line for line in made.stderr.split('\n') if ' error: ' in line)[:600]


def split(arguments):
    """The types of a list of arguments, minding the brackets inside them."""
    types, depth, start = [], 0, 0
    for at, letter in enumerate(arguments):
        depth += letter in '(<'
        depth -= letter in ')>'
        if letter == ',' and not depth:
            types.append(arguments[start:at].strip())
            start = at + 1
    last = arguments[start:].strip()
    return types + [last] if last and last != 'void' else types


def shape(calls):
    return [(c[0].split('/')[0], len(re.findall(r'\(s\d+\)|[a-z]', c[1]))) for c in make.placed(calls)]


def similar(calls, real):
    mine = shape(calls)
    # A later release may have the same version with more at its end; layouts.txt has the longest.
    return len(real) <= len(mine) and all(same(*pair) for pair in zip(mine, named(real)))


def named(real):
    return [('Destroy', 1) if name.startswith('~') else (name, len(types)) for name, types, _ in real]


def same(mine, theirs):
    return mine[1] == theirs[1] and mine[0] in (theirs[0], RENAMED.get(theirs[0]))


def differs(known, versions, real):
    for version in versions:
        if version not in known:
            continue
        for n, (mine, theirs) in enumerate(zip(shape(known[version]), named(real))):
            if not same(mine, theirs):
                return f'{version} has {mine} at {n}, not {theirs}'
        return f'{version} has {len(known[version])} calls, not {len(real)}'
    return 'no such version'


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))
