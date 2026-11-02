#!/bin/sh
# Builds the verification harness into Tools/verify/zhv (next to its fixtures). Run `Tools/verify/zhv help`.
set -e
cd "$(dirname "$0")"
swiftc -O zhv.swift -o zhv
echo "built Tools/verify/zhv"
