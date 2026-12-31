import UIKit

/// PLAN-040: 导航路口放大图编码。把高德回调给到的 `UIImage` 压成 300×192、16 色 4bpp 调色板 + PackBits RLE，
/// 经 BLE bulk（`'M'` 帧，type=8）下发给圆屏；固件 HYC `components/figos/sys/fig_cross.c` 解码到 PSRAM，
/// 只在 style 2「透视车道页」里显示（顶替大箭头 + 车道带）。
///
/// 载荷布局（小端，与 fig_cross.h 一致）：
///   0..1  宽 300 | 2..3 高 192 | 4 位深 4 | 5 版本 1 | 6..7 保留
///   8..39 16 个 RGB565 调色板项（不足补 0）
///   40..  PackBits：控制字节 c，0x00..0x7F → 后跟 c+1 个字面字节；0x80..0xFF → 后跟 1 字节，重复 (c-0x80+2) 次
/// 4bpp 打包字节高半字节在前（偶数像素在高 4 位）。整包约 4~10 KB。
enum CrossImageEncoder {
    static let bulkType = 8
    static let width = 300
    static let height = 192
    static let maxPayload = 32000      // 固件 FIG_CROSS_MAX_WIRE

    /// 编码成 bulk 载荷；图片无效或超长返回 nil。
    static func encode(_ image: UIImage) -> Data? {
        guard let rgb = renderRGB(image) else { return nil }
        let palette = medianCut(rgb, maxColors: 16)
        let count = max(1, min(16, palette.count))
        var pal565 = [UInt16](repeating: 0, count: 16)
        var pal8 = [UInt32](repeating: 0, count: count)
        for i in 0..<count {
            let c = palette[i]
            let r5 = UInt16((c >> 16) & 255) >> 3
            let g6 = UInt16((c >> 8) & 255) >> 2
            let b5 = UInt16(c & 255) >> 3
            pal565[i] = (r5 << 11) | (g6 << 5) | b5
            let r = (UInt32(r5) << 3) | (UInt32(r5) >> 2)
            let g = (UInt32(g6) << 2) | (UInt32(g6) >> 4)
            let b = (UInt32(b5) << 3) | (UInt32(b5) >> 2)
            pal8[i] = (r << 16) | (g << 8) | b
        }
        // 4bpp 打包：每字节两个像素，高半字节在前
        let n = rgb.count
        var packed = [UInt8](repeating: 0, count: n / 2)
        for i in 0..<n {
            let c = rgb[i]
            let r = Int((c >> 16) & 255), g = Int((c >> 8) & 255), b = Int(c & 255)
            var best = 0, bestD = Int.max
            for k in 0..<count {
                let q = pal8[k]
                let dr = r - Int((q >> 16) & 255)
                let dg = g - Int((q >> 8) & 255)
                let db = b - Int(q & 255)
                let d = dr * dr + dg * dg + db * db
                if d < bestD { bestD = d; best = k }
            }
            let k = UInt8(best)
            if (i & 1) == 0 { packed[i >> 1] = k << 4 } else { packed[i >> 1] |= k }
        }
        var out = Data()
        out.reserveCapacity(40 + packed.count / 2)
        out.append(contentsOf: [UInt8(width & 255), UInt8((width >> 8) & 255),
                                UInt8(height & 255), UInt8((height >> 8) & 255),
                                4, 1, 0, 0])
        for p in pal565 {
            out.append(UInt8(p & 255))
            out.append(UInt8((p >> 8) & 255))
        }
        packBits(packed, into: &out)
        guard out.count <= maxPayload else { return nil }
        return out
    }

    // MARK: - 步骤 1：等比适配到 300×192 的 RGB888（不足部分填卡片底色 #0d1522）

