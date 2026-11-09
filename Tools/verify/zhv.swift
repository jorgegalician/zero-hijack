// zhv: runs Zero Hijack in an isolated verification session and drives it the way a user does.
// Sessions: the app runs from a fixture data folder (ZH_DATA_DIR); the user's own instance is quit first and relaunched after.
// Driving: elements are found in the app's accessibility tree by their exact title (what VoiceOver reads), never by
// coordinates. Every command appends to the run's evidence/actions.log. `zhv help` lists the commands.
import AppKit
import ApplicationServices
import AVFoundation
import Vision
import CoreAudio
import Foundation

// MARK: - Paths and session

let fm = FileManager.default
let home = fm.homeDirectoryForCurrentUser
// ZHV_HOME moves sessions and evidence elsewhere: inside a VM, Tools/verify/vm.sh points it at a folder shared with the host.
let root = ProcessInfo.processInfo.environment["ZHV_HOME"].map { URL(fileURLWithPath: $0) } ?? home.appendingPathComponent("Library/Caches/ZeroHijackVerify")
let sessionFile = root.appendingPathComponent("session.json")
let defaultApp = "/Applications/Zero Hijack.app"
let bundleID = "com.zerohijack.app"
let driverUID = "com.zerohijack.device"
let toolDir = URL(fileURLWithPath: CommandLine.arguments[0]).resolvingSymlinksInPath().deletingLastPathComponent()

struct Session: Codable {
    var runID: String
    var pid: Int32
    var app: String
    var fixture: String
    var outputUID: String
    var userWasRunning: Bool
    var started: String
    var runDir: URL { root.appendingPathComponent("runs/\(runID)") }
    var dataDir: URL { runDir.appendingPathComponent("data") }
    var evidenceDir: URL { runDir.appendingPathComponent("evidence") }
}

func fail(_ m: String, code: Int32 = 1) -> Never {
    FileHandle.standardError.write(("zhv: " + m + "\n").data(using: .utf8)!)
    trail("FAIL \(m)")
    exit(code)
}

func loadSession() -> Session? {
    guard let d = try? Data(contentsOf: sessionFile) else { return nil }
    return try? JSONDecoder().decode(Session.self, from: d)
}

func saveSession(_ s: Session) {
    try? fm.createDirectory(at: root, withIntermediateDirectories: true)
    let e = JSONEncoder(); e.outputFormatting = [.prettyPrinted, .sortedKeys]
    try! e.encode(s).write(to: sessionFile)
}

func alive(_ pid: Int32) -> Bool { pid > 0 && kill(pid, 0) == 0 }

func activeSession() -> Session {
    guard let s = loadSession() else { fail("no session: run `zhv start` first") }
    guard alive(s.pid) else { fail("session \(s.runID): app pid \(s.pid) is gone (crash? see `zhv log`). Run `zhv stop` to clean up.") }
    return s
}

func trail(_ line: String) {
    guard let s = loadSession() else { return }
    let f = s.evidenceDir.appendingPathComponent("actions.log")
    let stamp = ISO8601DateFormatter().string(from: Date())
    let text = "\(stamp)\t\(line)\n"
    if let h = try? FileHandle(forWritingTo: f) { h.seekToEndOfFile(); h.write(text.data(using: .utf8)!); try? h.close() }
    else { try? text.write(to: f, atomically: true, encoding: .utf8) }
}

func say(_ m: String) { print(m); trail("  -> \(m.replacingOccurrences(of: "\n", with: " | "))") }

// MARK: - Processes

func appPIDs() -> [Int32] {
    NSWorkspace.shared.runningApplications.filter { $0.bundleIdentifier == bundleID && !$0.isTerminated }.map { $0.processIdentifier }
}

func terminate(_ pid: Int32, timeout: Double = 10) -> Bool {
    guard alive(pid) else { return true }
    kill(pid, SIGTERM)   // the app quits the normal way on SIGTERM (Main.cpp installTerminationHandlers)
    let end = Date().addingTimeInterval(timeout)
    while Date() < end { if !alive(pid) { return true }; usleep(100_000) }
    return !alive(pid)
}

func run(_ path: String, _ args: [String]) -> (Int32, String) {
    let p = Process(); p.executableURL = URL(fileURLWithPath: path); p.arguments = args
    let pipe = Pipe(); p.standardOutput = pipe; p.standardError = pipe
    do { try p.run() } catch { return (127, "\(error)") }
    let out = pipe.fileHandleForReading.readDataToEndOfFile()
    p.waitUntilExit()
    return (p.terminationStatus, String(data: out, encoding: .utf8) ?? "")
}

// MARK: - Core Audio

struct Device { let id: AudioObjectID; let uid: String; let name: String; let outs: Int; let ins: Int }

func prop<T>(_ obj: AudioObjectID, _ sel: AudioObjectPropertySelector, _ scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal, _ value: inout T) -> Bool {
    var a = AudioObjectPropertyAddress(mSelector: sel, mScope: scope, mElement: kAudioObjectPropertyElementMain)
    var size = UInt32(MemoryLayout<T>.size)
    return AudioObjectGetPropertyData(obj, &a, 0, nil, &size, &value) == noErr
}

func cfString(_ obj: AudioObjectID, _ sel: AudioObjectPropertySelector) -> String {
    var s: Unmanaged<CFString>?
    return prop(obj, sel, kAudioObjectPropertyScopeGlobal, &s) ? (s?.takeRetainedValue() as String? ?? "") : ""
}

