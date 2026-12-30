#!/usr/bin/env swift
// Generates Dracua.icns at build time using only native CoreGraphics, ImageIO, and /usr/bin/iconutil.
// Locked palette: obsidian (#0A0A0C, #171418), blood crimson (#D40828), and warm ivory (#F4E9D4).
// Usage: swift apps/Dracua/Scripts/make-icon.swift <output.icns> [work-dir]

import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

struct Palette {
    static let colorSpace = CGColorSpace(name: CGColorSpace.sRGB)!
    // #0A0A0C
    static let obsidianDeep = CGColor(colorSpace: colorSpace, components: [10.0 / 255.0, 10.0 / 255.0, 12.0 / 255.0, 1.0])!
    // #171418
    static let obsidianLift = CGColor(colorSpace: colorSpace, components: [23.0 / 255.0, 20.0 / 255.0, 24.0 / 255.0, 1.0])!
    // #D40828
    static let crimson = CGColor(colorSpace: colorSpace, components: [212.0 / 255.0, 8.0 / 255.0, 40.0 / 255.0, 1.0])!
    // #F4E9D4
    static let ivory = CGColor(colorSpace: colorSpace, components: [244.0 / 255.0, 233.0 / 255.0, 212.0 / 255.0, 1.0])!

    static func crimsonAlpha(_ alpha: CGFloat) -> CGColor {
        CGColor(colorSpace: colorSpace, components: [212.0 / 255.0, 8.0 / 255.0, 40.0 / 255.0, alpha])!
    }

    static func ivoryAlpha(_ alpha: CGFloat) -> CGColor {
        CGColor(colorSpace: colorSpace, components: [244.0 / 255.0, 233.0 / 255.0, 212.0 / 255.0, alpha])!
    }

    static func obsidianAlpha(_ alpha: CGFloat) -> CGColor {
        CGColor(colorSpace: colorSpace, components: [10.0 / 255.0, 10.0 / 255.0, 12.0 / 255.0, alpha])!
    }
}

func makeSquirclePath(rect: CGRect, radius: CGFloat) -> CGPath {
    // Smooth continuous-curvature rounded rectangle matching macOS app icon proportions.
    let path = CGMutablePath()
    let minX = rect.minX
    let maxX = rect.maxX
    let minY = rect.minY
    let maxY = rect.maxY
    let r = min(radius, min(rect.width, rect.height) * 0.45)
    let k = r * 0.55228475

    path.move(to: CGPoint(x: minX + r, y: minY))
    path.addLine(to: CGPoint(x: maxX - r, y: minY))
    path.addCurve(
        to: CGPoint(x: maxX, y: minY + r),
        control1: CGPoint(x: maxX - r + k, y: minY),
        control2: CGPoint(x: maxX, y: minY + r - k)
    )
    path.addLine(to: CGPoint(x: maxX, y: maxY - r))
    path.addCurve(
        to: CGPoint(x: maxX - r, y: maxY),
        control1: CGPoint(x: maxX, y: maxY - r + k),
        control2: CGPoint(x: maxX - r + k, y: maxY)
    )
    path.addLine(to: CGPoint(x: minX + r, y: maxY))
    path.addCurve(
        to: CGPoint(x: minX, y: maxY - r),
        control1: CGPoint(x: minX + r - k, y: maxY),
        control2: CGPoint(x: minX, y: maxY - r + k)
    )
    path.addLine(to: CGPoint(x: minX, y: minY + r))
    path.addCurve(
        to: CGPoint(x: minX + r, y: minY),
        control1: CGPoint(x: minX, y: minY + r - k),
        control2: CGPoint(x: minX + r - k, y: minY)
    )
    path.closeSubpath()
    return path
}

