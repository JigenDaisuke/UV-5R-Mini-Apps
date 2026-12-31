#!/usr/bin/env python3
"""GMRS protocol/scanner checks: python3 gmrs/tests/run.py /path/to/firmware."""
from pathlib import Path
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
firmware = Path(sys.argv[1]).resolve()
with tempfile.TemporaryDirectory() as directory:
    exe = Path(directory) / "gmrs-host"
    flags = ["-Wl,-dead_strip", "-Wno-ignored-attributes", "-Wno-deprecated-declarations"] if sys.platform == "darwin" else ["-Wl,--gc-sections"]
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-DREMOTE_ENABLE=1",
                    "-ffunction-sections", "-fdata-sections", "-fsanitize=address,undefined",
                    "-I" + str(firmware / "src"), str(here / "protocol_host.c"),
                    str(here.parent / "skip.c"), *flags, "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
