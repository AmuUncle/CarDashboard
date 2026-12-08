import SwiftUI
import UIKit
import PhotosUI

// PLAN-048 / T-068：用户上传巡航背景——选图 + 转码。
// 处理链：UIImage → 居中 cover 裁成 466×466 → 叠半透明黑蒙版(alpha 0.55) → RGB565 小端字节流。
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
    static let darkAlpha: CGFloat = 0.55

    /// 居中 cover 裁切 + 暗化蒙版 + RGB565 小端。失败返回 nil。
    static func encode(_ image: UIImage) -> Data? {
        let side = side
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true
        let rendered = UIGraphicsImageRenderer(size: CGSize(width: side, height: side), format: format).image { ctx in
            // cover：取较大缩放比，让短边也盖满，居中裁切（与板端素材 cover466 一致）
            let w = image.size.width, h = image.size.height
            guard w > 0, h > 0 else { return }
            let scale = max(CGFloat(side) / w, CGFloat(side) / h)
            let dw = w * scale, dh = h * scale
            image.draw(in: CGRect(x: (CGFloat(side) - dw) / 2,
                                  y: (CGFloat(side) - dh) / 2,
                                  width: dw, height: dh))
            // 固定暗化蒙版：把车速区亮度压到 ~35，保证白色数字清晰（不做用户可调）
            UIColor.black.withAlphaComponent(darkAlpha).setFill()
            ctx.fill(CGRect(x: 0, y: 0, width: side, height: side))
        }
        guard let cg = rendered.cgImage else { return nil }

        // 取 RGBA8888 原始字节（renderer 已 opaque，alpha 通道恒 255）
        var rgba = [UInt8](repeating: 0, count: side * side * 4)
        let colorSpace = CGColorSpaceCreateDeviceRGB()
        guard let ctx = CGContext(data: &rgba, width: side, height: side,
                                  bitsPerComponent: 8, bytesPerRow: side * 4,
                                  space: colorSpace,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        ctx.draw(cg, in: CGRect(x: 0, y: 0, width: side, height: side))

        var out = Data()
        out.reserveCapacity(side * side * 2)
        var i = 0
        for _ in 0..<(side * side) {
            let r = UInt16(rgba[i] >> 3)
            let g = UInt16(rgba[i + 1] >> 2)
            let b = UInt16(rgba[i + 2] >> 3)
            i += 4
            let v = (r << 11) | (g << 5) | b            // RGB565
            out.append(UInt8(v & 0xFF))                 // 小端：低字节先
            out.append(UInt8(v >> 8))
        }
        return out.count == side * side * 2 ? out : nil
    }
}
