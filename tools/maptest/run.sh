#!/bin/sh
# Parity test: the firmware's graph runtime (src/anim/anim_map.cpp) against the editor's simulation.
# Needs g++, node with playwright (chromium).  Run from this folder:  sh run.sh
set -e
cd "$(dirname "$0")"
g++ -std=gnu++17 -O1 -I../../src -o maptest maptest.cpp ../../src/anim/anim_map.cpp
mkdir -p par
NODE_PATH=$(npm root -g) node gen.js "$(cd .. && pwd)/mapping_editor.html"   # writes par/*.json, *.sched, *.editor
python3 cmp.py                                                              # expect max|diff| around 1e-5
