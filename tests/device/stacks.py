# For gdb: writes the registers of every thread and the stacks of those that run Windows code.
import os
import struct

import gdb

out = open(os.environ["STACKS"], "wb")
process = gdb.selected_inferior()


def read(at, size):
    try:
        return bytes(process.read_memory(at, size))
    except gdb.error:
        return b""


def keep(at, size):
    data = b"".join(read(at + n, 4096) or b"\0" * 4096 for n in range(0, size, 4096))
    out.write(struct.pack("<QQ", at, len(data)) + data)


for thread in process.threads():
    thread.switch()
    frame = gdb.newest_frame()
    names = ["x%d" % n for n in range(31)] + ["sp", "pc"]
    registers = [int(frame.read_register(n)) & (1 << 64) - 1 for n in names]
    out.write(struct.pack("<QQ", 0, thread.ptid[1]) + struct.pack("<33Q", *registers))
    block = registers[18]
    own = read(block + 0x30, 8)
    if len(own) != 8 or struct.unpack("<Q", own)[0] != block:
        continue
    keep(block, 0x2000)
    base, limit = struct.unpack("<QQ", read(block + 8, 16))
    if 0 < base - limit < 1 << 21:
        keep(limit, base - limit)
    area = struct.unpack("<Q", read(block + 0x1788, 8))[0]
    if area:
        fields = read(area, 0x40)
        if len(fields) == 0x40:
            state, high, low = struct.unpack("<Q", fields[0x30:0x38])[0], *struct.unpack("<QQ", fields[8:24])
            out.write(struct.pack("<QQ", area, 0x40) + fields)
            keep(state, 0x1000)
            keep((high - 0x4000) & ~4095, 0x4000)
out.close()
