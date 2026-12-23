import SwiftUI
import UIKit

/// PLAN-024：圆屏远程日志。开启后设备按需推送已脱敏的日志环内容（含上次重启前 RTC tail），
/// 这里滚动显示并支持一键复制；关闭/断线后已显示内容保留，便于离线阅读。
struct RemoteLogView: View {
    @ObservedObject private var ble = BleLink.shared
    @State private var followTail = true
    @State private var copiedNotice = ""

    private var connected: Bool { ble.isReady && ble.verified }
    private var statusText: String {
        if !connected { return "未连接圆屏" }
        return ble.remoteLogEnabled ? "推送中" : "已连接 · 未开启"
    }
    private var statusColor: Color {
        if !connected { return AppTheme.sub }
        return ble.remoteLogEnabled ? AppTheme.accent : AppTheme.sub
    }

    var body: some View {
        GeometryReader { geo in
            ScrollViewReader { proxy in
                VStack(alignment: .leading, spacing: 12) {
                    CardView {
                        HStack {
                            Text("远程日志").foregroundColor(AppTheme.text).bold()
                            Spacer()
                            HStack(spacing: 5) {
                                Circle().fill(statusColor).frame(width: 7, height: 7)
                                Text(statusText).font(.caption).foregroundColor(statusColor)
                            }
                        }
                        Toggle("开启日志推送", isOn: Binding(
                            get: { ble.remoteLogWanted },
                            set: { ble.setRemoteLog($0) }
                        ))
                        .tint(AppTheme.accent)
                        .disabled(!connected && !ble.remoteLogWanted)
                        Text("开启后圆屏会先补发最近约 200 行历史，再实时追加；内容已脱敏，仅配对设备可开启。")
                            .font(.caption2).foregroundColor(AppTheme.sub)
                        Text("已收 \(ble.remoteLogLines.count) 行 · \(formatBytes(ble.remoteLogBytes))（最多保留 2000 行）")
                            .font(.caption2).foregroundColor(AppTheme.sub)
                    }

                    HStack(spacing: 10) {
                        Button {
                            UIPasteboard.general.string = ble.remoteLogLines.joined(separator: "\n")
                            copiedNotice = "已复制 \(ble.remoteLogLines.count) 行日志"
                            DispatchQueue.main.asyncAfter(deadline: .now() + 2) { copiedNotice = "" }
                        } label: {
                            Label("一键复制", systemImage: "doc.on.doc")
                                .frame(maxWidth: .infinity)
                        }
                        .buttonStyle(.borderedProminent)
                        .tint(AppTheme.accent)
                        .disabled(ble.remoteLogLines.isEmpty)

                        Button {
                            ble.clearRemoteLog()
                            followTail = true
                        } label: {
                            Label("清空", systemImage: "trash")
                        }
                        .buttonStyle(.bordered)
                        .disabled(ble.remoteLogLines.isEmpty)
                    }

                    if !copiedNotice.isEmpty {
                        Text(copiedNotice).font(.caption).foregroundColor(AppTheme.accent)
                    }

                    CardView {
                        HStack {
                            Text("设备日志").font(.caption).foregroundColor(AppTheme.sub)
                            Spacer()
                            Button(followTail ? "暂停滚动" : "回到底部") {
                                followTail.toggle()
                                if followTail, let last = ble.remoteLogLines.indices.last {
                                    withAnimation(.none) { proxy.scrollTo(last, anchor: .bottom) }
                                }
                            }
                            .font(.caption)
                        }
                        ScrollView {
                            LazyVStack(alignment: .leading, spacing: 2) {
                                ForEach(Array(ble.remoteLogLines.enumerated()), id: \.offset) { idx, line in
                                    Text(line)
                                        .font(.system(size: 11, design: .monospaced))
                                        .foregroundColor(AppTheme.text)
                                        .frame(maxWidth: .infinity, alignment: .leading)
                                        .textSelection(.enabled)
                                        .id(idx)
                                }
                            }
                        }
                        .frame(height: max(220, geo.size.height - 330))
                        .background(AppTheme.bg.opacity(0.5))
                        .cornerRadius(10)
                        .onChange(of: ble.remoteLogLines.count) { _ in
                            if followTail, let last = ble.remoteLogLines.indices.last {
                                withAnimation(.none) { proxy.scrollTo(last, anchor: .bottom) }
                            }
                        }
                        if ble.remoteLogLines.isEmpty {
                            Text("尚未收到日志。连接圆屏并打开上方开关后，这里会滚动显示设备日志。")
                                .font(.caption2).foregroundColor(AppTheme.sub)
                                .padding(.vertical, 8)
                        }
                    }
                }
                .padding(.horizontal, 16)
                .padding(.top, 12)
                .padding(.bottom, 16)
                .background(AppTheme.bg.ignoresSafeArea())
                .navigationBarHidden(false)
                .navigationTitle("远程日志")
                .navigationBarTitleDisplayMode(.inline)
                .background(InteractivePopEnabler())
            }
        }
    }

    private func formatBytes(_ n: Int) -> String {
        if n < 1024 { return "\(n) B" }
        return String(format: "%.1f KB", Double(n) / 1024.0)
    }
}
