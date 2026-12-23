import SwiftUI
import UIKit

// PLAN-049 / T-070：上传巡航背景前的裁剪缩放编辑页。
// 自写 SwiftUI 视图（1:1 方框 + 圆形轮廓提示圆屏裁切区），拖动改位置、双指/滑杆改缩放，
// 实时显示 CruiseBackgroundUploader.render 的结果；T-079 起默认不暗化，
// 底部开关可按需开启（按亮度自适应压暗，让圆屏白字更清晰），仅对当前图片生效。
// 确认时对同一组参数 render→rgb565，保证「所见即所得」。
// PLAN-056 / T-078：去掉 GeometryReader + aspectRatio —— 那套布局在 sheet 内被文字/滑杆挤压时
//                    box 会塌成 0，Image.frame(0,0) 不可见，只剩深色底 → 用户看到「裁剪框全黑」。
//                    改为按屏宽算出的固定方块，尺寸永不为 0；并加预览亮度兜底检测。
// Swift 6：逃逸闭包内引用实例属性一律显式 self.。

/// 同一套裁剪/缩放上传流程的两个用途：巡航背景（可暗化）与自定义开屏图（不暗化、全黑防御放宽）。
/// PLAN-023A：开屏图复用背景的选图→裁剪→确认交互，只是转码判据与标题不同。
enum ImageUploadPurpose {
    case cruiseBackground
    case bootSplash
}

/// 上传背景/开屏图的唯一入口容器：选图 → 裁剪，全程在同一个 sheet 内换内容。
/// 这是「选完没反应」的根因修复——原来关 sheet A 的同时开 sheet B 会撞同一帧被丢弃。
/// 现在 sheet 只 present 一次，内部 @State 切换视图，不涉及任何 present/dismiss。
struct CruiseBgFlowView: View {
    var purpose: ImageUploadPurpose = .cruiseBackground
    let onConfirm: (Data) -> Void       // 已转码 RGB565 小端
    let onFailure: (String) -> Void     // 具体失败原因（由调用方关 sheet 后弹窗）
    let onCancel: () -> Void

    @State private var source: UIImage?

    var body: some View {
        Group {
            if let img = source {
                CruiseBackgroundCropView(
                    source: img,
                    purpose: self.purpose,
                    onConfirm: { result in
                        switch result {
                        case .success(let rgb): self.onConfirm(rgb)
                        case .failure(let msg): self.onFailure(msg)
                        }
                    },
                    onCancel: self.onCancel
                )
            } else {
                CruiseBackgroundPicker { result in
                    switch result {
                    case .success(let img):
                        self.source = img                 // 同一 sheet 内换内容，无竞态
                    case .failure(let msg):
                        if msg.isEmpty { self.onCancel() }   // 空原因 = 用户取消
                        else { self.onFailure("选图失败：\(msg)") }
                    }
                }
                .ignoresSafeArea()
            }
        }
    }
}

struct CruiseBackgroundCropView: View {
    let source: UIImage
    var purpose: ImageUploadPurpose = .cruiseBackground
    let onConfirm: (ValueResult<Data>) -> Void  // PLAN-055：成功 Data / 失败原因
    let onCancel: () -> Void

    @State private var previewError: String?      // PLAN-056：预览失败/全黑原因（替代黑块）
    @State private var showErrorAlert = false     // 页内弹窗：本页在 sheet 内，根 View 的 alert 会被遮住
    @State private var scale: CGFloat = 1        // 用户缩放倍率 1...4
    @State private var offset: CGSize = .zero    // 预览视图坐标系的平移（points）
    @State private var preview: UIImage?
    // T-079：暗化开关，默认关闭。本视图在 CruiseBgFlowView 的 sheet 内，每次选图都是新实例，
    // 故 @State 初值 false 天然保证「每次都关闭、仅对当前这张图生效」，换图/重进自动复位。
    @State private var darken = false
    @State private var cachedBox: CGFloat = 320  // 显示边长（points），rebuild 时换算 offset 用
    @State private var dragBase: CGSize = .zero  // 本次拖拽起点（手势每次从 0 起算，需累积）
    @State private var pinchBase: CGFloat = 1    // 本次捏合起点倍率

    private let minScale: CGFloat = 1
    private let maxScale: CGFloat = 4

    /// 固定方块边长：按屏宽算，夹在 220...340 之间。
    /// 不用 GeometryReader —— 它会随父容器高度塌缩到 0，导致预览不可见（全黑的成因之一）。
    private var boxSide: CGFloat {
        let w = UIScreen.main.bounds.width
        return max(220, min(340, w - 48))
    }

