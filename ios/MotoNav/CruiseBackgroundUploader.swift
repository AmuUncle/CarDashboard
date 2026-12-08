import SwiftUI
import UIKit
import PhotosUI

// PLAN-048 / T-068：用户上传巡航背景——选图 + 转码。
// PLAN-049 / T-070：拆出 render/rgb565——裁剪预览与最终上传共用同一变换，保证所见即所得；
//                   暗化改为按亮度自适应（修复夜景图叠固定 0.55 蒙版后全黑）。
// 处理链：UIImage →(cover×用户缩放 + 平移) 裁成 466×466 → 按亮度暗化 → RGB565 小端。
// 输出字节序与固件 uint16_t 裸数组一致（低字节在前），板端零解码直接画。

/// PHPicker 包装（iOS 14+；项目最低 iOS 15）。PHPicker 不需要相册权限。
struct CruiseBackgroundPicker: UIViewControllerRepresentable {
    let completion: (UIImage?) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(completion: completion) }

    func makeUIViewController(context: Context) -> PHPickerViewController {
        var config = PHPickerConfiguration()
        config.filter = .images
        config.selectionLimit = 1
        let picker = PHPickerViewController(configuration: config)
        picker.delegate = context.coordinator
        return picker
    }

    func updateUIViewController(_ picker: PHPickerViewController, context: Context) {}

    final class Coordinator: NSObject, PHPickerViewControllerDelegate {
        let completion: (UIImage?) -> Void
        init(completion: @escaping (UIImage?) -> Void) { self.completion = completion }

        func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
            picker.dismiss(animated: true)
            guard let provider = results.first?.itemProvider,
                  provider.canLoadObject(ofClass: UIImage.self) else {
                completion(nil); return
            }
            provider.loadObject(ofClass: UIImage.self) { object, _ in
                let image = object as? UIImage
                DispatchQueue.main.async { self.completion(image) }
            }
        }
    }
}

enum CruiseBackgroundUploader {
    static let side = 466
    // 目标平均亮度：与内置背景（车速区 ~34）同量级，保证白字清晰又不至于全黑。
    static let targetLuma: CGFloat = 45
    static let maxDarkAlpha: CGFloat = 0.8   // 单张图最多压到 20% 亮度，防极端亮图

    /// 变换单一真源：cover 基础缩放 × 用户 scale，平移 offset，裁到 side×side，按需暗化。
    /// 预览显示它的结果；确认上传时对同一组 scale/offset 再调它 → rgb565，保证所见即所得。
    /// - scale: 用户缩放倍率，>=1（1=刚好 cover 满屏）
    /// - offset: 平移量，单位是「466 输出坐标系」的像素；内部 clamp 防止露出黑边
    ///
    /// 暗化策略（T-070 修复夜景全黑）：不再固定叠 0.55 蒙版——夜景/暗图本身亮度就低，
    /// 再乘 0.45 会压到 ~15，OLED 上等同全黑。改为先量底图平均亮度，只把亮图压到
    /// targetLuma，暗图（avg<=target）几乎不压，保证白字可读又保留画面细节。
    static func render(_ image: UIImage, scale: CGFloat = 1, offset: CGSize = .zero,
                       side: Int = 466) -> UIImage? {
        let w = image.size.width, h = image.size.height
        guard w > 0, h > 0 else { return nil }
        let s = CGFloat(side)
        // cover：取较大缩放比，让短边也盖满（与板端素材 cover466 一致）
        let cover = max(s / w, s / h)
        let total = cover * max(1, scale)
        let dw = w * total, dh = h * total
        // clamp 平移：缩放后每边最多能挪 (绘制尺寸 - 画布)/2，避免边缘露黑
        let maxX = max(0, (dw - s) / 2), maxY = max(0, (dh - s) / 2)
        let ox = min(maxX, max(-maxX, offset.width))
        let oy = min(maxY, max(-maxY, offset.height))
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true

        // ① 裁切后的底图（不带蒙版）
        let base = UIGraphicsImageRenderer(size: CGSize(width: s, height: s), format: format).image { ctx in
            image.draw(in: CGRect(x: (s - dw) / 2 + ox, y: (s - dh) / 2 + oy,
                                  width: dw, height: dh))
        }
        // ② 量底图平均亮度 → 动态蒙版 alpha（暗图不压，亮图压到目标）
        let avg = averageLuma(base)
        let alpha = min(maxDarkAlpha, max(0, 1 - targetLuma / max(1, avg)))

        // ③ 叠蒙版出最终图（alpha≈0 时跳过，避免无谓的合成）
        return UIGraphicsImageRenderer(size: CGSize(width: s, height: s), format: format).image { ctx in
            base.draw(in: CGRect(x: 0, y: 0, width: s, height: s))
            if alpha > 0.001 {
                UIColor.black.withAlphaComponent(alpha).setFill()
                ctx.fill(CGRect(x: 0, y: 0, width: s, height: s))
            }
        }
    }

