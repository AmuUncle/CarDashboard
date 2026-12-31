import UIKit

/// PLAN-040: 导航路口放大图编码。把高德回调给到的 `UIImage` 压成 16 色 4bpp 调色板 + PackBits RLE，
/// 经 BLE bulk（`'M'` 帧）分两段下发给圆屏；固件 HYC `components/figos/sys/fig_cross.c` 解码到 PSRAM，
/// 只在 style 2「透视车道页」里显示（顶替大箭头 + 车道带）。
///
/// 两段式（体感提速）：
///   · type=9 粗图 100×64（~1 KB，固件 3× 最近邻放大成 300×192）先出现；
///   · type=8 全图 300×192（4~10 KB）随后替换。
///
/// 载荷布局（小端，两种 type 相同，仅宽高不同，与 fig_cross.h 一致）：
///   0..1  宽 | 2..3 高 | 4 位深 4 | 5 版本 1 | 6..7 保留
///   8..39 16 个 RGB565 调色板项（不足补 0）
///   40..  PackBits：控制字节 c，0x00..0x7F → 后跟 c+1 个字面字节；0x80..0xFF → 后跟 1 字节，重复 (c-0x80+2) 次
/// 4bpp 打包字节高半字节在前（偶数像素在高 4 位）。
///
/// 性能：编码跑在后台队列，整段约 10~30 ms ——
///   · medianCut 用 1/4 采样建调色板（路口图大面积纯色，采样足够代表分布）；
///   · 最近色量化按原色缓存查表（同色像素只算一次）；
///   · PackBits 输出写入预分配缓冲，不再逐字节 append Data。
enum CrossImageEncoder {
    static let bulkType = 8             // 全图 300×192
    static let coarseBulkType = 9       // 粗图 100×64（固件 3× 放大）
    static let width = 300
    static let height = 192
    static let coarseWidth = 100
    static let coarseHeight = 64
    static let maxPayload = 32000       // 固件 FIG_CROSS_MAX_WIRE
    static let coarseMaxPayload = 8192  // 固件 FIG_CROSS_COARSE_MAX_WIRE

    /// 一次渲染出两段载荷：粗图（100×64，3×3 块平均下采样）+ 全图（300×192）。失败返回 nil。
    static func encodePair(_ image: UIImage) -> (coarse: Data, fine: Data)? {
        guard let rgb = renderRGB(image) else { return nil }
        guard let fine = encodeRGB(rgb, w: width, h: height, sampleStep: 4, limit: maxPayload) else { return nil }
        let small = downsample(rgb, factor: width / coarseWidth)
        guard let coarse = encodeRGB(small, w: coarseWidth, h: coarseHeight, sampleStep: 1,
                                     limit: coarseMaxPayload) else { return nil }
        return (coarse, fine)
    }

    /// 只出全图（调试/回退用）；编码成 bulk 载荷，无效或超长返回 nil。
    static func encode(_ image: UIImage) -> Data? {
        guard let rgb = renderRGB(image) else { return nil }
        return encodeRGB(rgb, w: width, h: height, sampleStep: 4, limit: maxPayload)
    }

    // MARK: - 核心：RGB888 像素数组 → 载荷