    var body: some View {
        NavigationView {
            VStack(spacing: 14) {
                Text("拖动调整位置，双指或滑杆缩放。圆内是圆屏实际显示区。")
                    .font(.caption).foregroundColor(AppTheme.sub)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 16)

                ZStack {
                    if let img = preview {
                        Image(uiImage: img)
                            .resizable()
                            .scaledToFill()
                            .frame(width: boxSide, height: boxSide)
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
                        .frame(width: boxSide, height: boxSide)
                        .background(AppTheme.card)
                    }
                    // 圆形轮廓：提示圆屏真正显示的圆形区域（四角会被裁掉）
                    Circle()
                        .strokeBorder(Color.white.opacity(0.85), lineWidth: 2)
                        .frame(width: boxSide, height: boxSide)
                    // 裁切方框
                    Rectangle()
                        .strokeBorder(AppTheme.accent.opacity(0.9), lineWidth: 1)
                        .frame(width: boxSide, height: boxSide)
                }
                .frame(width: boxSide, height: boxSide)
                .contentShape(Rectangle())
                .gesture(
                    DragGesture()
                        .onChanged { value in
                            self.offset = CGSize(width: self.dragBase.width + value.translation.width,
                                                 height: self.dragBase.height + value.translation.height)
                            self.rebuild()
                        }
                        .onEnded { _ in
                            self.dragBase = self.offset   // 结束把累计位移存为下次起点
                        }
                )
                .simultaneousGesture(
                    MagnificationGesture()
                        .onChanged { value in
                            self.scale = min(self.maxScale, max(self.minScale, self.pinchBase * value))
                            self.rebuild()
                        }
                        .onEnded { _ in
                            self.pinchBase = self.scale   // 结束把累计倍率存为下次起点
                        }
                )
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
                            self.rebuild()
                        }
                    // T-079：暗化开关放在缩放控件底部。默认关闭、仅当前图片生效。
                    // PLAN-023A：开屏图没有叠字需求，保留本色，不显示暗化开关。
                    if self.purpose == .cruiseBackground {
                        Toggle(isOn: $darken) {
                            Text("暗化背景（白色数字更清晰）").font(.caption2).foregroundColor(AppTheme.sub)
                        }
                        .toggleStyle(SwitchToggleStyle(tint: AppTheme.accent))
                        .onChange(of: darken) { _ in self.rebuild() }
                    }
                }
                .padding(.horizontal, 20)

                Button {
                    self.scale = 1
                    self.offset = .zero
                    self.dragBase = .zero
                    self.pinchBase = 1
                    self.darken = false   // T-079：重置也恢复默认关闭
                    self.rebuild()
                } label: {
                    Text("重置").font(.subheadline).foregroundColor(AppTheme.accent)
                }

                Spacer(minLength: 0)
            }
            .padding(.vertical)
            .navigationTitle(Text(self.purpose == .bootSplash ? "裁剪开屏图" : "裁剪背景"))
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
            self.cachedBox = self.boxSide
            self.rebuild()
            // 首次预览失败在页内弹窗（sheet 内弹窗必须挂在本页，根 View 的 alert 会被盖住）。
            // 拖拽过程中的失败只在框内显示错误文字，避免弹窗风暴。
            if self.previewError != nil { self.showErrorAlert = true }
        }
        .alert(Text(self.purpose == .bootSplash ? "开屏图预览失败" : "背景预览失败"), isPresented: $showErrorAlert) {
            Button("确定", role: .cancel) {}
        } message: {
            Text(self.previewError ?? "")
        }
    }

    /// 用当前 scale/offset 重绘预览。offset 从预览坐标系换算到 466 输出坐标系。
    private func rebuild() {
        let b = self.cachedBox > 0 ? self.cachedBox : self.boxSide
        self.cachedBox = b
        let k = CGFloat(CruiseBackgroundUploader.side) / b
        let outOffset = CGSize(width: self.offset.width * k, height: self.offset.height * k)
        let useDarken = self.purpose == .cruiseBackground ? self.darken : false
        switch CruiseBackgroundUploader.renderDetailed(self.source, scale: self.scale, offset: outOffset, darken: useDarken) {
        case .success(let img):
            // PLAN-056：render 返回成功但整张图几乎全黑时也算失败——
            // 否则用户只能盯着一个黑框，没有任何可行动信息。
            // 背景阈值取得很低（8/255）；开屏图大片黑底属正常，改用非黑像素 > 1/40 判据，
            // 与 rgb565Detailed(minNonBlack:) 一致。
            if self.purpose == .bootSplash {
                if CruiseBackgroundUploader.hasVisibleContent(img) {
                    self.preview = img
                    self.previewError = nil
                } else {
                    self.preview = nil
                    self.previewError = "预览内容过少（源图 \(Int(self.source.size.width))×\(Int(self.source.size.height))）。请换一张含清晰图案的图片，或点「重置」后重试。"
                }
            } else {
                let luma = CruiseBackgroundUploader.averageLuma(img)
                if luma < 8 {
                    self.preview = nil
                    self.previewError = "预览几乎全黑（源图 \(Int(self.source.size.width))×\(Int(self.source.size.height))，亮度 \(Int(luma))）。请换一张照片，或点「重置」后重试。"
                } else {
                    self.preview = img
                    self.previewError = nil
                }
            }
        case .failure(let msg):
            self.preview = nil
            self.previewError = msg
        }
    }

    /// 确认：与预览同一组 scale/offset 再 render 一次 → rgb565 → 回调。
    private func confirm() {
        let b = self.cachedBox > 0 ? self.cachedBox : self.boxSide
        let k = CGFloat(CruiseBackgroundUploader.side) / b
        let outOffset = CGSize(width: self.offset.width * k, height: self.offset.height * k)
        let isSplash = self.purpose == .bootSplash
        switch CruiseBackgroundUploader.renderDetailed(self.source, scale: self.scale, offset: outOffset, darken: !isSplash && self.darken) {
        case .failure(let msg):
            self.onConfirm(.failure(msg))
            return
        case .success(let rendered):
            let rgb = isSplash
                ? CruiseBackgroundUploader.rgb565Detailed(rendered, minNonBlack: CruiseBackgroundUploader.splashMinNonBlack)
                : CruiseBackgroundUploader.rgb565Detailed(rendered)
            switch rgb {
            case .success(let data): self.onConfirm(.success(data))
            case .failure(let msg): self.onConfirm(.failure(msg))
            }
        }
    }
}

