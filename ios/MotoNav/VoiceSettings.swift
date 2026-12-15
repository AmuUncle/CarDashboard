import SwiftUI
import Combine

/// T-126 语音灵敏度设置：唤醒阈值 / 命令阈值 / 麦克风增益。
/// 权威值在设备 NVS（Preferences），App 只做展示与下发；进页面时用 #VP? 拉取。
/// 设备 ACK 格式：VP,wake,x,cmd,y,gain,z（x=0 表示沿用模型默认阈值）。
final class VoiceSettings: ObservableObject {
    static let shared = VoiceSettings()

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