    private static func encodeRGB(_ rgb: [UInt32], w: Int, h: Int, sampleStep: Int, limit: Int) -> Data? {
        guard rgb.count == w * h else { return nil }
        let palette = medianCut(rgb, maxColors: 16, step: sampleStep)
        let count = max(1, min(16, palette.count))
        var pal565 = [UInt16](repeating: 0, count: 16)
        var palR = [Int](repeating: 0, count: count)
        var palG = [Int](repeating: 0, count: count)
        var palB = [Int](repeating: 0, count: count)
        var palHeat = [Int](repeating: 0, count: count)     // 每个调色板色被多少像素选中（重排序用）
        for i in 0..<count {
            let c = palette[i]
            let r5 = UInt16((c >> 16) & 255) >> 3
            let g6 = UInt16((c >> 8) & 255) >> 2
            let b5 = UInt16(c & 255) >> 3
            pal565[i] = (r5 << 11) | (g6 << 5) | b5
            palR[i] = Int((UInt32(r5) << 3) | (UInt32(r5) >> 2))
            palG[i] = Int((UInt32(g6) << 2) | (UInt32(g6) >> 4))
            palB[i] = Int((UInt32(b5) << 3) | (UInt32(b5) >> 2))
        }
        // 4bpp 打包：每字节两个像素，高半字节在前；原色 → 索引缓存避免重复搜索
        let n = rgb.count
        var packed = [UInt8](repeating: 0, count: (n + 1) / 2)
        var cache = [UInt32: UInt8](minimumCapacity: 512)
        rgb.withUnsafeBufferPointer { src in
            packed.withUnsafeMutableBufferPointer { dst in
                for i in 0..<n {
                    let c = src[i]
                    let k: UInt8
                    if let hit = cache[c] {
                        k = hit
                        palHeat[Int(hit)] += 1
                    } else {
                        let r = Int((c >> 16) & 255), g = Int((c >> 8) & 255), b = Int(c & 255)
                        var best = 0, bestD = Int.max
                        for j in 0..<count {
                            let dr = r - palR[j], dg = g - palG[j], db = b - palB[j]
                            let d = dr * dr + dg * dg + db * db
                            if d < bestD { bestD = d; best = j }
                        }
                        k = UInt8(best)
                        cache[c] = k
                        palHeat[best] += 1
                    }
                    if (i & 1) == 0 { dst[i >> 1] = k << 4 } else { dst[i >> 1] |= k }
                }
            }
        }
        // 用到的颜色多的排前面（索引 0 是最常见色，重排后 4bpp 字节序随之变化）
        let order = (0..<count).sorted { palHeat[$0] > palHeat[$1] }
        var rank = [UInt8](repeating: 0, count: count)
        for (newIdx, oldIdx) in order.enumerated() { rank[oldIdx] = UInt8(newIdx) }
        var palOut = [UInt8](repeating: 0, count: 32)
        for oldIdx in 0..<count {
            let p = pal565[oldIdx]
            let o = Int(rank[oldIdx]) * 2
            palOut[o] = UInt8(p & 255)
            palOut[o + 1] = UInt8((p >> 8) & 255)
        }
        if order != Array(0..<count) {
            // 重映射像素索引（只在有重排时做一次 4bpp 转码，~1 ms）
            for i in 0..<packed.count {
                let hi = UInt8(packed[i] >> 4), lo = UInt8(packed[i] & 0x0F)
                packed[i] = (rank[Int(hi)] << 4) | rank[Int(lo)]
            }
        }
        var out = Data(capacity: 40 + packed.count / 2)
        out.append(contentsOf: [UInt8(w & 255), UInt8((w >> 8) & 255),
                                UInt8(h & 255), UInt8((h >> 8) & 255),
                                4, 1, 0, 0])
        out.append(contentsOf: palOut)
        out.append(contentsOf: packBits(packed))
        guard out.count <= limit else { return nil }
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

    /// 粗图预处理：factor×factor 块平均（3×3），300×192 → 100×64。
    private static func downsample(_ rgb: [UInt32], factor: Int) -> [UInt32] {
        let sw = coarseWidth, sh = coarseHeight
        let f = max(1, factor)
        let cnt = f * f
        var out = [UInt32](repeating: 0, count: sw * sh)
        rgb.withUnsafeBufferPointer { src in
            for y in 0..<sh {
                for x in 0..<sw {
                    var r = 0, g = 0, b = 0
                    for dy in 0..<f {
                        let row = (y * f + dy) * width
                        for dx in 0..<f {
                            let c = src[row + x * f + dx]
                            r += Int((c >> 16) & 255)
                            g += Int((c >> 8) & 255)
                            b += Int(c & 255)
                        }
                    }
                    out[y * sw + x] = (UInt32(r / cnt) << 16) | (UInt32(g / cnt) << 8) | UInt32(b / cnt)
                }
            }
        }
        return out
    }

    // MARK: - 步骤 2：中位切分量化到 ≤ maxColors 色（按 step 采样建调色板）

    private static func medianCut(_ src: [UInt32], maxColors: Int, step: Int) -> [UInt32] {
        // 均匀步长采样：57600 → step=4 时 14400 样本，排序/切分快 4 倍；颜色分布不变（纯色块仍被代表）
        var sample: [UInt32] = []
        if step <= 1 {
            sample = src
        } else {
            sample.reserveCapacity(src.count / step + 1)
            var si = 0
            while si < src.count { sample.append(src[si]); si += step }
        }
        var boxes: [[UInt32]] = [sample]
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

    // MARK: - 步骤 3：PackBits RLE（写入预分配数组）

    private static func packBits(_ src: [UInt8]) -> [UInt8] {
        let n = src.count
        var out = [UInt8]()
        out.reserveCapacity(n / 2 + 64)
        src.withUnsafeBufferPointer { s in
            var i = 0
            while i < n {
                // 先看相同字节的连续长度（最多 129）
                var run = 1
                let first = s[i]
                while i + run < n && s[i + run] == first && run < 129 { run += 1 }
                if run >= 3 {
                    out.append(UInt8(0x80 + run - 2))
                    out.append(first)
                    i += run
                    continue
                }
                // 字面段：直到下一个 ≥3 的重复或 128 字节上限
                let start = i
                var lit = 0
                while i < n && lit < 128 {
                    var r = 1
                    let c = s[i]
                    while i + r < n && s[i + r] == c && r < 3 { r += 1 }
                    if r >= 3 { break }
                    i += 1
                    lit += 1
                }
                out.append(UInt8(lit - 1))
                for k in start..<i { out.append(s[k]) }
            }
        }
        return out
    }
}
