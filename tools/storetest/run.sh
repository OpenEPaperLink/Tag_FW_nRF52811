#!/bin/sh
# Runs the firmware's storage code on a simulated flash chip: power cuts, bad bytes, used-up counters. Needs g++
D=$(cd "$(dirname "$0")" && pwd); O=$(mktemp)
g++ -O2 -w -I"$D" -I"$D/../../tag_fw/oepl2" "$D/test.cpp" "$D/../../tag_fw/oepl2/store.cpp" -o "$O" && "$O" | grep -v '^store:'
rm -f "$O"
