#!/bin/sh
# Builds the app and renders every window into preview/. The build output goes to preview/build.log.
cd "$(dirname "$0")/.." || exit 1
rm -f preview/build.log
echo "Building (a few minutes)..."
if cmake --build build --config Release --target ZeroHijackApp > preview/build.log 2>&1; then
    echo "Build ok. Rendering..."
    "build/ZeroHijackApp_artefacts/Release/Zero Hijack.app/Contents/MacOS/Zero Hijack" --preview "$PWD/preview" >> preview/build.log 2>&1
    echo "Done: $(ls preview/*.png | wc -l | tr -d ' ') renders in preview/"
else
    echo "Build failed. The errors are in preview/build.log, I will read them."
fi
