#!/bin/sh
# Builds the verification harness into Tools/verify/zhv (next to its fixtures). Run `Tools/verify/zhv help`.
set -e
cd "$(dirname "$0")"
# A bundle id, as every real app has: the driver matches a process the app has not seen yet by it, and tones prove that path.
swiftc -O zhv.swift -o zhv -Xlinker -sectcreate -Xlinker __TEXT -Xlinker __info_plist -Xlinker Info.plist
echo "built Tools/verify/zhv"
