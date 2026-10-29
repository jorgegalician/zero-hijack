// ui-drive: drives the installed Zero Hijack app with real mouse/keyboard events and captures its windows.
// Needs Accessibility + Screen Recording for the host process. Coordinates are in points, relative to the
// target window's top-left unless --abs is given. Usage: see `ui-drive help`.
import ApplicationServices
import AppKit
import CoreGraphics
import Foundation

let appName = "Zero Hijack"

struct Win { let id: Int; let name: String; let b: CGRect; let layer: Int; let onscreen: Bool }

func windows() -> [Win] {
    let l = CGWindowListCopyWindowInfo([.optionAll], kCGNullWindowID) as? [[String: Any]] ?? []
    return l.compactMap { w in
        guard (w[kCGWindowOwnerName as String] as? String) == appName,
              let bd = w[kCGWindowBounds as String] as? [String: CGFloat] else { return nil }
        let r = CGRect(x: bd["X"] ?? 0, y: bd["Y"] ?? 0, width: bd["Width"] ?? 0, height: bd["Height"] ?? 0)
        guard r.width > 60, r.height > 60 else { return nil }
        return Win(id: w[kCGWindowNumber as String] as? Int ?? 0, name: w[kCGWindowName as String] as? String ?? "",
                   b: r, layer: w[kCGWindowLayer as String] as? Int ?? 0, onscreen: (w[kCGWindowIsOnscreen as String] as? Bool) ?? false)
    }
}

func target() -> Win? { windows().filter { $0.onscreen }.max { $0.b.width * $0.b.height < $1.b.width * $1.b.height } }

func activate() {
    NSWorkspace.shared.runningApplications.first { $0.localizedName == appName }?.activate()
    usleep(250_000)
}

func post(_ type: CGEventType, _ p: CGPoint, button: CGMouseButton = .left, clicks: Int64 = 1) {
    let e = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: p, mouseButton: button)
    e?.setIntegerValueField(.mouseEventClickState, value: clicks)
    e?.post(tap: .cghidEventTap)
}

func glide(to p: CGPoint) {
    let from = CGEvent(source: nil)?.location ?? p
    for i in 1...8 {
        let t = CGFloat(i) / 8
        post(.mouseMoved, CGPoint(x: from.x + (p.x - from.x) * t, y: from.y + (p.y - from.y) * t))
        usleep(8_000)
    }
}

func click(_ p: CGPoint, right: Bool = false, count: Int = 1) {
    glide(to: p); usleep(60_000)
    let (d, u, b): (CGEventType, CGEventType, CGMouseButton) = right ? (.rightMouseDown, .rightMouseUp, .right) : (.leftMouseDown, .leftMouseUp, .left)
    for n in 1...count { post(d, p, button: b, clicks: Int64(n)); usleep(40_000); post(u, p, button: b, clicks: Int64(n)); usleep(60_000) }
}

let keyCodes: [String: CGKeyCode] = ["return": 36, "tab": 48, "space": 49, "delete": 51, "escape": 53, "left": 123, "right": 124, "down": 125, "up": 126]

func key(_ name: String) {
    var flags: CGEventFlags = []
    var parts = name.lowercased().split(separator: "+").map(String.init)
    let k = parts.removeLast()
    for m in parts { switch m { case "cmd": flags.insert(.maskCommand); case "shift": flags.insert(.maskShift); case "alt", "opt": flags.insert(.maskAlternate); case "ctrl": flags.insert(.maskControl); default: break } }
    let code = keyCodes[k] ?? CGKeyCode(["a":0,"s":1,"d":2,"f":3,"h":4,"g":5,"z":6,"x":7,"c":8,"v":9,"b":11,"q":12,"w":13,"e":14,"r":15,"y":16,"t":17,",":43,"1":18,"2":19,"3":20,"4":21,"5":23,"6":22,"7":26,"8":28,"9":25,"0":29][k] ?? 0)
    for down in [true, false] { let e = CGEvent(keyboardEventSource: nil, virtualKey: code, keyDown: down); e?.flags = flags; e?.post(tap: .cghidEventTap); usleep(30_000) }
}

