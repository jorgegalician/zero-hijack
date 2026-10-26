# First install

Zero Hijack is not notarized by Apple (that needs a paid developer account), so macOS blocks the installer the first time.
You approve it once; nothing else in the installation prompts.

1. Download `ZeroHijack-<version>.pkg`. Compare its checksum with the `.sha256` file:
   `shasum -a 256 ZeroHijack-<version>.pkg`
2. Double-click the `.pkg`. macOS says it "cannot be opened because Apple cannot check it for malicious software".
   Click **Done** (not *Move to Bin*).
3. Open **System Settings › Privacy & Security** and scroll to the *Security* section. It says
   *"ZeroHijack-<version>.pkg" was blocked to protect your Mac.* Click **Open Anyway** and enter your password.
   (On macOS 15 right-click › Open no longer works.)
4. The installer opens. Click through it. At the end, sound on the Mac stops for a few seconds while the audio service
   restarts.
5. Open **Zero Hijack** from Applications. The app files placed by the installer are not quarantined, so macOS does not
   ask again for the app.

Every new download is a new file, so macOS asks again for each update's `.pkg`.

Screenshots of steps 2–3 for your macOS version belong in `docs/img/` (not included yet).

## If something goes wrong

- *The sound does not come back after installing:* wait ten seconds; if there is still none, open Settings › Sound and pick
  your speakers, then run `sudo killall coreaudiod`.
- *Zero Hijack says the driver is not installed:* Settings › Advanced › Install the driver.
- Settings › Advanced › Copy diagnostics, and paste it in your support message.
