// SPDX-License-Identifier: MPL-2.0
// Renders the FaifoCode icon from its drawing, the FaifoText icon and lockup from its 1024 px mark
// and Porto Faifo Sans Bold, and pictures of the drawn FaifoCode logo.
//
//   swift render-brand.swift mark <lite|pro> <mark.png> <PortoFaifoSans-Bold.ttf> <side> <out.png>
//   swift render-brand.swift icon lite <mark.png> <PortoFaifoSans-Bold.ttf> <side> <out.png>
//   swift render-brand.swift icon pro <icon.svg> <PortoFaifoSans-Bold.ttf> <side> <out.png>
//   swift render-brand.swift lockup lite <mark.png> <PortoFaifoSans-Bold.ttf> <size> <light|dark> <out.png>
//   swift render-brand.swift logo pro <logo.svg> <PortoFaifoSans-Bold.ttf> <height> <out.png>
//
// The lockup's geometry is the one of core/src/ui/BrandLockup: the mark is 1.45× the
// wordmark pixel size, the gap is 0.12× the mark, "Text" uses the accent-text blue
// (#1238DB light, #9EB5FF dark). An icon is a tile inside the
// macOS icon grid (824 px on a 1024 px canvas). FaifoCode's drawing fills its tile; FaifoText's
// mark stands on a white one. No app icon carries "Pro" (Jay, 2026-11-12).
import AppKit
import CoreText

let args = CommandLine.arguments
func fail(_ message: String) -> Never {
    FileHandle.standardError.write((message + "\n").data(using: .utf8)!)
    exit(2)
}
guard args.count >= 7 else { fail("usage: see the header of render-brand.swift") }
let kind = args[1], edition = args[2]
guard edition == "lite" || edition == "pro" else { fail("edition must be lite or pro") }
guard let mark = NSImage(contentsOfFile: args[3]) else { fail("cannot read the mark") }
let fontURL = URL(fileURLWithPath: args[4])
var registerError: Unmanaged<CFError>?
// A failure here is normally "already registered"; wordmarkBold() below fails on a real miss.
_ = CTFontManagerRegisterFontsForURL(fontURL as CFURL, .process, &registerError)
func wordmarkBold(_ size: CGFloat) -> NSFont {
    guard let font = NSFont(name: "PortoFaifoSans-Bold", size: size) else {
        fail("PortoFaifoSans-Bold not found")
    }
    return font
}
func rgb(_ hex: UInt32) -> NSColor {
    NSColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255,
            blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
}

func bitmap(_ width: Int, _ height: Int, _ draw: (CGContext) -> Void) -> NSBitmapImageRep {
    let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: width, pixelsHigh: height,
                               bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true,
                               isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0,
                               bitsPerPixel: 0)!
    NSGraphicsContext.saveGraphicsState()
    let cg = NSGraphicsContext(bitmapImageRep: rep)!.cgContext
    // Flip to a top-left origin so the numbers read like the QML; a flipped NSGraphicsContext
    // keeps text and images upright.
    cg.translateBy(x: 0, y: CGFloat(height))
    cg.scaleBy(x: 1, y: -1)
    let context = NSGraphicsContext(cgContext: cg, flipped: true)
    context.imageInterpolation = .high
    NSGraphicsContext.current = context
    draw(cg)
    NSGraphicsContext.restoreGraphicsState()
    return rep
}

func drawMark(in rect: CGRect) {
    let scale = min(rect.width / mark.size.width, rect.height / mark.size.height)
    let width = mark.size.width * scale
    let height = mark.size.height * scale
    let fitted = CGRect(x: rect.midX - width / 2, y: rect.midY - height / 2,
                        width: width, height: height)
    mark.draw(in: fitted, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true,
              hints: [.interpolation: NSImageInterpolation.high])
}

func attributed(_ text: String, _ font: NSFont, _ color: NSColor, kern: CGFloat = 0) -> NSAttributedString {
    NSAttributedString(string: text, attributes: [.font: font, .foregroundColor: color, .kern: kern])
}