func renderIcon(pixels: Int, to url: URL) throws {
    let size = CGFloat(pixels)
    guard let ctx = CGContext(
        data: nil,
        width: pixels,
        height: pixels,
        bitsPerComponent: 8,
        bytesPerRow: 0,
        space: Palette.colorSpace,
        bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
    ) else {
        throw NSError(domain: "DracuaIcon", code: 1, userInfo: [NSLocalizedDescriptionKey: "failed to create CGContext"])
    }

    ctx.interpolationQuality = .high
    ctx.setAllowsAntialiasing(true)
    ctx.setShouldAntialias(true)
    ctx.clear(CGRect(x: 0, y: 0, width: size, height: size))

    // Work in a normalized 1024x1024 coordinate grid (CoreGraphics origin is bottom-left).
    let scale = size / 1024.0
    ctx.scaleBy(x: scale, y: scale)

    // macOS standard icon plate inset (~100 px margin on 1024 canvas).
    let plateRect = CGRect(x: 96, y: 96, width: 832, height: 832)
    let platePath = makeSquirclePath(rect: plateRect, radius: 192)

    // 1. Obsidian gradient background clipped to the squircle.
    ctx.saveGState()
    ctx.addPath(platePath)
    ctx.clip()

    if let bgGradient = CGGradient(
        colorsSpace: Palette.colorSpace,
        colors: [Palette.obsidianDeep, Palette.obsidianLift, Palette.obsidianDeep] as CFArray,
        locations: [0.0, 0.58, 1.0]
    ) {
        ctx.drawLinearGradient(
            bgGradient,
            start: CGPoint(x: 512, y: 96),
            end: CGPoint(x: 512, y: 928),
            options: []
        )
    }

    // Subtle crimson aura behind the crescent badge.
    if let aura = CGGradient(
        colorsSpace: Palette.colorSpace,
        colors: [Palette.crimsonAlpha(0.28), Palette.crimsonAlpha(0.08), Palette.obsidianAlpha(0.0)] as CFArray,
        locations: [0.0, 0.52, 1.0]
    ) {
        ctx.drawRadialGradient(
            aura,
            startCenter: CGPoint(x: 512, y: 500),
            startRadius: 0,
            endCenter: CGPoint(x: 512, y: 500),
            endRadius: 430,
            options: []
        )
    }

    // 2. Geometric crimson crescent moon framing the lower-to-upper arc.
    // Built as an outer circle clipped against an offset upper-inner disk using an auxiliary layer.
    ctx.saveGState()
    ctx.beginTransparencyLayer(auxiliaryInfo: nil)
    ctx.setFillColor(Palette.crimson)
    ctx.addEllipse(in: CGRect(x: 232, y: 224, width: 560, height: 560))
    ctx.fillPath()

    ctx.setBlendMode(.clear)
    ctx.addEllipse(in: CGRect(x: 288, y: 344, width: 448, height: 448))
    ctx.fillPath()
    ctx.endTransparencyLayer()
    ctx.restoreGState()

    // 3. Architectural twin-fang badge centered above the crescent cradle.
    // Left fang and right fang descend symmetrically in warm ivory with crimson inner bevels.
    let leftFang = CGMutablePath()
    leftFang.move(to: CGPoint(x: 346, y: 696))
    leftFang.addLine(to: CGPoint(x: 472, y: 696))
    leftFang.addLine(to: CGPoint(x: 416, y: 404))
    leftFang.closeSubpath()

    let rightFang = CGMutablePath()
    rightFang.move(to: CGPoint(x: 552, y: 696))
    rightFang.addLine(to: CGPoint(x: 678, y: 696))
    rightFang.addLine(to: CGPoint(x: 608, y: 404))
    rightFang.closeSubpath()

    // Top bridge bar linking the twin fangs into one geometric monogram crown.
    let bridge = CGMutablePath()
    bridge.move(to: CGPoint(x: 346, y: 696))
    bridge.addLine(to: CGPoint(x: 678, y: 696))
    bridge.addLine(to: CGPoint(x: 644, y: 646))
    bridge.addLine(to: CGPoint(x: 512, y: 586))
    bridge.addLine(to: CGPoint(x: 380, y: 646))
    bridge.closeSubpath()

    ctx.setFillColor(Palette.ivory)
    ctx.addPath(leftFang)
    ctx.fillPath()
    ctx.addPath(rightFang)
    ctx.fillPath()

    ctx.setFillColor(Palette.crimson)
    ctx.addPath(bridge)
    ctx.fillPath()

    // Crisp warm-ivory crown highlight along the top edge of the bridge.
    let crownEdge = CGMutablePath()
    crownEdge.move(to: CGPoint(x: 356, y: 696))
    crownEdge.addLine(to: CGPoint(x: 668, y: 696))
    ctx.setStrokeColor(Palette.ivory)
    ctx.setLineWidth(14)
    ctx.setLineCap(.butt)
    ctx.addPath(crownEdge)
    ctx.strokePath()

    // Registration diamond nested cleanly inside the bottom band of the crimson crescent (y = 224..344, midpoint y = 284).
    let diamond = CGMutablePath()
    diamond.move(to: CGPoint(x: 512, y: 318))
    diamond.addLine(to: CGPoint(x: 544, y: 284))
    diamond.addLine(to: CGPoint(x: 512, y: 250))
    diamond.addLine(to: CGPoint(x: 480, y: 284))
    diamond.closeSubpath()
    ctx.setFillColor(Palette.ivory)
    ctx.addPath(diamond)
    ctx.fillPath()

    ctx.restoreGState()

    // 4. Crisp outer crimson edge and subtle warm-ivory inner hairline around the squircle.
    ctx.saveGState()
    ctx.addPath(platePath)
    ctx.setStrokeColor(Palette.crimsonAlpha(0.58))
    ctx.setLineWidth(12)
    ctx.strokePath()

    let innerRect = plateRect.insetBy(dx: 10, dy: 10)
    let innerPath = makeSquirclePath(rect: innerRect, radius: 182)
    ctx.addPath(innerPath)
    ctx.setStrokeColor(Palette.ivoryAlpha(0.18))
    ctx.setLineWidth(4)
    ctx.strokePath()
    ctx.restoreGState()

    guard let image = ctx.makeImage() else {
        throw NSError(domain: "DracuaIcon", code: 2, userInfo: [NSLocalizedDescriptionKey: "failed to render CGImage"])
    }

    guard let dest = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil) else {
        throw NSError(domain: "DracuaIcon", code: 3, userInfo: [NSLocalizedDescriptionKey: "failed to open PNG destination"])
    }
    CGImageDestinationAddImage(dest, image, nil)
    guard CGImageDestinationFinalize(dest) else {
        throw NSError(domain: "DracuaIcon", code: 4, userInfo: [NSLocalizedDescriptionKey: "failed to write PNG"])
    }
}

