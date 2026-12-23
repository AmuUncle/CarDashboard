import SwiftUI
import UIKit
import PhotosUI

// PLAN-048 / T-068：用户上传巡航背景——选图 + 转码。
// PLAN-049 / T-070：拆出 render/rgb565——裁剪预览与最终上传共用同一变换，保证所见即所得；
//                   暗化改为按亮度自适应（修复夜景图叠固定 0.55 蒙版后全黑）。
// T-072：修「非正方形图裁剪页预览全黑」——选图先 normalized() 抹 EXIF 方向；
//         render 改用 cg.cropping(to:) 先裁正方形源区域 + 正矩形 (0,0,466,466) 绘制，
//         杜绝旧实现「整图放大画进画布、矩形原点为负且越界」导致 base 画空露黑底。
// 处理链：UIImage →(方向归一 → cover 裁正方形 → 用户缩放/平移)→ 466×466 →按亮度暗化 →RGB565 小端。
// 输出字节序与固件 uint16_t 裸数组一致（低字节在前），板端零解码直接画。

/// PHPicker 包装（iOS 14+；项目最低 iOS 15）。PHPicker 不需要相册权限。
struct CruiseBackgroundPicker: UIViewControllerRepresentable {
    // PLAN-055 / T-077：失败要带具体原因，不再用 nil 静默吞掉。
    let completion: (ValueResult<UIImage>) -> Void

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
        let completion: (ValueResult<UIImage>) -> Void
        init(completion: @escaping (ValueResult<UIImage>) -> Void) { self.completion = completion }

        func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
            // PLAN-056 / T-078：这里**不再调用 picker.dismiss()**。
            // 现在 PHPicker 是 CruiseBgFlowView 这个 sheet 的内容，dismiss 会把整个流程 sheet 一起关掉，
            // 导致选完图什么都看不到。改由容器把内容换成裁剪页（同一个 sheet 内切换视图）。
            guard let provider = results.first?.itemProvider else {
                self.completion(.failure(""))   // 用户主动取消：空原因，调用方静默关闭不弹窗
                return
            }
            guard provider.hasItemConformingToTypeIdentifier("public.image") else {
                self.completion(.failure("所选照片格式不支持，请选择 JPEG / PNG 图片"))
                return
            }
            // T-072：走 Data → UIImage → normalized() 抹掉 EXIF orientation，令 cgImage 像素与 size 对齐。
            // PLAN-055：error 不再丢弃，每个失败出口都给调用方可显示的原因。
            provider.loadDataRepresentation(forTypeIdentifier: "public.image") { data, error in
                if let error = error {
                    let reason = "读取照片失败：\(error.localizedDescription)"  // 先转 String，避免闭包捕获非 Sendable 的 Error
                    DispatchQueue.main.async { self.completion(.failure(reason)) }
                    return
                }
                guard let data = data else {
                    DispatchQueue.main.async { self.completion(.failure("照片数据为空，请重新选择")) }
                    return
                }
                guard let img = UIImage(data: data) else {
                    DispatchQueue.main.async { self.completion(.failure("图片解码失败，请换一张照片")) }
                    return
                }
                let fixed = CruiseBackgroundUploader.normalized(img)
                guard fixed.cgImage != nil else {
                    DispatchQueue.main.async {
                        self.completion(.failure("图片像素数据不可用（尺寸过大或内存不足），请换一张较小的照片"))
                    }
                    return
                }
                DispatchQueue.main.async { self.completion(.success(fixed)) }
            }
        }
    }
}

enum CruiseBackgroundUploader {
    static let side = 466
    // 目标平均亮度：与内置背景（车速区 ~34）同量级，保证白字清晰又不至于全黑。
    static let targetLuma: CGFloat = 45
    static let maxDarkAlpha: CGFloat = 0.8   // 单张图最多压到 20% 亮度，防极端亮图

    /// 抹掉 EXIF 方向并把像素尺寸与 size 对齐，后续 cropping 的数学才干净。
    /// 参考 CircleBase/BackgroundImage.swift 的同名函数：draw(in:) 会应用方向，
    /// 重绘得到的 cgImage 就是 up 向、宽高与 size 一致。
    static func normalized(_ image: UIImage) -> UIImage {
        let fmt = UIGraphicsImageRendererFormat()
        fmt.scale = 1
        return UIGraphicsImageRenderer(size: image.size, format: fmt).image { _ in
            image.draw(in: CGRect(origin: .zero, size: image.size))
        }
    }

