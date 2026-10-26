#!/bin/sh
set -e
sudo rm -rf /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver
sudo killall coreaudiod || true
echo "Zero Hijack driver removed."
