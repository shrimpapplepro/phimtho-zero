// Draws the Phim Thô Zero launcher icons: a 35 mm film frame with sprocket holes around
// a lens, in the app's amber on near-black. Original artwork. APPLaunch shows icons at
// 100 px (centre tile) and 80 px (side tiles); the spec asks for 256 px too.
//
//   swift tools/make-icon.swift [repo-dir]
import AppKit
import CoreGraphics

let repo = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : FileManager.default.currentDirectoryPath
let outputs: [(String, Int)] = [("assets/images/phimtho.png", 256), ("assets/images/phimtho_100.png", 100),
                                ("assets/images/phimtho_80.png", 80)]
let S: CGFloat = 1024
let bg = CGColor(red: 0.075, green: 0.075, blue: 0.085, alpha: 1)
let amber = CGColor(red: 0.91, green: 0.64, blue: 0.24, alpha: 1)
let cream = CGColor(red: 0.96, green: 0.94, blue: 0.90, alpha: 1)

let space = CGColorSpace(name: CGColorSpace.sRGB)!
let ctx = CGContext(data: nil, width: Int(S), height: Int(S), bitsPerComponent: 8, bytesPerRow: 0, space: space,
                    bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
ctx.setFillColor(bg)
ctx.fill(CGRect(x: 0, y: 0, width: S, height: S))

// Film strip band
let band = CGRect(x: 0, y: S * 0.20, width: S, height: S * 0.60)
ctx.setFillColor(amber)
ctx.fill(band)
// Sprocket holes, top and bottom rows
ctx.setFillColor(bg)
let holeW = S * 0.075, holeH = S * 0.055, pitch = S / 7
for i in 0..<7 {
    let x = pitch * CGFloat(i) + (pitch - holeW) / 2
    for y in [band.maxY - S * 0.045 - holeH, band.minY + S * 0.045] {
        ctx.addPath(CGPath(roundedRect: CGRect(x: x, y: y, width: holeW, height: holeH), cornerWidth: S * 0.012,
                           cornerHeight: S * 0.012, transform: nil))
    }
}
ctx.fillPath()
// The frame window
let frame = CGRect(x: S * 0.17, y: S * 0.33, width: S * 0.66, height: S * 0.34)
ctx.addPath(CGPath(roundedRect: frame, cornerWidth: S * 0.02, cornerHeight: S * 0.02, transform: nil))
ctx.fillPath()
// Lens: two rings and a highlight
let c = CGPoint(x: S / 2, y: S / 2)
ctx.setStrokeColor(cream)
ctx.setLineWidth(S * 0.035)
ctx.strokeEllipse(in: CGRect(x: c.x - S * 0.125, y: c.y - S * 0.125, width: S * 0.25, height: S * 0.25))
ctx.setFillColor(amber)
ctx.fillEllipse(in: CGRect(x: c.x - S * 0.06, y: c.y - S * 0.06, width: S * 0.12, height: S * 0.12))
ctx.setFillColor(cream)
ctx.fillEllipse(in: CGRect(x: c.x + S * 0.02, y: c.y + S * 0.02, width: S * 0.035, height: S * 0.035))

let big = ctx.makeImage()!
for (path, size) in outputs {
    let small = CGContext(data: nil, width: size, height: size, bitsPerComponent: 8, bytesPerRow: 0, space: space,
                          bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    small.interpolationQuality = .high
    small.draw(big, in: CGRect(x: 0, y: 0, width: size, height: size))
    let rep = NSBitmapImageRep(cgImage: small.makeImage()!)
    try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: repo + "/" + path))
    print("wrote \(path) (\(size)px)")
}
