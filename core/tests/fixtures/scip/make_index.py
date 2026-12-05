#!/usr/bin/env python3
"""Writes index.scip, the SCIP index of src/ that the code index tests read.

It encodes what scip-typescript writes for these two files, by hand, so the
fixture needs no indexer: run it again after changing src/ or the occurrences
below. Python 3.9, standard library only.
"""

import os


def varint(value):
    out = bytearray()
    value &= (1 << 64) - 1
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def key(field, wire):
    return varint((field << 3) | wire)


def string(field, text):
    data = text.encode("utf-8") if isinstance(text, str) else text
    return key(field, 2) + varint(len(data)) + data


def number(field, value):
    return key(field, 0) + varint(value)


def packed(field, values):
    return string(field, b"".join(varint(v) for v in values))


GREET = "scip-typescript npm fixture 1.0.0 src/`greet.ts`/greet()."
NAME = "scip-typescript npm fixture 1.0.0 src/`greet.ts`/greet().(name)"
CONSOLE = "scip-typescript npm typescript 6.0.3 lib/`lib.dom.d.ts`/console."
LOG = "scip-typescript npm typescript 6.0.3 lib/`lib.dom.d.ts`/Console#log()."


def occurrence(symbol, roles=0, legacy=None, single=None):
    data = b""
    if legacy is not None:
        data += packed(1, legacy)
    if single is not None:
        data += string(8, b"".join(number(i + 1, v) for i, v in enumerate(single)))
    data += string(2, symbol)
    if roles:
        data += number(3, roles)
    return data


def symbol(name, docs=(), signature=None, display=None, kind=0):
    data = string(1, name)
    for doc in docs:
        data += string(3, doc)
    if kind:
        data += number(5, kind)
    if display:
        data += string(6, display)
    if signature:
        data += string(7, string(4, "typescript") + string(5, signature))
    return data


greet = (
    string(4, "typescript")
    + string(1, "src/greet.ts")
    + string(2, occurrence(GREET, 1, legacy=[1, 16, 21]))
    + string(2, occurrence(NAME, 1, legacy=[1, 22, 26]))
    + string(2, occurrence(NAME, 0, single=[2, 22, 26]))
    + string(3, symbol(GREET, ["Greets someone by name."],
                       "function greet(name: string): string", "greet", 17))
    + string(3, symbol(NAME, [], "(parameter) name: string", "name", 37))
    + number(6, 2)
)

main = (
    string(4, "typescript")
    + string(1, "src/main.ts")
    + string(2, occurrence(GREET, 2, legacy=[0, 9, 14]))
    + string(2, occurrence("local 0", 1, single=[1, 6, 13]))
    + string(2, occurrence(GREET, 0, legacy=[1, 16, 21]))
    + string(2, occurrence(CONSOLE, 0, legacy=[2, 0, 7]))
    + string(2, occurrence(LOG, 0, legacy=[2, 8, 11]))
    + string(2, occurrence("local 0", 0, legacy=[2, 12, 19]))
    + string(3, symbol("local 0", [], "const message: string", "message"))
    + number(6, 2)
)

metadata = (
    number(1, 0)
    + string(2, string(1, "scip-typescript") + string(2, "0.6.2"))
    + string(3, "file:///fixture/")
    + number(4, 1)
)

external = symbol(CONSOLE, ["The `console` object provides access to the debugging console."],
                  "var console: Console", "console", 61)
external_log = symbol(LOG, [], "(method) Console.log(...data: any[]): void", "log", 26)

index = string(1, metadata) + string(2, greet) + string(2, main)
index += string(3, external) + string(3, external_log)

here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, "index.scip"), "wb") as out:
    out.write(index)
