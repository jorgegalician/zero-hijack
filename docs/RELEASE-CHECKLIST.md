# Before a public release

Decisions only the owner can take:

- [ ] **JUCE licence tier.** JUCE 8 is AGPLv3 or commercial. A closed-source binary needs a commercial tier whose revenue cap
      covers the expected revenue. Check the current JUCE 8 terms (also for the VST3 SDK bundled with JUCE 8.0.15).
- [ ] **Name.** "Zero Hijack" is close to Rogue Amoeba's trademarked *Audio Hijack*; consider another name before going public.
- [ ] **Support channel.** Feedback goes to the author's X and Instagram (`kFeedbackX`, `kFeedbackInstagram` in `Source/ui/Look.h`). Replace them with a support page or address before a public release.
- [ ] **Bundle identifiers.** `com.zerohijack.*` should sit on a domain you own.
- [ ] **EULA and privacy text** (`Resources/Legal/`) reviewed by a lawyer; they are templates.
- [ ] **Releases host** and `-DZH_UPDATE_URL=<base>/latest.json`.

Signing, once:

1. `sh Tools/make-signing-identity.sh`, then the printed `security add-trusted-cert …` line (asks for your password), and
   back up `~/.zerohijack-signing/`.
2. `ZH_DOWNLOAD_BASE=https://… sh Tools/release.sh` → `dist/ZeroHijack-<version>.pkg`, `.sha256`, `latest.json`.
3. Check two releases in a row print the same *Designated requirement* (`dist/designated-requirement.txt`).

If you join the Apple Developer Program later: Developer ID Application and Installer certificates, hardened runtime with
`com.apple.security.cs.disable-library-validation` (and `allow-unsigned-executable-memory` if some plug-ins need it), notarize
and staple the `.pkg`, change the driver's requirement to `anchor apple generic and certificate leaf[subject.OU] = "<TEAM>"`
and drop the Open Anyway guide. **Do not add `-o runtime` before that**, or plug-ins signed by other teams stop loading.
