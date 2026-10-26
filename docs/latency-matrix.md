# Device matrix

Record, for each device and rate: `/status` `minMarginFrames`, `late` (dropouts), the driver's safety offset once settled, and
the added latency shown in the window. Procedure: play audio through Zero Hijack for 5 minutes at the device's default
buffer, then read the values (`curl "http://127.0.0.1:47831/status?token=…"`, HTTP control must be on).

| Device | Transport | Rate | Buffer | Settled safety | Added (ms) | min margin | Dropouts | Notes |
|---|---|---|---|---|---|---|---|---|
| USB interface (reference, 64 frames) | USB | 48 kHz | 64 | 118 | ~1.5 | 522 on start | 0 | formula baseline; also 44.1 / 88.2 / 96 / 192 kHz run with 0 dropouts (safety 118 / 142 / 142 / 190) |
| MacBook Pro Speakers | Built-in | 48 kHz | 64 (requested) | 174 | — | — | 0 | followed a Control Center change, 0 dropouts in ~10 s |
| AirPods (A2DP) | Bluetooth | | | | | | | **not measured** |
| AirPods (mic active, 16/24 kHz) | Bluetooth | | | | | | | **not measured** (the driver now accepts 16/24 kHz) |
| USB class-compliant interface | USB | | | | | | | **not measured** |
| HDMI / DisplayPort monitor | Display | | | | | | | **not measured** |
| AirPlay | AirPlay | | | | | | | **not measured** |
| Aggregate device | Aggregate | | | | | | | **not measured** |

Also record, per device: hot-unplug behaviour and sleep/wake behaviour.