func channels(_ obj: AudioObjectID, _ scope: AudioObjectPropertyScope) -> Int {
    var a = AudioObjectPropertyAddress(mSelector: kAudioDevicePropertyStreamConfiguration, mScope: scope, mElement: kAudioObjectPropertyElementMain)
    var size: UInt32 = 0
    guard AudioObjectGetPropertyDataSize(obj, &a, 0, nil, &size) == noErr, size > 0 else { return 0 }
    let raw = UnsafeMutableRawPointer.allocate(byteCount: Int(size), alignment: 16); defer { raw.deallocate() }
    guard AudioObjectGetPropertyData(obj, &a, 0, nil, &size, raw) == noErr else { return 0 }
    let list = UnsafeMutableAudioBufferListPointer(raw.assumingMemoryBound(to: AudioBufferList.self))
    return list.reduce(0) { $0 + Int($1.mNumberChannels) }
}

func devices() -> [Device] {
    var a = AudioObjectPropertyAddress(mSelector: kAudioHardwarePropertyDevices, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain)
    var size: UInt32 = 0
    AudioObjectGetPropertyDataSize(AudioObjectID(kAudioObjectSystemObject), &a, 0, nil, &size)
    var ids = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
    AudioObjectGetPropertyData(AudioObjectID(kAudioObjectSystemObject), &a, 0, nil, &size, &ids)
    return ids.map { Device(id: $0, uid: cfString($0, kAudioDevicePropertyDeviceUID), name: cfString($0, kAudioObjectPropertyName),
                            outs: channels($0, kAudioObjectPropertyScopeOutput), ins: channels($0, kAudioObjectPropertyScopeInput)) }
}

func defaultOutputUID() -> String {
    var id = AudioObjectID(0)
    _ = prop(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, &id)
    return cfString(id, kAudioDevicePropertyDeviceUID)
}

// The output a fixture plays through: --output, else the user's own output if present, else the Mac's default (never the driver).
func pickOutput(_ wanted: String?) -> Device {
    let outs = devices().filter { $0.outs >= 2 && $0.uid != driverUID }
    if let w = wanted {
        guard let d = outs.first(where: { $0.uid == w || $0.name == w }) else { fail("no output device '\(w)'. Have: \(outs.map { "\($0.name) [\($0.uid)]" }.joined(separator: ", "))") }
        return d
    }
    let userState = home.appendingPathComponent("Library/ZeroHijack/state.json")
    if let d = try? Data(contentsOf: userState), let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] {
        for k in ["deviceUID", "fallbackUID"] { if let u = o[k] as? String, let dev = outs.first(where: { $0.uid == u }) { return dev } }
    }
    if let d = outs.first(where: { $0.uid == defaultOutputUID() }) { return d }
    guard let d = outs.first else { fail("no stereo output device") }
    return d
}

// A sine at an exact peak level (dBFS) into one device, by UID. The app's System strip measures what reaches the driver.
// head: the first `headSecs` of the tone play at `headDb` instead, so a meter that holds the peak shows whether the onset arrived.
func tone(uid: String, db: Double, hz: Double, seconds: Double, headDb: Double? = nil, headSecs: Double = 0) {
    guard let dev = devices().first(where: { $0.uid == uid }) else { fail("device \(uid) not found") }
    let engine = AVAudioEngine()
    var id = dev.id
    let err = AudioUnitSetProperty(engine.outputNode.audioUnit!, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &id, UInt32(MemoryLayout<AudioObjectID>.size))
    guard err == noErr else { fail("cannot open \(dev.name): \(err)") }
    let rate = engine.outputNode.outputFormat(forBus: 0).sampleRate
    let amp = Float(pow(10.0, db / 20.0))
    let headAmp = headDb.map { Float(pow(10.0, $0 / 20.0)) } ?? amp
    let headFrames = Int(headSecs * rate)
    var played = 0
    var phase = 0.0
    let step = 2.0 * Double.pi * hz / rate
    let fmt = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 2)!
    let src = AVAudioSourceNode(format: fmt) { _, _, frames, abl in
        let bufs = UnsafeMutableAudioBufferListPointer(abl)
        for f in 0..<Int(frames) {
            let v = (played < headFrames ? headAmp : amp) * Float(sin(phase)); played += 1; phase += step; if phase > 2 * Double.pi { phase -= 2 * Double.pi }
            for b in bufs { b.mData!.assumingMemoryBound(to: Float.self)[f] = v }
        }
        return noErr
    }
    engine.attach(src); engine.connect(src, to: engine.mainMixerNode, format: fmt)
    engine.mainMixerNode.outputVolume = 1
    do { try engine.start() } catch { fail("tone: \(error)") }
    usleep(UInt32(seconds * 1_000_000))
    engine.stop()
}

// MARK: - Accessibility

struct El {
    let ax: AXUIElement
    let role: String, title: String, desc: String, value: String
    let frame: CGRect
    let depth: Int
}

func attr(_ e: AXUIElement, _ k: String) -> CFTypeRef? { var v: CFTypeRef?; AXUIElementCopyAttributeValue(e, k as CFString, &v); return v }
func str(_ e: AXUIElement, _ k: String) -> String {
    guard let v = attr(e, k) else { return "" }
    if let s = v as? String { return s }
    if let n = v as? NSNumber { return n.stringValue }
    return ""
}
func frame(_ e: AXUIElement) -> CGRect {
    var p = CGPoint.zero, s = CGSize.zero
    if let v = attr(e, "AXPosition") { AXValueGetValue(v as! AXValue, .cgPoint, &p) }
    if let v = attr(e, "AXSize") { AXValueGetValue(v as! AXValue, .cgSize, &s) }
    return CGRect(origin: p, size: s)
}

