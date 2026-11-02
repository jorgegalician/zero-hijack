# Latency and buffer

The driver delivers audio in chunks (the sizes the apps ask for) with little lead, and the interface reads a whole buffer at
once. The margin with which data arrives is `driver chunk + safety − 2·buffer − 30` frames, so the driver's *safety offset*
has to grow with the interface buffer. The app computes it at start (`latency::startEstimate`) and corrects it every second
from the measured margin (`latency::SafetyTuner`): it raises it at once when something arrives late (two bad readings in a
row, in steps of at most 128, never above `tunerBound`), and lowers it in one step after 12 seconds of ample slack, never
within 60 seconds of a raise. Each change makes the HAL pause audio for about 25 ms, which is why changes are rare.

The margin is not fixed for a given offset. Each restart of the driver's IO (a resume, an offset change, a client
joining) gives it a new phase against the device's IO, which moves the margin by hundreds of frames: on AirPods, at the
same offset and client, the smallest margin read 240 after one restart and 532 after the next. So the tuner never cuts
below `tunerFloor`. On Bluetooth and AirPlay that is the formula itself (1014 frames, about 21 ms, at a 512-frame
buffer), which holds for the smallest client at any phase and is small next to the 100 ms or more these devices add.
Interfaces and the other outputs trim down to the 48-frame minimum.

Added latency ≈ `safety − (the interface's own safety offset)` frames: with a 64-frame buffer and apps asking for 64-frame
chunks, about 1.5–1.9 ms; with big chunks (a browser alone) about 0.5 ms.

## Per transport

The formula was measured on a USB interface. Other transports start from the same formula plus an extra (and the tuner may go
further above the estimate): see `Source/engine/Latency.h`. Those extras are reasoned, not measured; the matrix in
the matrix below is where measured values replace them.

Settings › Advanced › Copy diagnostics shows `driverSafety`, `driverCycleFrames` and `minMarginFrames`.

## Device matrix

Record, per device and rate: `minMarginFrames`, dropouts, the driver's settled safety offset and the added latency shown in
the window. Play audio for 5 minutes at the device's default buffer, then read the values from Copy diagnostics. Also note
hot-unplug and sleep/wake behaviour.

| Device | Transport | Rate | Buffer | Settled safety | Added (ms) | Dropouts |
|---|---|---|---|---|---|---|
| USB interface (reference) | USB | 48 kHz | 64 | 118 | ~1.5 | 0 |
| USB interface (reference) | USB | 44.1 / 88.2 / 96 / 192 kHz | 64 | 118 / 142 / 142 / 190 | | 0 |
| MacBook Pro Speakers | Built-in | 48 kHz | 64 | 174 | | 0 |

Not measured: AirPods (A2DP, and with mic at 16/24 kHz), other USB class-compliant interfaces, HDMI / DisplayPort,
AirPlay, aggregate devices.