func main() throws {
    let args = CommandLine.arguments
    guard args.count >= 2 && args.count <= 3 else {
        FileHandle.standardError.write(Data("usage: make-icon.swift <output.icns> [work-dir]\n".utf8))
        exit(2)
    }

    let outputURL = URL(fileURLWithPath: args[1]).standardizedFileURL
    let fm = FileManager.default
    let workRoot: URL
    let ownsWorkRoot: Bool

    if args.count == 3 {
        workRoot = URL(fileURLWithPath: args[2]).standardizedFileURL
        try fm.createDirectory(at: workRoot, withIntermediateDirectories: true)
        ownsWorkRoot = false
    } else {
        workRoot = fm.temporaryDirectory.appendingPathComponent("dracua-icon-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: workRoot, withIntermediateDirectories: true)
        ownsWorkRoot = true
    }

    let iconsetURL = workRoot.appendingPathComponent("Dracua.iconset", isDirectory: true)
    defer {
        try? fm.removeItem(at: iconsetURL)
        if ownsWorkRoot { try? fm.removeItem(at: workRoot) }
    }

    if fm.fileExists(atPath: iconsetURL.path) {
        try fm.removeItem(at: iconsetURL)
    }
    try fm.createDirectory(at: iconsetURL, withIntermediateDirectories: true)
    try fm.createDirectory(at: outputURL.deletingLastPathComponent(), withIntermediateDirectories: true)

    let specs: [(String, Int)] = [
        ("icon_16x16.png", 16),
        ("icon_16x16@2x.png", 32),
        ("icon_32x32.png", 32),
        ("icon_32x32@2x.png", 64),
        ("icon_128x128.png", 128),
        ("icon_128x128@2x.png", 256),
        ("icon_256x256.png", 256),
        ("icon_256x256@2x.png", 512),
        ("icon_512x512.png", 512),
        ("icon_512x512@2x.png", 1024),
    ]

    for (name, pixels) in specs {
        try renderIcon(pixels: pixels, to: iconsetURL.appendingPathComponent(name))
    }

    let proc = Process()
    proc.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
    proc.arguments = ["-c", "icns", iconsetURL.path, "-o", outputURL.path]
    let errPipe = Pipe()
    proc.standardError = errPipe
    try proc.run()
    proc.waitUntilExit()

    guard proc.terminationStatus == 0 else {
        let errText = String(data: errPipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
        throw NSError(
            domain: "DracuaIcon",
            code: Int(proc.terminationStatus),
            userInfo: [NSLocalizedDescriptionKey: "iconutil failed (\(proc.terminationStatus)): \(errText)"]
        )
    }
}

do {
    try main()
} catch {
    FileHandle.standardError.write(Data("make-icon.swift: \(error.localizedDescription)\n".utf8))
    exit(1)
}