    /// 变换单一真源：cover 裁正方形源区域 × 用户 scale，平移 offset，output 到 side×side，按需暗化。
    /// 预览显示它的结果；确认上传时对同一组 scale/offset 再调它 → rgb565，保证所见即所得。
    /// - scale: 用户缩放倍率，>=1（1=刚好 cover 满屏）
    /// - offset: 平移量，单位是「466 输出坐标系」的像素；内部 clamp 防止露出黑边
    ///
    /// T-072 核心修复：旧实现把放大后的整图用「原点为负、尺寸远超画布」的矩形画进画布，
    /// 靠上下文隐式裁剪；只有正方形时矩形恰好=(0,0,s,s)，非正方必然越界→base 画空→黑。
    /// 新实现先 cg.cropping(to:) 从源图裁出正方形区域，再以正矩形 (0,0,s,s) 绘制，永不越界。
    ///
    /// 暗化策略（T-070 修复夜景全黑）：先量底图平均亮度，只把亮图压到 targetLuma，
    /// 暗图（avg<=target）几乎不压，保证白字可读又保留画面细节。
    static func render(_ image: UIImage, scale: CGFloat = 1, offset: CGSize = .zero,
                       side: Int = 466, darken: Bool = true) -> UIImage? {
        switch renderDetailed(image, scale: scale, offset: offset, side: side, darken: darken) {
        case .success(let img): return img
        case .failure: return nil
        }
    }

