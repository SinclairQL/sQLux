#!/usr/bin/env python3
"""KBD = FI: send Finnish host keys through the MCP bridge and check the
character codes that the QL ROM reads with INKEY$.

Usage: tests/kbd/fi.py [sqlux binary]   (default build/sqlux, run headless)
The Option combinations are those of macOS; on other hosts they are AltGr,
which the bridge cannot send, and are skipped. The bridge cannot send the + and , keys (they
separate the keys of a chord), nor < on a US host, where SDL names the
comma key <.
"""

import importlib.util
import os
import shutil
import sys
import time

root = os.path.abspath(os.path.join(os.path.dirname(__file__), "../.."))
spec = importlib.util.spec_from_file_location(
    "sqlux_mcp", os.path.join(root, "tools/sqlux-mcp.py"))
mcp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mcp)

# key, modifiers (ALT 1, CTRL 2, SHIFT 4), QL codes expected (none = ignored)
KEYS = [
    ("a", 0, [97]), ("a", 4, [65]), ("1", 0, [49]),
    ("å", 0, [0x82]), ("å", 4, [0xA2]),
    ("ä", 0, [0x80]), ("ä", 4, [0xA0]),
    ("ö", 0, [0x84]), ("ö", 4, [0xA4]),
    ("§", 0, [0xB6]), ("§", 4, [0xBA]),
    ("1", 4, [ord("!")]), ("2", 4, [ord('"')]), ("3", 4, [ord("#")]),
    ("4", 4, [ord("$")]), ("5", 4, [ord("%")]), ("6", 4, [ord("&")]),
    ("7", 4, [ord("/")]), ("8", 4, [ord("(")]), ("9", 4, [ord(")")]),
    ("0", 4, [ord("=")]),
    ("´", 0, []), ("´", 4, []), ("¨", 0, []),
    ("¨", 4, [ord("^")]), ("¨", 1, [ord("~")]),
    ("'", 0, [ord("'")]), ("'", 4, [ord("*")]),
    (".", 4, [ord(":")]), ("-", 0, [ord("-")]), ("-", 4, [ord("_")]),
    ("2", 1, [ord("@")]), ("3", 1, [0x60]), ("4", 1, [ord("$")]),
    ("7", 1, [ord("|")]), ("7", 5, [ord("\\")]),
    ("8", 1, [ord("[")]), ("9", 1, [ord("]")]),
    ("8", 5, [ord("{")]), ("9", 5, [ord("}")]),
]
if sys.platform != "darwin":
    KEYS = [key for key in KEYS if not key[1] & 1]

PROGRAM = """100 OPEN_NEW #3,win1_out
110 REPeat l
120 k=CODE(INKEY$(-1))
130 IF k=10: CLOSE #3: STOP
140 PRINT #3,k
150 END REPeat l
"""


def main():
    sqlux = os.path.abspath(sys.argv[1] if len(sys.argv) > 1
                            else os.path.join(root, "build/sqlux"))
    work = os.path.join(root, "build/kbd-test")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(os.path.join(work, "win"))
    with open(os.path.join(work, "win/fi_bas"), "w") as f:
        f.write(PROGRAM)
    with open(os.path.join(work, "test.ini"), "w") as f:
        f.write("SYSROM = MIN198.rom\nROMDIR = %s/roms\nRAMTOP = 256\n"
                "SKIP_BOOT = 1\nKBD = FI\nDEVICE = WIN1,%s/win/\n"
                "BOOT_CMD = LRUN win1_fi_bas\n" % (root, work))

    os.environ.update(SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy")
    emulator = mcp.Emulator([sqlux, "-f", os.path.join(work, "test.ini")], work)
    try:
        time.sleep(3)
        for key, mods, _ in KEYS + [("Return", 0, [])]:
            try:
                emulator.request(mcp.KEY, 60, mods, key.encode())
            except ValueError as error:
                raise SystemExit("key %r mods %d: %s" % (key, mods, error))
            time.sleep(0.08)
        time.sleep(1)
    finally:
        emulator.close()

    with open(os.path.join(work, "win/out")) as f:
        got = [int(line) for line in f.read().split()]
    expected = [code for _, _, codes in KEYS for code in codes]
    failed = 0
    position = 0
    for key, mods, codes in KEYS:
        seen = got[position:position + len(codes)]
        position += len(codes)
        if seen != codes:
            failed += 1
            print("FAIL %r mods %d: expected %s, got %s" % (key, mods, codes, seen))
    if got != expected and not failed:
        failed += 1
        print("FAIL extra codes: %s" % got[len(expected):])
    print("%d/%d keys OK" % (len(KEYS) - failed, len(KEYS)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
