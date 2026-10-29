#!/bin/sh
# Builds Tools/ui-drive/ui-drive.swift into build/ui-drive. The host process (terminal / T3 Code) needs
# Accessibility and Screen Recording permission. Run `build/ui-drive help` for the commands.
set -e
cd "$(dirname "$0")/../.."
mkdir -p build
swiftc -O Tools/ui-drive/ui-drive.swift -o build/ui-drive
echo "built build/ui-drive"
