import SwiftUI
import Combine

/// T-126 语音灵敏度设置：唤醒阈值 / 命令阈值 / 麦克风增益。
/// 权威值在设备 NVS（Preferences），App 只做展示与下发；进页面时用 #VP? 拉取。
/// 设备 ACK 格式：VP,wake,x,cmd,y,gain,z（x=0 表示沿用模型默认阈值）。
final class VoiceSettings: ObservableObject {
    static let shared = VoiceSettings()

    /// 恢复默认用的公开常量（wn9_nihaoxiaoxin_tts 的 90% 档阈值为 0.635；
    /// 设备回包 wake=0 表示“模型默认”，因此 UI 上仍显示「模型默认」）。
    static let defaultWake: Float = 0.635
    static let defaultCmd: Int = 30
    static let defaultGain: Float = 24

    @Published var wake: Float = 0            // 0 = 模型默认（未持久化过）
    @Published var cmd: Int = 30              // 1..99，越小越灵敏
    @Published var gain: Float = 24           // 0..48 dB，越大越灵敏
    @Published var lastError: String = ""

    private var connected: Bool { BleLink.shared.isReady && BleLink.shared.verified }

    /// 进入设置页时拉取设备当前值（NVS 权威）。
    func request() {
        guard connected else { return }
        BleLink.shared.send("#VP?")
    }

    /// T-136：恢复出厂默认。必须走单条 #VP,RST —— BLE 对同 key(#VP) 的连发会只保留最后一条，
    /// 分三条 wake/cmd/gain 下发并不可靠。固件清 NVS 后回 ACK，UI 以 ACK 为准刷新。
    func resetToDefaults() {
        guard connected else { return }
        wake = 0                              // 设备 ACK 会是 0=模型默认（wn9 90% 档=0.635）
        cmd = Self.defaultCmd
        gain = Self.defaultGain
        lastError = ""
        // MultiNet 运行时阈值有下限（实测约 37%），低于下限底层返回 -1，
        // 固件的 #VP,RST 会清 NVS 后重启，用 CONFIG_VP_MN_THRESHOLD 重建。
        // 先清掉重连补发缓存，否则重连后旧 #VP 会把刚恢复的默认值覆盖。
        BleLink.shared.discardVoiceSettingsCommands()
        BleLink.shared.sendOnce("#VP,RST")   // 一次性动作：重连后不重放，避免再次清掉用户设置
    }

    /// 解析设备回包：VP,wake,0.5500,cmd,20,gain,30.0
    func reply(_ p: [String]) {
        guard p.count >= 7, p[0] == "VP", p[1] == "wake",
              p[3] == "cmd", p[5] == "gain",
              let w = Float(p[2]), let c = Int(p[4]),
              let g = Float(p[6]) else { return }
        wake = w
        cmd = c
        gain = g
    }

    func setWake(_ v: Float) {
        let x = min(0.9999, max(0.40, v))
        wake = x
        if connected { BleLink.shared.send(String(format: "#VP,wake,%.4f", x)) }
    }

    func setCmd(_ v: Int) {
        let x = min(99, max(1, v))
        cmd = x
        if connected { BleLink.shared.send("#VP,cmd,\(x)") }
    }

    func setGain(_ v: Float) {
        let x = min(48, max(0, v))
        gain = x
        if connected { BleLink.shared.send(String(format: "#VP,gain,%.1f", x)) }
    }
}
