import Foundation
import UIKit

/// PLAN-063 / T-086：长按车速模拟（用户手动交互，与巡航状态无关）。
///
/// 与 BuiltinCruiseSimulator（T-074 内置梯形波、绑在巡航上）区别：
/// - 只在「未导航、未巡航、圆屏已认证」时可按下；
/// - 按住持续加速到上限，松手自然滑行回落，速度到 0 自动结束；
/// - 独立闸门 NaviBridge.speedSimActive 切断真实遥测，回落归零后自动恢复。
///
/// 加速/回落斜率：约 3s 到 200km/h、约 8s 从 200 回落到 0（用户确认的中速手感）。
/// 只发 `#v`（与 T-074 同一 BLE 通道），不进巡航、不构造假定位、不写轨迹。
final class SpeedSimulator {
    static let shared = SpeedSimulator()

    private static let maxKmh = 200.0
    private static let accelPerSec = maxKmh / 3.0     // ≈66.7 km/h/s
    private static let decelPerSec = maxKmh / 8.0     // =25 km/h/s
    private static let tickInterval: TimeInterval = 0.05

    private enum Phase { case idle, accel, coast }

    private var timer: Timer?
    private var phase: Phase = .idle
    private var kmh = 0.0
    private var lastTick = 0.0
    private var lastV = ""
    private var bgObserver: NSObjectProtocol?            // 必须强持有 token，否则 ARC 释放后通知收不到

    private init() {
        // 进后台即取消：Timer 会被系统挂起，否则速度会卡在中间值、闸门一直关着。
        bgObserver = NotificationCenter.default.addObserver(
            forName: UIApplication.didEnterBackgroundNotification,
            object: nil, queue: .main
        ) { [weak self] _ in self?.cancel() }
    }

    /// 按下：首次按下从 0 起加速并开闸门；滑行中再按下则从当前速度继续加速（不跳回 0）。
    func press() {
        guard BleLink.shared.isReady else { return }
        let n = NaviBridge.shared
        guard !n.cruiseLocalSim, !n.cruiseSimulating, !n.cruising,
              !n.navigating, !NavigationCoordinator.shared.navigationActive else { return }

        if timer == nil {
            kmh = 0
            n.speedSimActive = true                       // 先关闸门，再发首帧
            timer = Timer.scheduledTimer(withTimeInterval: Self.tickInterval, repeats: true) { [weak self] _ in self?.tick() }
        }
        lastTick = ProcessInfo.processInfo.systemUptime   // 首次按下 / 滑行中再按都重置 dt 基准，避免跳变
        phase = .accel
        tick()
    }

    /// 松手：切换到滑行回落；若已到 0 直接收尾。
    func release() {
        guard timer != nil, phase == .accel else { return }
        phase = .coast
        lastTick = ProcessInfo.processInfo.systemUptime   // 重置 dt 基准，避免松手瞬间跳变
        if kmh <= 0 { finish() }
    }

    /// 强制取消（进后台 / 与巡航模拟互斥）：立即恢复真实遥测。
    func cancel() {
        guard timer != nil || NaviBridge.shared.speedSimActive else { return }
        finish()
    }

    private func tick() {
        guard timer != nil, phase != .idle else { return }
        // 模拟进行中若进入了导航/巡航（按钮虽已置灰，但 timer 还在跑），立即收尾恢复真实遥测，
        // 避免模拟 #v 与导航侧 #v 打架。双重保险，不依赖外部调用 cancel。
        let n = NaviBridge.shared
        if n.cruiseLocalSim || n.cruiseSimulating || n.cruising || n.navigating
            || NavigationCoordinator.shared.navigationActive {
            cancel()
            return
        }
        let now = ProcessInfo.processInfo.systemUptime
        let dt = min(0.2, max(0, now - lastTick))
        lastTick = now

        switch phase {
        case .accel: kmh = min(Self.maxKmh, kmh + Self.accelPerSec * dt)
        case .coast: kmh = max(0, kmh - Self.decelPerSec * dt)
        case .idle:  break
        }

        let v = Int(kmh.rounded())
        NaviBridge.shared.applyLocalSimSpeed(v)          // 同步 App 内 uiSpeed/speedKmhNow
        let msg = "#v,\(v)"
        if msg != lastV { lastV = msg; BleLink.shared.send(msg) }

        if phase == .coast && kmh <= 0 { finish() }
    }

    /// 回落归零：停 Timer、开闸门、补一帧真实数据（不等 1s 心跳）。
    private func finish() {
        timer?.invalidate(); timer = nil
        phase = .idle
        lastV = ""
        kmh = 0
        NaviBridge.shared.finishSpeedSim()
    }
}
