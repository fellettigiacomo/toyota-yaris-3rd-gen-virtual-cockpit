"""PlatformIO post-build step: remote.uf2, what the board's USB drive takes.

Made by the framework's own uf2conv.py from firmware.hex, then read back and
checked here: the family the XIAO's bootloader looks for, and that everything in
it falls inside the program's space, so that a wrong linker script cannot reach a
board. Never over the SoftDevice below it or the bootloader above it.
"""

import pathlib
import struct
import subprocess
import sys

Import("env")  # noqa: F821 -- provided by PlatformIO/SCons

FAMILY = 0xADA52840
START, END = 0x27000, 0xED000


def check(path):
    data = path.read_bytes()
    assert data and len(data) % 512 == 0, "not whole blocks"
    count = len(data) // 512
    lowest, highest = END, 0
    for i in range(count):
        magic0, magic1, flags, address, size, number, total, family = struct.unpack_from("<8I", data, i * 512)
        (magic_end,) = struct.unpack_from("<I", data, i * 512 + 508)
        assert (magic0, magic1, magic_end) == (0x0A324655, 0x9E5D5157, 0x0AB16F30), f"block {i}: magic"
        assert flags & 0x2000 and family == FAMILY, f"block {i}: family {family:#x}"
        assert number == i and total == count, f"block {i}: numbering"
        assert size == 256 and address % 256 == 0, f"block {i}: size"
        lowest, highest = min(lowest, address), max(highest, address + size)
    assert lowest == START and highest <= END, f"{lowest:#x}-{highest:#x} is not the program's space"
    stack, reset = struct.unpack_from("<2I", data, 32)
    assert 0x20006000 < stack <= 0x20040000 and START < reset < END and reset & 1, "no vector table at the start"
    print(f"[uf2] {path.name}: {count} blocks, {lowest:#x}-{highest:#x}")


def make(target, source, env):
    build = pathlib.Path(env.subst("$BUILD_DIR"))
    tool = pathlib.Path(env.PioPlatform().get_package_dir("framework-arduinoadafruitnrf52")) / "tools/uf2conv/uf2conv.py"
    out = build / "remote.uf2"
    subprocess.check_call(
        [sys.executable, str(tool), str(build / "firmware.hex"), "-c", "-f", hex(FAMILY), "-o", str(out)],
        stdout=subprocess.DEVNULL,
    )
    check(out)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.hex", make)  # noqa: F821