    /// PLAN-055：与 render 同一套算法，但每个失败出口带具体原因，供裁剪页显示/弹窗。
    /// - darken: T-079 开关。false=不做任何暗化，保留原图亮度；默认 true 兼容旧调用点（encode）。
    static func renderDetailed(_ image: UIImage, scale: CGFloat = 1, offset: CGSize = .zero,
                               side: Int = 466, darken: Bool = true) -> ValueResult<UIImage> {
        guard let cg = image.cgImage else {
            return .failure("图片没有可用的像素数据（可能尺寸过大或格式不受支持）")
        }
        let iw = CGFloat(cg.width), ih = CGFloat(cg.height)   // 源图像素（已 normalized，方向 up）
        guard iw > 0, ih > 0 else { return .failure("图片尺寸无效（宽或高为 0）") }
        let s = CGFloat(side)

        // 输出坐标 ← 源像素 的缩放：cover 取较大比让短边盖满，再乘用户 scale。
        let st = max(s / iw, s / ih) * max(1, scale)
        guard st > 0 else { return .failure("缩放参数无效，请重置后重试") }
        let cropSidePx = s / st   // 视口对应的源像素边长（正方形）

        // offset 单位是「466 输出坐标系」位移，除以 st 换算回源像素位移。
        // 符号：offset.width>0（视图向右拖）→ 裁框中心向左移 → 取图偏左，与旧实现 ox>0 一致。
        var cx = iw / 2 - offset.width / st
        var cy = ih / 2 - offset.height / st
        // clamp 裁框中心：保证正方形裁区完全落在源图内，不露黑边、cropping 不失败
        let half = cropSidePx / 2
        let minCX = min(iw / 2, half), maxCX = max(iw / 2, iw - half)
        let minCY = min(ih / 2, half), maxCY = max(ih / 2, ih - half)
        cx = min(maxCX, max(minCX, cx))
        cy = min(maxCY, max(minCY, cy))
        let srcRect = CGRect(x: cx - half, y: cy - half, width: cropSidePx, height: cropSidePx)
        guard cropSidePx >= 1,
              srcRect.minX >= -0.5, srcRect.minY >= -0.5,
              srcRect.maxX <= iw + 0.5, srcRect.maxY <= ih + 0.5 else {
            return .failure("无法从源图裁出有效的正方形区域，请换一张图片")
        }
        guard let cropped = cg.cropping(to: srcRect) else {
            return .failure("裁剪失败：图片像素无法读取，请换一张图片")
        }

        // PLAN-056 / T-078：改成「一次画进显式 sRGB 位图上下文」，不再走
        // UIGraphicsImageRenderer 两次合成（先画底图、再叠黑蒙版）。
        // 那条链依赖 opaque 黑底 + 隐式色彩空间，在个别图上会整张产出纯黑（预览全黑的真凶之一）；
        // 现在和 rgb565Detailed 用同一套原语：RGB888+alpha 内存布局固定，颜色/亮度都能验证。
        let sidePx = side
        let srgb = CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB()
        var buf = [UInt8](repeating: 0, count: sidePx * sidePx * 4)
        var drew = false
        buf.withUnsafeMutableBytes { raw in
            guard let p = raw.baseAddress,
                  let ctx = CGContext(data: p, width: sidePx, height: sidePx,
                                      bitsPerComponent: 8, bytesPerRow: sidePx * 4,
                                      space: srgb,
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            ctx.interpolationQuality = .high
            ctx.draw(cropped, in: CGRect(x: 0, y: 0, width: sidePx, height: sidePx))
            drew = true
        }
        guard drew else { return .failure("渲染失败：无法创建绘图上下文，请重启 App 后重试") }

        // ②③ 暗化（T-079 开关）：darken=false 时整段跳过，buf 保持原图亮度直接出图。
        // 量底图平均亮度 → 动态蒙版 alpha（暗图不压，亮图压到目标）。顺手从同一块缓冲算，省一次重绘。
        if darken {
            var sum = 0
            var idx = 0
            for _ in 0..<(sidePx * sidePx) {
                sum += Int(buf[idx]) + Int(buf[idx + 1]) + Int(buf[idx + 2])
                idx += 4
            }
            let avg = CGFloat(sum) / CGFloat(sidePx * sidePx * 3)
            let alpha = min(maxDarkAlpha, max(0, 1 - targetLuma / max(1, avg)))

            // 叠蒙版：黑 + alpha 画在同一块缓冲上，等价于把 RGB 乘 (1-alpha)，alpha 保持不透明。
            if alpha > 0.001 {
                buf.withUnsafeMutableBytes { raw in
                    guard let p = raw.baseAddress,
                          let ctx = CGContext(data: p, width: sidePx, height: sidePx,
                                              bitsPerComponent: 8, bytesPerRow: sidePx * 4,
                                              space: srgb,
                                              bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
                    ctx.setFillColor(red: 0, green: 0, blue: 0, alpha: alpha)
                    ctx.fill(CGRect(x: 0, y: 0, width: sidePx, height: sidePx))
                }
            }
        }

        guard let provider = CGDataProvider(data: Data(buf) as CFData),
              let outCG = CGImage(width: sidePx, height: sidePx, bitsPerComponent: 8, bitsPerPixel: 32,
                                  bytesPerRow: sidePx * 4, space: srgb,
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                                  provider: provider, decode: nil, shouldInterpolate: true,
                                  intent: .defaultIntent) else {
            return .failure("渲染失败：无法生成输出图像，请换一张图片")
        }
        return .success(UIImage(cgImage: outCG))
    }

    /// 采样图像平均亮度（0~255）：缩到 48×48 取 RGBA 字节，够快且精度足够定 alpha。
    /// PLAN-056：对外可见，供裁剪页判断「预览是否其实是一张全黑图」。
    static func averageLuma(_ image: UIImage) -> CGFloat {
        guard let cg = image.cgImage else { return 0 }   // 没有像素数据 = 不可用，按 0 处理
        let sample = 48
        var rgba = [UInt8](repeating: 0, count: sample * sample * 4)
        rgba.withUnsafeMutableBytes { raw in
            guard let p = raw.baseAddress else { return }
            guard let ctx = CGContext(data: p, width: sample, height: sample,
                                      bitsPerComponent: 8, bytesPerRow: sample * 4,
                                      space: CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            ctx.draw(cg, in: CGRect(x: 0, y: 0, width: sample, height: sample))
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
        switch rgb565Detailed(rendered) {
        case .success(let data): return data
        case .failure: return nil
        }
    }

    /// PLAN-055：同一转码算法，失败出口带具体原因。
    /// PLAN-023A：minNonBlack 可放宽全黑防御——开屏 logo 图大片黑底属正常（防御的本意是拦截渲染失败）。
    static func rgb565Detailed(_ rendered: UIImage, minNonBlack: Int? = nil) -> ValueResult<Data> {
        guard let cg = rendered.cgImage else { return .failure("转码失败：图片没有可用的像素数据") }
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
        guard out.count == count * 2 else { return .failure("转码失败：生成的数据长度异常") }
        // 全黑防御：正常图（含夜景，动态暗化后）绝大多数像素非 0。
        // 若几乎全黑说明渲染/取字节失败，宁可报错让用户重选，也不上传黑图覆盖圆屏。
        // （PLAN-023A 开屏图传 minNonBlack 放宽此项：大片黑底是其正常形态。）
        guard nonBlack > (minNonBlack ?? count / 2) else { return .failure("图片几乎全黑，已阻止上传，请换一张图片") }
        return .success(out)
    }

    /// 兼容入口（无编辑、直接上传时用）：默认 scale=1/offset=0，同样走 render 单一真源。
    static func encode(_ image: UIImage) -> Data? {
        guard let rendered = render(image) else { return nil }
        return rgb565(rendered)
    }

    /// PLAN-058 / T-080：内置成品背景（已是 466×466）→ RGB565 小端。
    /// 不裁切、不缩放、不暗化，保留原图亮度（用户决策：内置图不暗化）。
    static func encodePreset(_ image: UIImage) -> Data? {
        guard let rendered = render(image, scale: 1, offset: .zero, darken: false) else { return nil }
        return rgb565(rendered)
    }

    // MARK: - PLAN-023A 自定义开屏图

    /// 开屏构图（与固件 tools/gen_splash.py 同一规则）：**不放大**，原尺寸居中贴黑底 466×466；
    /// 仅当原图超过 466 时等比缩到能放下。不暗化——开屏没有叠字需求，保留 logo 本色。
    static func renderCentered(_ image: UIImage, side: Int = 466) -> ValueResult<UIImage> {
        guard let cg = normalized(image).cgImage else { return .failure("图片没有可用的像素数据") }
        let iw = CGFloat(cg.width), ih = CGFloat(cg.height)
        guard iw > 0, ih > 0 else { return .failure("图片尺寸无效（宽或高为 0）") }
        let s = CGFloat(side)
        var dw = iw, dh = ih
        if max(iw, ih) > s {                              // 只缩不放大，等比
            let k = s / max(iw, ih)
            dw = max(1, (iw * k).rounded()); dh = max(1, (ih * k).rounded())
        }
        let srgb = CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB()
        var buf = [UInt8](repeating: 0, count: side * side * 4)
        var drew = false
        buf.withUnsafeMutableBytes { raw in
            guard let p = raw.baseAddress,
                  let ctx = CGContext(data: p, width: side, height: side,
                                      bitsPerComponent: 8, bytesPerRow: side * 4,
                                      space: srgb,
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return }
            ctx.setFillColor(red: 0, green: 0, blue: 0, alpha: 1)
            ctx.fill(CGRect(x: 0, y: 0, width: s, height: s))             // 显式铺黑当背景
            ctx.interpolationQuality = (dw == iw && dh == ih) ? .none : .high   // 原尺寸不插值，缩放才高质量
            ctx.draw(cg, in: CGRect(x: (s - dw) / 2, y: (s - dh) / 2, width: dw, height: dh))
            drew = true
        }
        guard drew else { return .failure("渲染失败：无法创建绘图上下文，请重启 App 后重试") }
        guard let provider = CGDataProvider(data: Data(buf) as CFData),
              let outCG = CGImage(width: side, height: side, bitsPerComponent: 8, bitsPerPixel: 32,
                                  bytesPerRow: side * 4, space: srgb,
                                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                                  provider: provider, decode: nil, shouldInterpolate: false,
                                  intent: .defaultIntent) else {
            return .failure("渲染失败：无法生成输出图像，请换一张图片")
        }
        return .success(UIImage(cgImage: outCG))
    }

    /// 开屏图完整链路：原尺寸居中合成 → RGB565 小端（全黑防御放宽到 1/40，大片黑底属正常）。
    /// 失败带具体原因，供设置页显示。
    static func encodeSplash(_ image: UIImage) -> ValueResult<Data> {
        switch renderCentered(image) {
        case .failure(let reason): return .failure(reason)
        case .success(let rendered):
            return rgb565Detailed(rendered, minNonBlack: (side * side) / 40)
        }
    }
}
