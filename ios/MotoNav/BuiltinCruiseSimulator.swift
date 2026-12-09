import Foundation

/// PLAN-052 / T-074：内置巡航模拟（数据完全内置，不依赖路线/高德/手机定位）。
///
/// 与 PLAN-036 的 CruiseSimulator 区别：
/// - 不沿已规划路线推进、不构造假 CLLocation、不写轨迹、不抓地图；
/// - 直接按固定节律组 BLE 命令（#v/#k/#CN/#CW/#JL）发给圆屏；
/// - 无自动停止条件，只有手动 stop() 才停（T-074 决策）。
///
/// 模拟期间由 NaviBridge.cruiseLocalSim 闸门切断真实回调（含 TelemetryReporter 心跳），
/// 停止时由 NaviBridge.stopCruiseLocalSim() 立即补一帧真实数据。
final class BuiltinCruiseSimulator {
    static let shared = BuiltinCruiseSimulator()

    private static let limit = 80
    private static let roads = ["深南大道", "人民路", "建设路"]
    private static let warnings = ["前方学校 300米", "前方急弯 200米", "前方测速 500米"]
    private static let cycle: TimeInterval = 60     // 速度波形总周期（秒）

    private var timer: Timer?
    private var elapsed = 0.0                       // 模拟时长（秒）
    private var lastTick = 0.0
    private var distM = 0.0                         // 累计模拟里程（米）
    private var camDist = 900.0                     // 虚拟测速点剩余距离
    private var camHold = 0.0                       // 测速点走完后的静默时间
    private var lastV = "", lastK = "", lastJL = ""
    private var lastRoadIdx = -1, lastWarnIdx = -1
    private(set) var running = false

    private init() {}

    func start() {
        stop()
        elapsed = 0
        lastTick = ProcessInfo.processInfo.systemUptime
        distM = 0
        camDist = 900
        camHold = 0
        lastV = ""; lastK = ""; lastJL = ""
        lastRoadIdx = -1; lastWarnIdx = -1
        running = true
        tick()                                      // 立即发首帧，不等 0.3s
        timer = Timer.scheduledTimer(withTimeInterval: 0.3, repeats: true) { [weak self] _ in self?.tick() }
    }

    func stop() {
        timer?.invalidate(); timer = nil
        running = false
    }

    /// 平滑梯形波：0→120 匀加速 25s，120→60 减速 15s，60→0 减速 15s，停 5s，循环。
    private func speed(at t: Double) -> Int {
        let p = t.truncatingRemainder(dividingBy: Self.cycle)
        switch p {
        case 0..<25:   return Int((120.0 * p / 25.0).rounded())
        case 25..<40:  return Int((120.0 - 60.0 * (p - 25.0) / 15.0).rounded())
        case 40..<55:  return Int((60.0 - 60.0 * (p - 40.0) / 15.0).rounded())
        default:       return 0
        }
    }

    private func tick() {
        guard running else { return }
        let now = ProcessInfo.processInfo.systemUptime
        let dt = min(1.0, max(0, now - lastTick))
        lastTick = now
        elapsed += dt

        let kmh = speed(at: elapsed)
        let stepM = Double(kmh) / 3.6 * dt
        distM += stepM
        NaviBridge.shared.applyLocalSimSpeed(kmh)   // 同步 App 内 uiSpeed/speedKmhNow

        // 速度：变化即发（0 停留时靠去重避免刷屏）
        let v = "#v,\(kmh)"
        if v != lastV { lastV = v; BleLink.shared.send(v) }

        // 测速点：限速 80，900m 按当前速度递减，10m 取整去重；走完停 10s 再从 900 开始
        if camDist > 0 {
            camDist = max(0, camDist - stepM)
            let k = "#k,\(Self.limit),\(Int((camDist + 5) / 10) * 10)"
            if k != lastK { lastK = k; BleLink.shared.send(k) }
        } else {
            camHold += dt
            if camHold >= 10 { camHold = 0; camDist = 900; lastK = "" }
        }

        // 路名：每 20s 轮换一条
        let roadIdx = Int(elapsed / 20) % Self.roads.count
        if roadIdx != lastRoadIdx {
            lastRoadIdx = roadIdx
            BleLink.shared.send("#CN," + Self.roads[roadIdx])
        }

        // 预警：每 12s 轮换一条
        let warnIdx = Int(elapsed / 12) % Self.warnings.count
        if warnIdx != lastWarnIdx {
            lastWarnIdx = warnIdx
            BleLink.shared.send("#CW," + Self.warnings[warnIdx])
        }

        // 里程 / 时长：秒级去重
        let jl = "#JL,\(Int(distM)),\(Int(elapsed))"
        if jl != lastJL { lastJL = jl; BleLink.shared.send(jl) }

        NaviBridge.shared.cruiseRaw = "内置模拟：\(kmh) km/h · 限速\(Self.limit) · \(Int(distM))m"
    }
}