// The app's windows and its menu-bar status item. The system menu bar (Apple menu, recent items) is skipped on purpose.
func elements(_ pid: Int32) -> [El] {
    let app = AXUIElementCreateApplication(pid)
    var out: [El] = []
    func walk(_ e: AXUIElement, _ d: Int) {
        let role = str(e, "AXRole")
        if role == "AXMenuBar" { return }
        out.append(El(ax: e, role: role, title: str(e, "AXTitle"), desc: str(e, "AXDescription"), value: str(e, "AXValue"), frame: frame(e), depth: d))
        for k in (attr(e, "AXChildren") as? [AXUIElement]) ?? [] { walk(k, d + 1) }
    }
    for k in (attr(app, "AXChildren") as? [AXUIElement]) ?? [] { walk(k, 0) }
    if let extras = attr(app, "AXExtrasMenuBar") { walk(extras as! AXUIElement, 0) }
    return out
}

struct Query {
    var title: String
    var role: String?
    var index: Int?
    func matches(_ e: El) -> Bool {
        if let r = role, e.role.lowercased() != ("ax" + r).lowercased() && e.role.lowercased() != r.lowercased() { return false }
        if title.hasPrefix("~") { return e.title.localizedCaseInsensitiveContains(String(title.dropFirst())) }
        return e.title == title
    }
}

// Finds exactly one element, retrying until the timeout: the console rebuilds its accessibility items on a 30 Hz timer.
func find(_ pid: Int32, _ q: Query, timeout: Double) -> El {
    let end = Date().addingTimeInterval(timeout)
    var last: [El] = []
    repeat {
        last = elements(pid).filter { q.matches($0) }
        if let i = q.index, i >= 1, i <= last.count { return last[i - 1] }
        if q.index == nil, last.count == 1 { return last[0] }
        usleep(100_000)
    } while Date() < end
    if last.count > 1 {
        fail("'\(q.title)' matches \(last.count) elements; add --role or --nth:\n" + last.map { "  \($0.role) \"\($0.title)\"" }.joined(separator: "\n"))
    }
    let near = elements(pid).filter { !$0.title.isEmpty }.map { $0.title }
    let hint = near.filter { $0.localizedCaseInsensitiveContains(q.title.trimmingCharacters(in: CharacterSet(charactersIn: "~")).components(separatedBy: " ").first ?? "") }
    fail("no element '\(q.title)'\(q.role.map { " with role \($0)" } ?? "") after \(timeout)s." + (hint.isEmpty ? " Run `zhv tree`." : " Similar: \(hint.prefix(12).joined(separator: " | "))"))
}

func describe(_ e: El) -> String {
    var s = "\(e.role.replacingOccurrences(of: "AX", with: "")) \"\(e.title)\""
    if !e.value.isEmpty { s += " value=\(e.value)" }
    if !e.desc.isEmpty { s += " desc=\"\(e.desc)\"" }
    return s
}

// The first number in a readout ("−40.0 dB, −43.1 LUFS" → -40.0); handles the Unicode minus the UI draws and "−∞".
func firstNumber(_ s: String) -> Double? {
    let t = s.replacingOccurrences(of: "\u{2212}", with: "-")
    if t.trimmingCharacters(in: .whitespaces).hasPrefix("-∞") { return -.infinity }
    // The app writes numbers with the Mac's decimal separator: "-50,0 dB, -53,7 LUFS" is -50.0.
    guard let r = t.range(of: #"[-+]?\d+([.,]\d+)?"#, options: .regularExpression) else { return nil }
    return Double(t[r].replacingOccurrences(of: ",", with: "."))
}

// MARK: - Mouse and keyboard (real events, for proofs that need hit-testing; most driving uses accessibility actions)

func activate(_ pid: Int32) { NSRunningApplication(processIdentifier: pid)?.activate(); usleep(300_000) }

func post(_ type: CGEventType, _ p: CGPoint, button: CGMouseButton = .left, clicks: Int64 = 1) {
    let e = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: p, mouseButton: button)
    e?.setIntegerValueField(.mouseEventClickState, value: clicks)
    e?.post(tap: .cghidEventTap)
}

func glide(to p: CGPoint) {
    let from = CGEvent(source: nil)?.location ?? p
    for i in 1...8 { let t = CGFloat(i) / 8; post(.mouseMoved, CGPoint(x: from.x + (p.x - from.x) * t, y: from.y + (p.y - from.y) * t)); usleep(8_000) }
}

func click(_ p: CGPoint, right: Bool = false, count: Int = 1) {
    glide(to: p); usleep(60_000)
    let (d, u, b): (CGEventType, CGEventType, CGMouseButton) = right ? (.rightMouseDown, .rightMouseUp, .right) : (.leftMouseDown, .leftMouseUp, .left)
    for n in 1...count { post(d, p, button: b, clicks: Int64(n)); usleep(40_000); post(u, p, button: b, clicks: Int64(n)); usleep(60_000) }
}

func drag(_ a: CGPoint, _ b: CGPoint) {
    glide(to: a); post(.leftMouseDown, a); usleep(80_000)
    for i in 1...16 { let t = CGFloat(i) / 16; post(.leftMouseDragged, CGPoint(x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t)); usleep(12_000) }
    usleep(60_000); post(.leftMouseUp, b)
}

let keyCodes: [String: CGKeyCode] = ["return": 36, "tab": 48, "space": 49, "delete": 51, "escape": 53, "left": 123, "right": 124, "down": 125, "up": 126,
    "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9, "b": 11, "q": 12, "w": 13, "e": 14, "r": 15, "y": 16, "t": 17,
    "o": 31, "u": 32, "i": 34, "p": 35, "l": 37, "j": 38, "k": 40, "n": 45, "m": 46, ",": 43, ".": 47,
    "1": 18, "2": 19, "3": 20, "4": 21, "5": 23, "6": 22, "7": 26, "8": 28, "9": 25, "0": 29]

