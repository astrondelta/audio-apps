import Foundation
import CoreGraphics
import ImageIO
// Draws icon.png (1024 px): one signal in, two out.
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
let c = CGContext(data: nil, width: 1024, height: 1024, bitsPerComponent: 8, bytesPerRow: 0, space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
func col(_ h: Int, _ a: CGFloat = 1) -> CGColor { CGColor(colorSpace: cs, components: [CGFloat(h>>16&255)/255, CGFloat(h>>8&255)/255, CGFloat(h&255)/255, a])! }
let box = CGPath(roundedRect: CGRect(x: 100, y: 100, width: 824, height: 824), cornerWidth: 186, cornerHeight: 186, transform: nil)
c.saveGState(); c.setShadow(offset: CGSize(width: 0, height: -12), blur: 28, color: col(0, 0.4)); c.addPath(box); c.setFillColor(col(0x20252c)); c.fillPath(); c.restoreGState()
c.saveGState(); c.addPath(box); c.clip()
c.drawLinearGradient(CGGradient(colorsSpace: cs, colors: [col(0x3a434f), col(0x171a1f)] as CFArray, locations: [0, 1])!, start: CGPoint(x: 0, y: 924), end: CGPoint(x: 0, y: 100), options: [])
c.restoreGState()
c.setLineCap(.round); c.setLineWidth(64)
func branch(_ y: CGFloat, _ color: CGColor) {
  c.setStrokeColor(color); c.move(to: CGPoint(x: 470, y: 512))
  c.addCurve(to: CGPoint(x: 740, y: y), control1: CGPoint(x: 600, y: 512), control2: CGPoint(x: 590, y: y)); c.strokePath()
  c.setFillColor(color); c.fillEllipse(in: CGRect(x: 678, y: y-68, width: 136, height: 136))
  c.setFillColor(col(0x20252c)); c.fillEllipse(in: CGRect(x: 718, y: y-28, width: 56, height: 56))
}
branch(690, col(0x42c983)); branch(334, col(0x3fa9f5))
c.setStrokeColor(col(0xf4f6f8)); c.move(to: CGPoint(x: 270, y: 512)); c.addLine(to: CGPoint(x: 470, y: 512)); c.strokePath()
c.setFillColor(col(0xf4f6f8)); c.fillEllipse(in: CGRect(x: 196, y: 430, width: 164, height: 164))
c.setFillColor(col(0x20252c)); c.fillEllipse(in: CGRect(x: 244, y: 478, width: 68, height: 68))
let d = CGImageDestinationCreateWithURL(URL(fileURLWithPath: "icon.png") as CFURL, "public.png" as CFString, 1, nil)!
CGImageDestinationAddImage(d, c.makeImage()!, nil); CGImageDestinationFinalize(d)