    /// 采样图像平均亮度（0~255）：缩到 48×48 取 RGBA 字节，够快且精度足够定 alpha。
    private static func averageLuma(_ image: UIImage) -> CGFloat {
        let sample = 48
        var rgba = [UInt8](repeating: 0, count: sample * sample * 4)
        rgba.withUnsafeMutableBytes { raw in
            guard let p = raw.baseAddress else { return }
            guard let ctx = CGContext(data: p, width: sample, height: sample,
                                      bitsPerComponent: 8, bytesPerRow: sample * 4,
                                      space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            ctx.draw(image.cgImage!, in: CGRect(x: 0, y: 0, width: sample, height: sample))
        }
        var sum = 0
        var i = 0
        for _ in 0..<(sample * sample) {
            sum += Int(rgba[i]) + Int(rgba[i + 1]) + Int(rgba[i + 2])
            i += 4
        }
        return CGFloat(sum) / CGFloat(sample * sample * 3)
    }

    /// 纯转换：已渲染的 466×466 暗化图 → RGB565 小端字节流。失败返回 nil。
    static func rgb565(_ rendered: UIImage) -> Data? {
        guard let cg = rendered.cgImage else { return nil }
        let side = self.side
        let count = side * side
        // 取 RGBA8888 原始字节。必须用 withUnsafeMutableBytes 保证 buffer 在
        // CGContext 整个绘制期间有效——直接 CGContext(data:&rgba) 在 Release 下
        // 指针可能失效，绘制结果丢失 → 上传全黑（T-070 修复）。
        var rgba = [UInt8](repeating: 0, count: count * 4)
        rgba.withUnsafeMutableBytes { raw in
            guard let base = raw.baseAddress else { return }
            let colorSpace = CGColorSpaceCreateDeviceRGB()
            guard let ctx = CGContext(data: base, width: side, height: side,
                                      bitsPerComponent: 8, bytesPerRow: side * 4,
                                      space: colorSpace,
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            ctx.draw(cg, in: CGRect(x: 0, y: 0, width: side, height: side))
        }

        var out = Data()
        out.reserveCapacity(count * 2)
        var nonBlack = 0
        var i = 0
        for _ in 0..<count {
            let r = UInt16(rgba[i] >> 3)
            let g = UInt16(rgba[i + 1] >> 2)
            let b = UInt16(rgba[i + 2] >> 3)
            i += 4
            let v = (r << 11) | (g << 5) | b            // RGB565
            if v != 0 { nonBlack += 1 }
            out.append(UInt8(v & 0xFF))                 // 小端：低字节先
            out.append(UInt8(v >> 8))
        }
        guard out.count == count * 2 else { return nil }
        // 全黑防御：正常图（含夜景，动态暗化后）绝大多数像素非 0。
        // 若几乎全黑说明渲染/取字节失败，宁可报错让用户重选，也不上传黑图覆盖圆屏。
        guard nonBlack > count / 2 else { return nil }
        return out
    }

    /// 兼容入口（无编辑、直接上传时用）：默认 scale=1/offset=0，同样走 render 单一真源。
    static func encode(_ image: UIImage) -> Data? {
        guard let rendered = render(image) else { return nil }
        return rgb565(rendered)
    }
}