func write(_ rep: NSBitmapImageRep, _ path: String) {
    do {
        try rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: path))
    } catch { fail("cannot write \(path): \(error)") }
}

switch kind {
case "mark":
    guard let side = Int(args[5]), side > 0 else { fail("side must be a positive integer") }
    write(bitmap(side, side) { _ in
        drawMark(in: CGRect(x: 0, y: 0, width: side, height: side))
    }, args[6])
case "icon":
    guard let side = Int(args[5]), side > 0 else { fail("side must be a positive integer") }
    let scale = CGFloat(side) / 1024
    write(bitmap(side, side) { cg in
        cg.scaleBy(x: scale, y: scale)
        // macOS icon grid: an 824 px tile with a 185 px corner radius, centred on 1024 px,
        // with the system's soft drop shadow below it.
        let tile = CGRect(x: 100, y: 100, width: 824, height: 824)
        let tilePath = NSBezierPath(roundedRect: tile, xRadius: 185, yRadius: 185)
        NSGraphicsContext.saveGraphicsState()
        let shadow = NSShadow()
        shadow.shadowColor = NSColor(white: 0, alpha: 0.28)
        shadow.shadowBlurRadius = 20
        // Shadow offsets ignore the flipped CTM: a negative height falls below the tile.
        shadow.shadowOffset = NSSize(width: 0, height: -10)
        shadow.set()
        (edition == "pro" ? rgb(0x020C57) : rgb(0xFFFFFF)).setFill()
        tilePath.fill()
        NSGraphicsContext.restoreGraphicsState()
        if edition == "pro" {
            // The drawing is a full square, ground included; the tile gives it its corners.
            tilePath.addClip()
            drawMark(in: tile)
            return
        }
        rgb(0xD9D9E0).setStroke()
        tilePath.lineWidth = 4
        tilePath.stroke()
        // The mark stands 4/60 of the tile inside it.
        let inset = tile.width * 4 / 60
        drawMark(in: tile.insetBy(dx: inset, dy: inset))
    }, args[6])
case "logo":
    guard let height = Int(args[5]), height > 0 else { fail("height must be a positive integer") }
    let width = Int(ceil(CGFloat(height) * mark.size.width / mark.size.height))
    // NSImage keeps the SVG as vectors, so this draws the curves at the final size.
    write(bitmap(width, height) { _ in
        drawMark(in: CGRect(x: 0, y: 0, width: width, height: height))
    }, args[6])
case "lockup":
    guard edition == "lite" else { fail("the FaifoCode logo is a drawing: use the logo kind") }
    guard args.count >= 8, let size = Double(args[5]).map({ CGFloat($0) }), size > 0 else {
        fail("lockup needs <size> <light|dark> <out.png>")
    }
    let dark = args[6] == "dark"
    let text = dark ? rgb(0xF5F7FF) : rgb(0x202024)
    let brand = dark ? rgb(0x9EB5FF) : rgb(0x1238DB)
    let font = wordmarkBold(size)
    let kern = -size * 0.015
    let word = NSMutableAttributedString(attributedString: attributed("Faifo", font, text, kern: kern))
    word.append(attributed("Text", font, brand, kern: kern))
    let wordSize = word.size()
    let markSide = size * 1.45
    let wordX = markSide * 1.12
    let width = wordX + wordSize.width
    let height = max(markSide, wordSize.height)
    let pad = ceil(size * 0.1)
    write(bitmap(Int(ceil(width + 2 * pad)), Int(ceil(height + 2 * pad))) { cg in
        cg.translateBy(x: pad, y: pad)
        drawMark(in: CGRect(x: 0, y: (height - markSide) / 2, width: markSide, height: markSide))
        let wordY = (height - wordSize.height) / 2
        word.draw(at: CGPoint(x: wordX, y: wordY))
    }, args[7])
default:
    fail("unknown kind \(kind)")
}