func key(_ combo: String) {
    var parts = combo.lowercased().split(separator: "+").map(String.init)
    let k = parts.removeLast()
    guard let code = keyCodes[k] else { fail("unknown key '\(k)'") }
    var flags: CGEventFlags = []
    for m in parts {
        switch m { case "cmd": flags.insert(.maskCommand); case "shift": flags.insert(.maskShift); case "alt", "opt": flags.insert(.maskAlternate); case "ctrl": flags.insert(.maskControl)
        default: fail("unknown modifier '\(m)'") }
    }
    for down in [true, false] { let e = CGEvent(keyboardEventSource: nil, virtualKey: code, keyDown: down); e?.flags = flags; e?.post(tap: .cghidEventTap); usleep(30_000) }
}

func typeText(_ s: String) {
    for ch in s.utf16 {
        for down in [true, false] {
            let e = CGEvent(keyboardEventSource: nil, virtualKey: 0, keyDown: down); var c = ch
            e?.keyboardSetUnicodeString(stringLength: 1, unicodeString: &c); e?.post(tap: .cghidEventTap); usleep(15_000)
        }
    }
}

// MARK: - Windows and screenshots

func windowIDs(_ pid: Int32) -> [(id: Int, title: String, bounds: CGRect)] {
    let l = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] ?? []
    return l.compactMap { w in
        guard (w[kCGWindowOwnerPID as String] as? Int32) == pid, let bd = w[kCGWindowBounds as String] as? [String: CGFloat] else { return nil }
        let r = CGRect(x: bd["X"] ?? 0, y: bd["Y"] ?? 0, width: bd["Width"] ?? 0, height: bd["Height"] ?? 0)
        guard r.width > 60, r.height > 60 else { return nil }
        return (w[kCGWindowNumber as String] as? Int ?? 0, w[kCGWindowName as String] as? String ?? "", r)
    }
}


// MARK: - Text on screen (Vision OCR): for painted surfaces with no accessibility, such as JUCE popup menus

struct Seen { let text: String; let rect: CGRect }   // rect in global screen points

func captureWindow(_ id: Int, to path: String) -> Bool {
    run("/usr/sbin/screencapture", ["-x", "-o", "-l", String(id), path]).0 == 0 && fm.fileExists(atPath: path)
}

func readText(_ w: (id: Int, title: String, bounds: CGRect)) -> [Seen] {
    let tmp = NSTemporaryDirectory() + "zhv-ocr-\(w.id).png"
    defer { try? fm.removeItem(atPath: tmp) }
    guard captureWindow(w.id, to: tmp), let img = NSImage(contentsOfFile: tmp)?.cgImage(forProposedRect: nil, context: nil, hints: nil) else { return [] }
    let req = VNRecognizeTextRequest()
    req.recognitionLevel = .accurate
    req.usesLanguageCorrection = false
    try? VNImageRequestHandler(cgImage: img, options: [:]).perform([req])
    return (req.results ?? []).compactMap { o in
        guard let t = o.topCandidates(1).first?.string else { return nil }
        let b = o.boundingBox   // normalised, origin bottom-left
        return Seen(text: t, rect: CGRect(x: w.bounds.minX + b.minX * w.bounds.width, y: w.bounds.minY + (1 - b.maxY) * w.bounds.height,
                                          width: b.width * w.bounds.width, height: b.height * w.bounds.height))
    }
}

// Front-most first: a menu or dialog window sits above the main window.
func textWindows(_ pid: Int32, _ only: String?) -> [(id: Int, title: String, bounds: CGRect)] {
    let ws = windowIDs(pid)
    return only.map { t in ws.filter { $0.title == t } } ?? ws
}

// MARK: - State

func readState(_ s: Session) -> Any {
    let f = s.dataDir.appendingPathComponent("state.json")
    guard let d = try? Data(contentsOf: f), let o = try? JSONSerialization.jsonObject(with: d) else { fail("no readable state at \(f.path)") }
    return o
}

func lookup(_ o: Any, _ path: String) -> Any? {
    var cur: Any? = o
    for part in path.split(separator: ".").map(String.init) where !part.isEmpty {
        if let i = Int(part), let a = cur as? [Any] { cur = i < a.count ? a[i] : nil }
        else if let d = cur as? [String: Any] { cur = d[part] }
        else if let a = cur as? [[String: Any]], let hit = a.first(where: { ($0["name"] as? String) == part }) { cur = hit }
        else { return nil }
    }
    return cur
}

func jsonText(_ o: Any?) -> String {
    guard let o = o else { return "null" }
    if JSONSerialization.isValidJSONObject(o), let d = try? JSONSerialization.data(withJSONObject: o, options: [.prettyPrinted, .sortedKeys]) { return String(data: d, encoding: .utf8)! }
    if let d = try? JSONSerialization.data(withJSONObject: [o], options: [.fragmentsAllowed]), let s = String(data: d, encoding: .utf8) { return String(s.dropFirst().dropLast()) }
    return "\(o)"
}

// MARK: - Arguments

var args = Array(CommandLine.arguments.dropFirst())
func flag(_ n: String) -> Bool { if let i = args.firstIndex(of: n) { args.remove(at: i); return true }; return false }
func option(_ n: String) -> String? {
    guard let i = args.firstIndex(of: n), i + 1 < args.count else { return nil }
    let v = args[i + 1]; args.removeSubrange(i...(i + 1)); return v
}
let timeout = Double(option("--timeout") ?? "") ?? 5
let roleOpt = option("--role")
let nthOpt = option("--nth").flatMap { Int($0) }
let cmd = args.isEmpty ? "help" : args.removeFirst()
func query() -> Query {
    guard let t = args.first else { fail("\(cmd) needs an element title (exact, or ~substring)") }
    args.removeFirst()
    return Query(title: t, role: roleOpt, index: nthOpt)
}
if cmd != "help" && cmd != "start" && cmd != "doctor" && cmd != "devices" { trail("zhv \(cmd) \(CommandLine.arguments.dropFirst(2).joined(separator: " "))") }

