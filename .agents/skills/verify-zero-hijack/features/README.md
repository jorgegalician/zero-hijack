# Zero Hijack feature map

Each file is one user-facing feature. Status says where it was driven: **VM** (Tools/verify/vm.sh) or **host**. It says what the feature is, how a user reaches it, how to drive it with `zhv`, and which end state proves it. A file marked **driven** has been run end to end with the harness. **Not yet driven** means its steps come from the source and still need a live run (use `maintain-verification-skill`).

| Feature | File | Status |
|---|---|---|
| Audio through the driver, measured by the strips | [audio-path.md](audio-path.md) | host and VM 2026-11-02 |
| Strip controls: mute, bypass, volume, peak reset | [strip-controls.md](strip-controls.md) | host 2026-11-02 (mute, volume, drawer, Listen, reset, persistence) |
| Plug-in chain: browser, add, enable, editor | [plugin-chain.md](plugin-chain.md) | host and VM 2026-11-02 |
| Saved chains and the strip menus | [chains-and-menus.md](chains-and-menus.md) | save as new + restart: host and VM 2026-11-02; load into another strip and scenes not yet driven |
| First run | [first-run.md](first-run.md) | not yet driven |