// MARK: - T-081 内置背景选择器（独立 sheet）
// 工程 pbxproj 用显式文件列表，为免改工程配置，本视图与裁剪视图放同一文件。
// 交互：点缩略图 → 二次确认「替换背景？」→ 确认后回调 onSelect(Data)，
//       由 ContentView 关闭整个 sheet 并开始上传；进度仍由主界面 navi.bgUploadState 展示。
struct BuiltinBgPickerView: View {
    let onSelect: (Data) -> Void       // 已转码 RGB565 小端
    let onFailure: (String) -> Void

    @Environment(\.presentationMode) private var presentationMode
    @State private var selectedIndex: Int?  // 当前点选的缩略图序号 1...36（兼作高亮）
    @State private var showConfirm = false  // 弹窗开关与选中项分离，避免 binding 时序歧义

    private let columns = [GridItem(.adaptive(minimum: 84), spacing: 10)]

    var body: some View {
        NavigationView {
            ScrollView {
                LazyVGrid(columns: columns, spacing: 12) {
                    ForEach(1...36, id: \.self) { n in
                        if let img = UIImage(named: String(format: "BuiltinBg%02d", n)) {
                            Button {
                                self.selectedIndex = n
                                self.showConfirm = true
                            } label: {
                                VStack(spacing: 4) {
                                    Image(uiImage: img)
                                        .resizable().scaledToFill()
                                        .frame(width: 84, height: 84)
                                        .clipShape(RoundedRectangle(cornerRadius: 10))
                                        .overlay(
                                            RoundedRectangle(cornerRadius: 10)
                                                .stroke(self.selectedIndex == n ? AppTheme.accent : AppTheme.stroke,
                                                        lineWidth: self.selectedIndex == n ? 2 : 0.5)
                                        )
                                    Text("背景 \(n)")
                                        .font(.caption2)
                                        .foregroundColor(AppTheme.sub)
                                }
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
            }
            .navigationTitle("选择内置背景")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("关闭") {
                        self.selectedIndex = nil
                        self.presentationMode.wrappedValue.dismiss()
                    }
                }
            }
        }
        // 二次确认必须挂在 sheet 自己的视图上；放根 View 会被 sheet 盖住。
        .alert("替换背景？", isPresented: $showConfirm) {
            Button("取消", role: .cancel) { self.showConfirm = false }
            Button("替换") { self.upload(self.selectedIndex) }
        } message: {
            Text("将把「背景 \(self.selectedIndex ?? 0)」上传到圆屏，覆盖当前「我的背景」。")
        }
    }

    private func upload(_ n: Int?) {
        guard let n = n,
              let img = UIImage(named: String(format: "BuiltinBg%02d", n)),
              let rgb = CruiseBackgroundUploader.encodePreset(img) else {
            self.onFailure("内置背景转码失败，请重试")
            return
        }
        self.onSelect(rgb)
    }
}
