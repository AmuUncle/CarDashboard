import SwiftUI
import UIKit

// PLAN-049 / T-070：上传巡航背景前的裁剪缩放编辑页。
// 自写 SwiftUI 视图（1:1 方框 + 圆形轮廓提示圆屏裁切区），拖动改位置、双指/滑杆改缩放，
// 实时显示 CruiseBackgroundUploader.render 的暗化结果（按亮度自适应，夜景不再压成全黑）；
// 确认时对同一组参数 render→rgb565，保证「所见即所得」。
// Swift 6：逃逸闭包内引用实例属性一律显式 self.。

struct CruiseBackgroundCropView: View {
    let source: UIImage
    let onConfirm: (ValueResult<Data>) -> Void  // PLAN-055：成功 Data / 失败原因
    let onCancel: () -> Void

    @State private var previewError: String?      // PLAN-055：预览失败原因（替代黑块）
    @State private var showErrorAlert = false     // 页内弹窗：本页是 sheet，根 View 的 alert 会被遮住
    @State private var scale: CGFloat = 1        // 用户缩放倍率 1...4
    @State private var offset: CGSize = .zero    // 预览视图坐标系的平移（points）
    @State private var preview: UIImage?
    @State private var cachedBox: CGFloat = 320  // 显示边长（points），滑杆/重置时换算 offset 用
    @State private var dragBase: CGSize = .zero  // 本次拖拽起点（手势每次从 0 起算，需累积）
    @State private var pinchBase: CGFloat = 1    // 本次捏合起点倍率

    private let minScale: CGFloat = 1
    private let maxScale: CGFloat = 4

    var body: some View {
        NavigationView {
            VStack(spacing: 16) {
                Text("拖动调整位置，双指或滑杆缩放。圆内是圆屏实际显示区。")
                    .font(.caption).foregroundColor(AppTheme.sub)
                    .multilineTextAlignment(.center)

                GeometryReader { geo in
                    let box = min(geo.size.width, geo.size.height)
                    ZStack {
                        if let img = preview {
                            Image(uiImage: img)
                                .resizable()
                                .scaledToFill()
                                .frame(width: box, height: box)
                                .clipped()
                        } else {
                            // PLAN-055 / T-077：原来这里是 AppTheme.card 近黑矩形，
                            // 预览失败时用户只看到「全黑」不知所措。改为明确原因。
                            VStack(spacing: 10) {
                                Image(systemName: "exclamationmark.triangle")
                                    .font(.title).foregroundColor(.orange)
                                Text(previewError ?? "正在生成预览…")
                                    .font(.caption).foregroundColor(.orange)
                                    .multilineTextAlignment(.center)
                                    .padding(.horizontal, 12)
                            }
                            .frame(width: box, height: box)
                            .background(AppTheme.card)
                        }
                        // 圆形轮廓：提示圆屏真正显示的圆形区域（四角会被裁掉）
                        Circle()
                            .strokeBorder(Color.white.opacity(0.85), lineWidth: 2)
                            .frame(width: box, height: box)
                        // 裁切方框
                        Rectangle()
                            .strokeBorder(AppTheme.accent.opacity(0.9), lineWidth: 1)
                            .frame(width: box, height: box)
                    }
                    .frame(width: box, height: box)
                    .position(x: geo.size.width / 2, y: geo.size.height / 2)
                    .contentShape(Rectangle())
                    .gesture(
                        DragGesture()
                            .onChanged { value in
                                self.offset = CGSize(width: self.dragBase.width + value.translation.width,
                                                     height: self.dragBase.height + value.translation.height)
                                self.rebuild(box: box)
                            }
                            .onEnded { _ in
                                self.dragBase = self.offset   // 结束把累计位移存为下次起点
                            }
                    )
                    .simultaneousGesture(
                        MagnificationGesture()
                            .onChanged { value in
                                self.scale = min(self.maxScale, max(self.minScale, self.pinchBase * value))
                                self.rebuild(box: box)
                            }
                            .onEnded { _ in
                                self.pinchBase = self.scale   // 结束把累计倍率存为下次起点
                            }
                    )
                }
                .aspectRatio(1, contentMode: .fit)
                .background(AppTheme.card)
                .cornerRadius(16)

                VStack(spacing: 4) {
                    HStack {
                        Text("缩放").font(.caption2).foregroundColor(AppTheme.sub)
                        Spacer()
                        Text(String(format: "%.1fx", scale)).font(.caption2).foregroundColor(AppTheme.sub)
                    }
                    Slider(value: $scale, in: minScale...maxScale)
                        .onChange(of: scale) { _ in
                            self.pinchBase = self.scale   // 滑杆改的倍率也要成为下次捏合起点
                            self.rebuild(box: nil)        // 滑杆用缓存边长
                        }
                }

                Button {
                    self.scale = 1
                    self.offset = .zero
                    self.dragBase = .zero
                    self.pinchBase = 1
                    self.rebuild(box: nil)
                } label: {
                    Text("重置").font(.subheadline).foregroundColor(AppTheme.accent)
                }

                Spacer(minLength: 0)
            }
            .padding()
            .navigationTitle("裁剪背景")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("取消") { self.onCancel() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    // .fontWeight 需 iOS 16+（部署目标 15.0）。ViewBuilder 内 if 只能包 View，
                    // 故两分支各写一个 Button；iOS 15 降级为系统默认强调样式，功能不变。
                    if #available(iOS 16.0, *) {
                        Button("确认上传") { self.confirm() }.fontWeight(.semibold)
                    } else {
                        Button("确认上传") { self.confirm() }
                    }
                }
            }
        }
        .onAppear {
            self.rebuild(box: nil)
            // 首次预览失败在页内弹窗（sheet 内弹窗必须挂在本页，根 View 的 alert 会被盖住）。
            // 拖拽过程中的失败只在框内显示错误文字，避免弹窗风暴。
            if self.previewError != nil { self.showErrorAlert = true }
        }
        .alert("背景预览失败", isPresented: $showErrorAlert) {
            Button("确定", role: .cancel) {}
        } message: {
            Text(self.previewError ?? "")
        }
    }

    /// 用当前 scale/offset 重绘预览。offset 从预览坐标系换算到 466 输出坐标系。
    private func rebuild(box: CGFloat?) {
        if let b = box, b > 0 { self.cachedBox = b }
        let b = box ?? self.cachedBox
        let k = b > 0 ? CGFloat(CruiseBackgroundUploader.side) / b : 1
        let outOffset = CGSize(width: self.offset.width * k, height: self.offset.height * k)
        switch CruiseBackgroundUploader.renderDetailed(self.source, scale: self.scale, offset: outOffset) {
        case .success(let img):
            self.preview = img
            self.previewError = nil
        case .failure(let msg):
            self.preview = nil
            self.previewError = msg
        }
    }

    /// 确认：与预览同一组 scale/offset 再 render 一次 → rgb565 → 回调。
    private func confirm() {
        let k = self.cachedBox > 0 ? CGFloat(CruiseBackgroundUploader.side) / self.cachedBox : 1
        let outOffset = CGSize(width: self.offset.width * k, height: self.offset.height * k)
        switch CruiseBackgroundUploader.renderDetailed(self.source, scale: self.scale, offset: outOffset) {
        case .failure(let msg):
            self.onConfirm(.failure(msg))
            return
        case .success(let rendered):
            switch CruiseBackgroundUploader.rgb565Detailed(rendered) {
            case .success(let rgb): self.onConfirm(.success(rgb))
            case .failure(let msg): self.onConfirm(.failure(msg))
            }
        }
    }
}
