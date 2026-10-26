# Latency and buffer

The driver delivers audio in chunks (the sizes the apps ask for) with little lead, and the interface reads a whole buffer at
once. The margin with which data arrives is `driver chunk + safety − 2·buffer − 30` frames, so the driver's *safety offset*
has to grow with the interface buffer. The app computes it at start (`latency::startEstimate`) and corrects it every second
from the measured margin (`latency::SafetyTuner`): it raises it at once when something arrives late (two bad readings in a
row, in steps of at most 128, never above `tunerBound`), and lowers it in one step after 12 seconds of ample slack, never
within 60 seconds of a raise. Each change makes the HAL pause audio for about 25 ms, which is why changes are rare.

Added latency ≈ `safety − (the interface's own safety offset)` frames: with a 64-frame buffer and apps asking for 64-frame
chunks, about 1.5–1.9 ms; with big chunks (a browser alone) about 0.5 ms.

## Per transport

The formula was measured on a USB interface. Other transports start from the same formula plus an extra (and the tuner may go
further above the estimate): see `Source/engine/Latency.h`. Those extras are reasoned, not measured; the matrix in
[latency-matrix.md](latency-matrix.md) is where measured values replace them.

`/status` (local HTTP) shows `driverSafety`, `driverCycleFrames`, `minMarginFrames`; Settings › Advanced › Copy diagnostics
includes them.