// MARK: - Commands

switch cmd {
case "help":
    print("""
    zhv <command> [args]   (element titles are exact; ~text matches a substring; --role R and --nth N disambiguate)

    Session (one per Mac: there is one driver)
      doctor                          read-only health check; run first and whenever something looks off
      devices                         audio devices with UID and channels
      start [--fixture F] [--output UID|name] [--app PATH] [--takeover]
                                      quit the user's instance, start the app on a fresh copy of fixture F
                                      (Tools/verify/fixtures/F.json, default base) and wait until the console is up
      stop                            quit the session's app, relaunch the user's instance if it was running; keeps evidence
      restart                         quit and relaunch the session's app on the same data (persistence proofs)
      status                          the session: run id, pid, data and evidence folders
      show                            bring the console window back (cmd+w and the close button only hide it)

    Look
      tree [--all]                    the app's accessibility tree (titled elements; --all includes untitled)
      get <title>                     one element: role, value, description
      windows                         the app's on-screen windows
      state [path]                    the session's state.json, or one value (dots; arrays of objects by name)
      read-text [--window T]          the text Vision reads in each app window (menus are windows titled "menu")
      log [--last 2m]                 the app's unified log lines

    Act (accessibility: what VoiceOver and the keyboard do, no pointer needed)
      press <title>                   AXPress (buttons, toggles; console items run the same code as a click)
      set <title> <value>             set a slider (number) or a choice (item label)
      focus <title>
      menu <title>                    bring the app forward, open the popup menu behind that button, list its enabled items;
                                      then `press "<item>" --role menuitem`
    Act (real pointer and keyboard; activates the app, moves the cursor)
      click <title> [--right] [--double] [--at fx,fy]   click inside the element (fractions of its frame, default 0.5,0.5)
      drag <title> <dx> <dy>          press at the element's centre and drag by dx,dy points
      key <combo>                     escape, return, cmd+w, shift+tab, down …
      type <text>
      click-text <text> [--window menu]   OCR the app's windows and click that text (exact, else prefix).
                                      For painted surfaces without accessibility: JUCE popup menus, custom popovers.

    Verify (each waits up to --timeout seconds, default 5, then exits 1 with the actual state)
      expect <title> [--value V] [--checked|--unchecked] [--desc-contains S] [--db N --tol T] [--gone]
                                      --db reads the first number of the description, else the value
      expect-state <path> <json>      the persisted state.json value equals <json>
      tone [--db -50] [--hz 1000] [--secs 2] [--uid UID] [--head-db D --head-secs S]
                                  play a sine into the Zero Hijack device (or UID); its first S seconds at D dBFS
      shot <name>                     PNG of the app's front window into the evidence folder
    """)

case "devices":
    for d in devices() { print("\(d.uid)\t\(d.name)\tout \(d.outs)\tin \(d.ins)\(d.uid == defaultOutputUID() ? "\tdefault" : "")") }

case "doctor":
    var bad = 0
    func check(_ ok: Bool, _ m: String, _ fix: String = "") { print("\(ok ? "ok  " : "FAIL") \(m)\(ok || fix.isEmpty ? "" : " -> \(fix)")"); if !ok { bad += 1 } }
    check(AXIsProcessTrusted(), "Accessibility permission for this terminal", "System Settings > Privacy & Security > Accessibility")
    check(CGPreflightScreenCaptureAccess(), "Screen Recording permission (only `shot` needs it)", "System Settings > Privacy & Security > Screen Recording")
    let app = loadSession()?.app ?? defaultApp
    let exe = app + "/Contents/MacOS/Zero Hijack"
    check(fm.fileExists(atPath: exe), "app installed at \(app)", "sh Tools/install-app.sh")
    let repo = toolDir.deletingLastPathComponent().deletingLastPathComponent()
    let built = repo.appendingPathComponent("build/ZeroHijackApp_artefacts/Release/Zero Hijack.app/Contents/MacOS/Zero Hijack").path
    if let a = try? fm.attributesOfItem(atPath: exe)[.modificationDate] as? Date, let b = try? fm.attributesOfItem(atPath: built)[.modificationDate] as? Date {
        check(a >= b.addingTimeInterval(-5), "installed app is not older than the Release build (\(ISO8601DateFormatter().string(from: a)))", "sh Tools/install-app.sh")
    }
    let drv = run("/bin/launchctl", ["print", "system"]).1.contains("com.zerohijack.driver")
    check(drv, "driver service registered with launchd", "sh Tools/install-driver.sh")
    let others = appPIDs()
    if let s = loadSession() {
        check(alive(s.pid), "session \(s.runID) app pid \(s.pid) alive", "zhv stop, then zhv start")
        check(others.allSatisfy { $0 == s.pid }, "no other Zero Hijack instance besides the session's", "zhv stop")
        check(fm.fileExists(atPath: s.dataDir.appendingPathComponent("running").path), "app uses the session data folder (crash marker present)", "the app ignored ZH_DATA_DIR: rebuild and reinstall")
        check(devices().contains { $0.uid == driverUID }, "Zero Hijack device visible in Core Audio")
        print("     evidence: \(s.evidenceDir.path)")
    } else {
        print("info no session; user instance \(others.isEmpty ? "not running" : "running (pid \(others.map(String.init).joined(separator: ",")))")")
    }
    exit(bad == 0 ? 0 : 1)

case "start":
    let takeover = flag("--takeover")
    let fixture = option("--fixture") ?? "base"
    let app = option("--app") ?? defaultApp
    let output = pickOutput(option("--output"))
    if let s = loadSession() {
        if alive(s.pid) && !takeover { fail("session \(s.runID) is running (pid \(s.pid)). Another agent may own it; `zhv stop` it or pass --takeover.") }
        _ = terminate(s.pid)
        try? fm.removeItem(at: sessionFile)
    }
    let fixURL = fixture.hasSuffix(".json") ? URL(fileURLWithPath: fixture) : toolDir.appendingPathComponent("fixtures/\(fixture).json")
    guard var text = try? String(contentsOf: fixURL, encoding: .utf8) else { fail("no fixture \(fixURL.path)") }
    text = text.replacingOccurrences(of: "${OUTPUT_UID}", with: output.uid).replacingOccurrences(of: "${OUTPUT_NAME}", with: output.name)
    guard (try? JSONSerialization.jsonObject(with: text.data(using: .utf8)!)) != nil else { fail("fixture \(fixture) is not valid JSON") }

    let users = appPIDs()
    for pid in users { guard terminate(pid) else { fail("the running Zero Hijack (pid \(pid)) did not quit within 10 s") } }
    let df = DateFormatter(); df.dateFormat = "yyyyMMdd-HHmmss"
    var s = Session(runID: df.string(from: Date()) + "-" + fixture.replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: ".json", with: ""),
                    pid: 0, app: app, fixture: fixture, outputUID: output.uid, userWasRunning: !users.isEmpty,
                    started: ISO8601DateFormatter().string(from: Date()))
    try! fm.createDirectory(at: s.dataDir, withIntermediateDirectories: true)
    try! fm.createDirectory(at: s.evidenceDir, withIntermediateDirectories: true)
    try! text.write(to: s.dataDir.appendingPathComponent("state.json"), atomically: true, encoding: .utf8)
    try! text.write(to: s.evidenceDir.appendingPathComponent("fixture.json"), atomically: true, encoding: .utf8)
    saveSession(s)
    trail("zhv start --fixture \(fixture) --output \(output.uid) (user instance was \(users.isEmpty ? "not running" : "running"))")

    let (rc, out) = run("/usr/bin/open", ["-n", "-g", "-a", app, "--env", "ZH_DATA_DIR=\(s.dataDir.path)"])
    guard rc == 0 else { fail("open failed: \(out)") }
    let end = Date().addingTimeInterval(20)
    while Date() < end, s.pid == 0 { s.pid = appPIDs().first ?? 0; if s.pid == 0 { usleep(100_000) } }
    guard s.pid != 0 else { fail("the app did not start") }
    saveSession(s)
    let marker = s.dataDir.appendingPathComponent("running")
    while Date() < end, !fm.fileExists(atPath: marker.path) { usleep(100_000) }
    guard fm.fileExists(atPath: marker.path) else { fail("the app did not write its marker into \(s.dataDir.path): it ignored ZH_DATA_DIR (old build?)") }
    let readyTitle = fixture == "first-run" ? nil : "Settings"
    if let t = readyTitle { _ = find(s.pid, Query(title: t, role: "button"), timeout: max(0, end.timeIntervalSinceNow)) }
    while Date() < end, !devices().contains(where: { $0.uid == driverUID }) { usleep(100_000) }
    say("session \(s.runID) pid \(s.pid) output \(output.name)\nevidence \(s.evidenceDir.path)")

