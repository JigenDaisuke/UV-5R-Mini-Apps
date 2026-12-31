#!/bin/sh
# Builds ../imbe.wasm. Needs Zig (pip install ziglang). Run from this folder.
python -m ziglang c++ -target wasm32-wasi -mexec-model=reactor -O2 -w -fno-exceptions -s -I . -o ../imbe.wasm *.cc