func type(_ s: String) {
    for ch in s.utf16 {
        for down in [true, false] { let e = CGEvent(keyboardEventSource: nil, virtualKey: 0, keyDown: down); var c = ch; e?.keyboardSetUnicodeString(stringLength: 1, unicodeString: &c); e?.post(tap: .cghidEventTap); usleep(15_000) }
    }
}

func shot(_ path: String, win: Win?) {
    guard let w = win else { fail("no window") }
    let p = Process(); p.launchPath = "/usr/sbin/screencapture"; p.arguments = ["-x", "-o", "-l", String(w.id), path]
    try? p.run(); p.waitUntilExit()
}

func fail(_ m: String) -> Never { FileHandle.standardError.write((m + "\n").data(using: .utf8)!); exit(1) }

var args = Array(CommandLine.arguments.dropFirst())
let abs = args.contains("--abs"); args.removeAll { $0 == "--abs" }
var winIndex = 0
if let i = args.firstIndex(of: "--win"), i + 1 < args.count { winIndex = Int(args[i + 1]) ?? 0; args.removeSubrange(i...(i + 1)) }
guard let cmd = args.first else { fail("usage: ui-drive help") }
let rest = Array(args.dropFirst())

func win() -> Win? { let all = windows().filter { $0.onscreen }.sorted { $0.id < $1.id }; return winIndex > 0 && winIndex <= all.count ? all[winIndex - 1] : target() }
func pt(_ a: [String]) -> CGPoint {
    guard a.count >= 2, let x = Double(a[0]), let y = Double(a[1]) else { fail("need x y") }
    if abs { return CGPoint(x: x, y: y) }
    guard let w = win() else { fail("no window") }
    return CGPoint(x: w.b.minX + x, y: w.b.minY + y)
}

switch cmd {
case "help":
    print("""
    ui-drive [--abs] [--win N] <command>
      windows                       list the app's windows (id, bounds, onscreen)
      shot <out.png>                capture the window (works when covered)
      activate                      bring the app to the front
      move|click|rclick|dclick x y  mouse (window-relative points)
      drag x1 y1 x2 y2              press, drag, release
      scroll x y dy                 scroll wheel at a point (dy lines, negative = down)
      key <combo>                   e.g. escape, cmd+w, shift+tab, down
      type <text>
      sleep <ms>
    """)
case "windows":
    for w in windows() { print("\(w.id)\t\(w.onscreen ? "on" : "off")\tlayer \(w.layer)\t\(Int(w.b.minX)),\(Int(w.b.minY)) \(Int(w.b.width))x\(Int(w.b.height))\t\(w.name)") }
case "shot": shot(rest.first ?? "/tmp/zh.png", win: win())
case "activate": activate()
case "move": activate(); glide(to: pt(rest))
case "click": activate(); click(pt(rest))
case "rclick": activate(); click(pt(rest), right: true)
case "dclick": activate(); click(pt(rest), count: 2)
case "drag":
    guard rest.count >= 4 else { fail("need x1 y1 x2 y2") }
    let a = pt(Array(rest[0..<2])), b = pt(Array(rest[2..<4]))
    glide(to: a); post(.leftMouseDown, a); usleep(80_000)
    for i in 1...12 { let t = CGFloat(i) / 12; post(.leftMouseDragged, CGPoint(x: a.x + (b.x - a.x) * t, y: a.y + (b.y - a.y) * t)); usleep(12_000) }
    post(.leftMouseUp, b)
case "scroll":
    guard rest.count >= 3, let dy = Int32(rest[2]) else { fail("need x y dy") }
    glide(to: pt(rest)); CGEvent(scrollWheelEvent2Source: nil, units: .line, wheelCount: 1, wheel1: dy, wheel2: 0, wheel3: 0)?.post(tap: .cghidEventTap)
case "key": key(rest.joined(separator: "+"))
case "type": type(rest.joined(separator: " "))
case "sleep": usleep(UInt32((Int(rest.first ?? "300") ?? 300) * 1000))
default: fail("unknown command \(cmd)")
}