case "stop":
    guard let s = loadSession() else { print("no session"); exit(0) }
    guard terminate(s.pid) else { fail("the session's app (pid \(s.pid)) did not quit; it is still running") }
    let crash = s.dataDir.appendingPathComponent("last-crash.txt")
    if let c = try? String(contentsOf: crash, encoding: .utf8), !c.isEmpty { say("the app had crashed during the run: \(c)") }
    try? fm.copyItem(at: s.dataDir.appendingPathComponent("state.json"), to: s.evidenceDir.appendingPathComponent("state-final.json"))
    try? fm.removeItem(at: sessionFile)
    if s.userWasRunning { _ = run("/usr/bin/open", ["-g", "-a", s.app]) }
    print("stopped \(s.runID)\(s.userWasRunning ? "; relaunched the user's instance" : "")\nevidence kept at \(s.evidenceDir.path)")

case "show":
    let s = activeSession()
    _ = run("/usr/bin/open", ["-g", "-a", s.app])   // reopening the running app shows its window (Main.cpp reopen handler)
    let end = Date().addingTimeInterval(timeout)
    while Date() < end, !windowIDs(s.pid).contains(where: { $0.title == "Zero Hijack" }) { usleep(100_000) }
    guard windowIDs(s.pid).contains(where: { $0.title == "Zero Hijack" }) else { fail("the console window did not come back") }
    say("console window shown")

case "restart":
    // Quit and relaunch the session's app on the same data folder: proves what survives a relaunch.
    var s = activeSession()
    guard terminate(s.pid) else { fail("the session's app (pid \(s.pid)) did not quit") }
    let marker = s.dataDir.appendingPathComponent("running")
    try? fm.removeItem(at: marker)
    let (rc, out) = run("/usr/bin/open", ["-n", "-g", "-a", s.app, "--env", "ZH_DATA_DIR=\(s.dataDir.path)"])
    guard rc == 0 else { fail("open failed: \(out)") }
    let end = Date().addingTimeInterval(20)
    s.pid = 0
    while Date() < end, s.pid == 0 { s.pid = appPIDs().first ?? 0; if s.pid == 0 { usleep(100_000) } }
    guard s.pid != 0 else { fail("the app did not start again") }
    saveSession(s)
    while Date() < end, !fm.fileExists(atPath: marker.path) { usleep(100_000) }
    _ = find(s.pid, Query(title: "Settings", role: "button"), timeout: max(0, end.timeIntervalSinceNow))
    say("restarted: pid \(s.pid) on \(s.dataDir.path)")

case "status":
    guard let s = loadSession() else { print("no session"); exit(1) }
    print("run \(s.runID)\npid \(s.pid) \(alive(s.pid) ? "alive" : "GONE")\nfixture \(s.fixture)\noutput \(s.outputUID)\ndata \(s.dataDir.path)\nevidence \(s.evidenceDir.path)")

case "tree":
    let s = activeSession()
    let all = flag("--all")
    for e in elements(s.pid) where all || !e.title.isEmpty || e.role == "AXWindow" {
        print(String(repeating: "  ", count: e.depth) + describe(e))
    }

case "windows":
    let s = activeSession()
    for w in windowIDs(s.pid) { print("\(w.id)\t\(Int(w.bounds.minX)),\(Int(w.bounds.minY)) \(Int(w.bounds.width))x\(Int(w.bounds.height))\t\(w.title)") }

case "get":
    let s = activeSession()
    say(describe(find(s.pid, query(), timeout: timeout)))

case "press":
    let s = activeSession()
    let e = find(s.pid, query(), timeout: timeout)
    let r = AXUIElementPerformAction(e.ax, "AXPress" as CFString)
    guard r == .success else { fail("AXPress on \(describe(e)) failed: \(r.rawValue)") }
    say("pressed \(describe(e))")

case "set":
    let s = activeSession()
    let e = find(s.pid, query(), timeout: timeout)
    guard let v = args.first else { fail("set needs a value") }
    // JUCE takes the new value as text: a number for sliders, an item's label for choices.
    let r = AXUIElementSetAttributeValue(e.ax, "AXValue" as CFString, v.replacingOccurrences(of: "\u{2212}", with: "-") as CFString)
    guard r == .success else { fail("setting \(describe(e)) failed: \(r.rawValue)") }
    usleep(150_000)
    say("set \(describe(find(s.pid, Query(title: e.title, role: roleOpt, index: nthOpt), timeout: timeout)))")

case "menu":
    // JUCE closes a popup menu at once when the app is not frontmost, so the app is brought forward first. Disabled
    // items are left out of the accessibility tree (JUCE); `read-text --window menu` shows every item.
    let s = activeSession()
    let e = find(s.pid, query(), timeout: timeout)
    activate(s.pid)
    let r = AXUIElementPerformAction(e.ax, "AXPress" as CFString)
    guard r == .success else { fail("AXPress on \(describe(e)) failed: \(r.rawValue)") }
    let end = Date().addingTimeInterval(timeout)
    var items: [El] = []
    while Date() < end {
        items = elements(s.pid).filter { $0.role == "AXMenuItem" }
        if windowIDs(s.pid).contains(where: { $0.title == "menu" }) && !items.isEmpty { break }
        usleep(100_000)
    }
    guard windowIDs(s.pid).contains(where: { $0.title == "menu" }) else { fail("no menu opened from \(describe(e))") }
    say("menu from \(describe(e)): " + (items.isEmpty ? "no enabled items" : items.map { "\"\($0.title)\"" }.joined(separator: ", ")))

case "focus":
    let s = activeSession()
    let e = find(s.pid, query(), timeout: timeout)
    AXUIElementSetAttributeValue(e.ax, "AXFocused" as CFString, kCFBooleanTrue)
    say("focused \(describe(e))")

case "click", "drag":
    let s = activeSession()
    let right = flag("--right"), dbl = flag("--double")
    let at = option("--at")?.split(separator: ",").compactMap { Double($0) } ?? [0.5, 0.5]
    let e = find(s.pid, query(), timeout: timeout)
    guard e.frame.width > 0 else { fail("\(describe(e)) has no frame") }
    let p = CGPoint(x: e.frame.minX + e.frame.width * at[0], y: e.frame.minY + e.frame.height * (at.count > 1 ? at[1] : 0.5))
    activate(s.pid)
    if cmd == "click" { click(p, right: right, count: dbl ? 2 : 1); say("clicked \(describe(e)) at \(Int(p.x)),\(Int(p.y))") }
    else {
        guard args.count >= 2, let dx = Double(args[0]), let dy = Double(args[1]) else { fail("drag needs dx dy") }
        drag(p, CGPoint(x: p.x + dx, y: p.y + dy)); say("dragged \(describe(e)) by \(dx),\(dy)")
    }

case "key":
    let s = activeSession(); activate(s.pid)
    guard let k = args.first else { fail("key needs a combo") }
    key(k); say("key \(k)")

case "type":
    let s = activeSession(); activate(s.pid)
    typeText(args.joined(separator: " ")); say("typed \(args.joined(separator: " "))")

case "expect":
    let s = activeSession()
    let q = query()
    let wantValue = option("--value"), wantDesc = option("--desc-contains")
    let wantDb = option("--db").flatMap { Double($0.replacingOccurrences(of: "\u{2212}", with: "-")) }, tol = Double(option("--tol") ?? "0.1") ?? 0.1
    let checked = flag("--checked"), unchecked = flag("--unchecked"), gone = flag("--gone")
    // The console stops refreshing its meters while its window is hidden, and its accessibility items can linger with
    // the last numbers: a level read then is stale. cmd+w on the console hides it (the app keeps running).
    if wantDb != nil && !windowIDs(s.pid).contains(where: { $0.title == "Zero Hijack" }) {
        fail("the console window is hidden, so its readouts are stale; run `zhv show` first")
    }
    let end = Date().addingTimeInterval(timeout)
    var seen = "nothing"
    repeat {
        let hits = elements(s.pid).filter { q.matches($0) }
        if gone { if hits.isEmpty { say("ok: '\(q.title)' is gone"); exit(0) }; seen = describe(hits[0]) }
        else if let e = (q.index.map { $0 >= 1 && $0 <= hits.count ? hits[$0 - 1] : nil } ?? (hits.count == 1 ? hits[0] : nil)) {
            seen = describe(e)
            var ok = true
            if let v = wantValue { ok = ok && e.value == v }
            if checked { ok = ok && e.value == "1" }
            if unchecked { ok = ok && e.value == "0" }
            if let d = wantDesc { ok = ok && e.desc.contains(d) }
            if let want = wantDb { let n = firstNumber(e.desc.isEmpty ? e.value : e.desc); ok = ok && n != nil && abs(n! - want) <= tol }
            if ok, wantDb != nil {   // a peak hold only rises: accept a level once it has held still for 300 ms
                usleep(300_000)
                let again = elements(s.pid).filter { q.matches($0) }
                if again.count == hits.count, let e2 = (q.index.map { again[$0 - 1] } ?? again.first), describe(e2) != seen { seen = describe(e2); continue }
            }
            if ok { say("ok: \(seen)"); exit(0) }
        } else if hits.count > 1 { seen = "\(hits.count) matches" }
        usleep(100_000)
    } while Date() < end
    fail("expect failed for '\(q.title)' after \(timeout)s; saw \(seen)")

case "expect-state":
    let s = activeSession()
    guard args.count >= 2 else { fail("expect-state needs <path> <json>") }
    guard let want = try? JSONSerialization.jsonObject(with: args[1].data(using: .utf8)!, options: [.fragmentsAllowed]) else { fail("not JSON: \(args[1])") }
    let end = Date().addingTimeInterval(timeout)
    var got: Any? = nil
    repeat {   // the app saves state.json on its 250 ms tick after a change
        got = lookup(readState(s), args[0])
        if let g = got, jsonText(g) == jsonText(want) { say("ok: \(args[0]) = \(jsonText(g))"); exit(0) }
        usleep(150_000)
    } while Date() < end
    fail("state \(args[0]) = \(jsonText(got)), wanted \(jsonText(want))")

case "state":
    let s = activeSession()
    print(jsonText(args.first.map { lookup(readState(s), $0) } ?? readState(s)))

case "log":
    let last = option("--last") ?? "2m"
    print(run("/usr/bin/log", ["show", "--last", last, "--style", "compact", "--predicate", "subsystem BEGINSWITH \"com.zerohijack\" OR process == \"Zero Hijack\""]).1)

case "tone":
    let s = activeSession()
    let db = Double((option("--db") ?? "-50").replacingOccurrences(of: "\u{2212}", with: "-")) ?? -50
    guard db <= -20 || flag("--loud") else { fail("tones above -20 dBFS reach the user's speakers; pass --loud if that is really intended") }
    let hz = Double(option("--hz") ?? "1000") ?? 1000, secs = Double(option("--secs") ?? "2") ?? 2
    let uid = option("--uid") ?? driverUID
    _ = s
    say("tone \(db) dBFS \(hz) Hz \(secs) s into \(uid)")
    let headDb = option("--head-db").flatMap { Double($0.replacingOccurrences(of: "\u{2212}", with: "-")) }
    guard (headDb ?? -50) <= -20 || flag("--loud") else { fail("tones above -20 dBFS reach the user's speakers; pass --loud if that is really intended") }
    let headSecs = Double(option("--head-secs") ?? "0.05") ?? 0.05
    if let h = headDb { say("head \(h) dBFS for the first \(headSecs) s") }
    tone(uid: uid, db: db, hz: hz, seconds: secs, headDb: headDb, headSecs: headSecs)

case "shot":
    let s = activeSession()
    let name = (args.first ?? "shot").replacingOccurrences(of: ".png", with: "")
    guard let w = windowIDs(s.pid).max(by: { $0.bounds.width * $0.bounds.height < $1.bounds.width * $1.bounds.height }) else { fail("no on-screen window") }
    let out = s.evidenceDir.appendingPathComponent("\(name).png")
    let (rc, msg) = run("/usr/sbin/screencapture", ["-x", "-o", "-l", String(w.id), out.path])
    guard rc == 0, fm.fileExists(atPath: out.path) else { fail("screencapture failed: \(msg)") }
    say("shot \(out.path)")

case "read-text":
    let s = activeSession()
    let only = option("--window")
    for w in textWindows(s.pid, only) {
        print("[\(w.title) \(Int(w.bounds.width))x\(Int(w.bounds.height))]")
        for t in readText(w) { print("  \(t.text)") }
    }

case "click-text":
    let s = activeSession()
    let only = option("--window")
    guard let want = args.first else { fail("click-text needs the text to click") }
    let end = Date().addingTimeInterval(timeout)
    var hit: Seen? = nil, all: [String] = []
    repeat {
        all = []
        for w in textWindows(s.pid, only) {
            let seen = readText(w); all += seen.map { $0.text }
            // Exact; then without a leading tick mark (OCR reads ✓ as "v"); then a prefix ("Save as new" for "Save as new chain…").
            let untick = { (t: String) -> String in t.range(of: #"^[v✓√]\s+"#, options: .regularExpression).map { String(t[$0.upperBound...]) } ?? t }
            if let h = seen.first(where: { $0.text == want }) ?? seen.first(where: { untick($0.text) == want }) ?? seen.first(where: { untick($0.text).hasPrefix(want) }) { hit = h; break }
        }
        if hit == nil { usleep(150_000) }
    } while hit == nil && Date() < end
    guard let h = hit else { fail("no text '\(want)' on screen; read: \(all.joined(separator: " | "))") }
    activate(s.pid)
    click(CGPoint(x: h.rect.midX, y: h.rect.midY))
    say("clicked text \"\(h.text)\" at \(Int(h.rect.midX)),\(Int(h.rect.midY))")

default:
    fail("unknown command '\(cmd)'; see `zhv help`")
}
