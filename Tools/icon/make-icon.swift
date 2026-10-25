// Renders the app icon (the pulse of the About page) as a 1024 px PNG: swift Tools/icon/make-icon.swift <out.png>
import AppKit

let size: CGFloat = 1024
let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "icon.png"
let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(size), pixelsHigh: Int(size), bitsPerSample: 8,
                           samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
func c(_ hex: UInt32, _ a: CGFloat = 1) -> NSColor {
    NSColor(srgbRed: CGFloat((hex >> 16) & 0xff) / 255, green: CGFloat((hex >> 8) & 0xff) / 255, blue: CGFloat(hex & 0xff) / 255, alpha: a)
}

// macOS icon grid: an 824 px squircle-ish rounded square centred, with a soft drop shadow.
let body = NSRect(x: 100, y: 100, width: 824, height: 824)
let shape = NSBezierPath(roundedRect: body, xRadius: 185, yRadius: 185)
NSGraphicsContext.saveGraphicsState()
let shadow = NSShadow()
shadow.shadowColor = c(0x000000, 0.45)
shadow.shadowOffset = NSSize(width: 0, height: -12)
shadow.shadowBlurRadius = 28
shadow.set()
c(0x15181c).setFill()
shape.fill()
NSGraphicsContext.restoreGraphicsState()
NSGradient(starting: c(0x1c2026), ending: c(0x0e1013))!.draw(in: shape, angle: -90)
c(0x2e333b).setStroke()
shape.lineWidth = 6
shape.stroke()

// The pulse: "M3 12h3l3-7 4 14 3-7h5" on a 24 grid, flipped for AppKit's upward y.
let scale: CGFloat = 26, ox = 512 - 12 * scale, oy = 512 + 12 * scale
func p(_ x: CGFloat, _ y: CGFloat) -> NSPoint { NSPoint(x: ox + x * scale, y: oy - y * scale) }
let pulse = NSBezierPath()
pulse.move(to: p(3, 12)); pulse.line(to: p(6, 12)); pulse.line(to: p(9, 5)); pulse.line(to: p(13, 19))
pulse.line(to: p(16, 12)); pulse.line(to: p(21, 12))
pulse.lineWidth = 2.2 * scale
pulse.lineCapStyle = .round
pulse.lineJoinStyle = .round
NSGraphicsContext.saveGraphicsState()
let glow = NSShadow()
glow.shadowColor = c(0x3fd68a, 0.35)
glow.shadowBlurRadius = 40
glow.set()
c(0x3fd68a).setStroke()
pulse.stroke()
NSGraphicsContext.restoreGraphicsState()

NSGraphicsContext.restoreGraphicsState()
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: out))