    private static func renderRGB(_ image: UIImage) -> [UInt32]? {
        guard let cg = image.cgImage else { return nil }
        let w = width, h = height, stride = w * 4
        let raw = UnsafeMutableRawPointer.allocate(byteCount: stride * h, alignment: 16)
        defer { raw.deallocate() }
        raw.initializeMemory(as: UInt8.self, repeating: 0, count: stride * h)
        guard let ctx = CGContext(data: raw, width: w, height: h, bitsPerComponent: 8, bytesPerRow: stride,
                                  space: CGColorSpaceCreateDeviceRGB(),
                                  bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return nil }
        ctx.setFillColor(red: 13.0 / 255.0, green: 21.0 / 255.0, blue: 34.0 / 255.0, alpha: 1)
        ctx.fill(CGRect(x: 0, y: 0, width: CGFloat(w), height: CGFloat(h)))
        ctx.interpolationQuality = .high
        // 直接 CGBitmapContext + CGContext.draw(cgImage) 时，CGImage 顶行落在内存首行（即输出正立）。
        // 之前多做了 translateBy(0,h)+scaleBy(1,-1) 的 UIKit 式翻转，导致下发到圆屏的图上下颠倒——已去掉。
        let iw = CGFloat(cg.width), ih = CGFloat(cg.height)
        guard iw > 0, ih > 0 else { return nil }
        let s = min(CGFloat(w) / iw, CGFloat(h) / ih)
        let dw = iw * s, dh = ih * s
        ctx.draw(cg, in: CGRect(x: (CGFloat(w) - dw) / 2, y: (CGFloat(h) - dh) / 2, width: dw, height: dh))
        let px = raw.bindMemory(to: UInt8.self, capacity: stride * h)
        var rgb = [UInt32](repeating: 0, count: w * h)
        for i in 0..<(w * h) {
            let o = i * 4
            rgb[i] = (UInt32(px[o]) << 16) | (UInt32(px[o + 1]) << 8) | UInt32(px[o + 2])
        }
        return rgb
    }

    // MARK: - 步骤 2：中位切分量化到 ≤ maxColors 色

    private static func medianCut(_ src: [UInt32], maxColors: Int) -> [UInt32] {
        var boxes: [[UInt32]] = [src]
        while boxes.count < maxColors {
            var pick = -1, bestScore = 0
            var pickShift: UInt32 = 16
            for (i, box) in boxes.enumerated() where box.count > 1 {
                var rmin = 255, rmax = 0, gmin = 255, gmax = 0, bmin = 255, bmax = 0
                for c in box {
                    let r = Int((c >> 16) & 255), g = Int((c >> 8) & 255), b = Int(c & 255)
                    if r < rmin { rmin = r }
                    if r > rmax { rmax = r }
                    if g < gmin { gmin = g }
                    if g > gmax { gmax = g }
                    if b < bmin { bmin = b }
                    if b > bmax { bmax = b }
                }
                let sr = rmax - rmin, sg = gmax - gmin, sb = bmax - bmin
                var span = sr, shift: UInt32 = 16
                if sg > span { span = sg; shift = 8 }
                if sb > span { span = sb; shift = 0 }
                guard span > 0 else { continue }
                let score = span * box.count
                if score > bestScore { bestScore = score; pick = i; pickShift = shift }
            }
            guard pick >= 0 else { break }
            var box = boxes[pick]
            box.sort { (($0 >> pickShift) & 255) < (($1 >> pickShift) & 255) }
            let mid = box.count / 2
            boxes[pick] = Array(box[..<mid])
            boxes.append(Array(box[mid...]))
        }
        return boxes.map { box in
            var r = 0, g = 0, b = 0
            for c in box {
                r += Int((c >> 16) & 255)
                g += Int((c >> 8) & 255)
                b += Int(c & 255)
            }
            let n = max(1, box.count)
            return (UInt32(r / n) << 16) | (UInt32(g / n) << 8) | UInt32(b / n)
        }
    }

    // MARK: - 步骤 3：PackBits RLE

    private static func packBits(_ src: [UInt8], into out: inout Data) {
        let n = src.count
        var i = 0
        while i < n {
            // 先看相同字节的连续长度（最多 129）
            var run = 1
            while i + run < n && src[i + run] == src[i] && run < 129 { run += 1 }
            if run >= 3 {
                out.append(UInt8(0x80 + run - 2))
                out.append(src[i])
                i += run
                continue
            }
            // 字面段：直到下一个 ≥3 的重复或 128 字节上限
            let start = i
            var lit = 0
            while i < n && lit < 128 {
                var r = 1
                while i + r < n && src[i + r] == src[i] && r < 3 { r += 1 }
                if r >= 3 { break }
                i += 1
                lit += 1
            }
            out.append(UInt8(lit - 1))
            out.append(contentsOf: src[start..<i])
        }
    }
}
