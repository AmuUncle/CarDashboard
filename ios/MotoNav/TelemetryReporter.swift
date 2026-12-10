import Foundation
import CoreLocation
import UIKit

/// v0.15 GPS 遥测：连上圆屏后把 GPS 速度和 WGS84 位置推给固件。
///
/// 设计见 docs/plans/PLAN-011-gps-telemetry.md：
/// - 速度走既有 `#v,kmh`（固件写 speedKmh/speedAt，速度表盘与地图 HUD 共用）。
///   导航期导航侧只在变化时发，匀速会超时断流，这里用**同源**的导航速度补心跳，不引入第二套数字。
/// - 位置走新增 `#GPS,纬度e6,经度e6,航向,精度`（WGS84 原值，板子只存内存不显示）。
/// - 防抖 = 阈值 + 心跳：速度变化 ≥1km/h、位置移动 ≥5m 立即发；
///   都不变每 3s 补一次心跳（必须短于固件 DialSpeed/DialPocket 的 5s 超时，否则表盘掉 NO SPEED）。
/// - 定位失锁每 10s 发一次无效包（`#v,-1`），让固件明确回到 NO SPEED，而不是靠超时硬掉。
///
/// **两条驱动路径**（锁屏也要能推，见 PLAN-011 §11）：
/// - `handle(fix)`：定位回调驱动，后台/锁屏时靠它（后台 Timer 会被系统挂起）。
/// - `tick()`：前台 1Hz 心跳，覆盖"静止没有新 fix"的时段（停车等灯时表盘不该掉 NO SPEED）。
///
/// 只发 `sendOnce`：速度/位置是瞬态量，绝不能进 lastState 参与重连补发（会闪一下过期数字）。
final class TelemetryReporter {
    static let shared = TelemetryReporter()

    private let tickInterval: TimeInterval = 1
    private let speedStepKmh = 1
    private let speedHeartbeat: TimeInterval = 3
    private let posStepMeters: Double = 5
    private let posHeartbeat: TimeInterval = 3
    private let invalidHeartbeat: TimeInterval = 10
    /// 精度门槛：超过 50m 的定位不采信（高德导航侧用的是 100m，这里更严，因为表盘速度要稳）
    private let maxAccuracyMeters: Double = 50
    /// 定位新鲜度门槛：iOS 可能缓存很久以前的位置，超过 5s 不算数
    private let maxFixAge: TimeInterval = 5

    private var timer: Timer?
    private var lastKmh: Int?
    private var lastSpeedAt = -Double.infinity
    private var lastPos: CLLocationCoordinate2D?
    private var lastPosAt = -Double.infinity
    private var lastInvalidAt = -Double.infinity
    var running: Bool { timer != nil }

    private init() {}

    /// 导航期速度的所有者给出的当前值（与导航侧 `#v` 完全同源，避免两套数字打架）。
    /// 导航侧只在速度变化时发，匀速/停车会超过固件 5s 超时 —— 这里负责用同一个值补心跳。
    private var navigationKmh: Int? {
        if NaviBridge.shared.navigating || NaviBridge.shared.cruising { return NaviBridge.shared.uiSpeed }
        if RideBridge.shared.navigating { return RideBridge.shared.uiSpeed }
        if WebMotorSession.shared.running { return WebMotorSession.shared.speed }
        return nil
    }

    func start() {
        guard timer == nil else { return }
        LocationService.shared.setTelemetryActive(true)   // 百米省电精度下 speed 不可用，必须提精度
        // 延到下一轮 runloop 再发首帧：onLinkReady 里 isReady=true 之后紧跟着 queue.removeAll()
        // （补发状态前先清空），此刻入队会被清掉，白丢一帧。
        DispatchQueue.main.async { [weak self] in self?.tick() }
        let t = Timer(timeInterval: tickInterval, repeats: true) { [weak self] _ in self?.tick() }
        timer = t
        RunLoop.main.add(t, forMode: .common)   // .common：滚动/拖动期间也不停
    }

    func stop() {
        LocationService.shared.setTelemetryActive(false)  // 不连屏幕就没必要费 GPS
        timer?.invalidate()
        timer = nil
        lastKmh = nil
        lastSpeedAt = -Double.infinity
        lastPos = nil
        lastPosAt = -Double.infinity
        lastInvalidAt = -Double.infinity
    }

    /// PLAN-052：停止内置模拟后立即补一帧真实速度/位置，不等 1s 心跳。
    func forceTick() { tick() }

    /// 定位回调入口（`LocationService.didUpdateLocations` 调用）。
    /// 锁屏/后台 Timer 会被挂起，这是后台唯一能推的路径；后台定位频率本来就低，直接全发不去抖。
    func handle(_ fix: CLLocation) {
        guard BleLink.shared.isReady else { return }
        let background = UIApplication.shared.applicationState != .active
        evaluate(fix, now: Date().timeIntervalSince1970, force: background)
    }

    /// 前台心跳：只在"没有新 fix"（停车、等灯）时起作用，让板子别 5s 掉 NO SPEED。
    private func tick() {
        guard BleLink.shared.isReady else { return }
        let now = Date().timeIntervalSince1970
        guard let fix = LocationService.shared.location,
              fix.horizontalAccuracy >= 0, fix.horizontalAccuracy <= maxAccuracyMeters,
              abs(now - fix.timestamp.timeIntervalSince1970) <= maxFixAge else {
            sendInvalid(now)
            return
        }
        evaluate(fix, now: now, force: false)
    }

    /// 一条定位的发送评估：位置按移动/心跳，速度按阈值/心跳。
    /// `force` = 后台补发：跳过阈值判断，保证锁屏时低频定位也能持续喂数据。
    private func evaluate(_ fix: CLLocation, now: TimeInterval, force: Bool) {
        // PLAN-052 / PLAN-063：模拟期间真实 1Hz 心跳必须停——否则每秒 "#v,真实速度" 覆盖模拟值
        if NaviBridge.shared.cruiseLocalSim || NaviBridge.shared.speedSimActive { return }
        guard fix.horizontalAccuracy >= 0, fix.horizontalAccuracy <= maxAccuracyMeters,
              abs(now - fix.timestamp.timeIntervalSince1970) <= maxFixAge else { return }

        // speed < 0 表示这次定位没算出速度（刚定位/极低速），按 0 处理：显示 0 比显示 NO SPEED 更符合静止语义
        let kmh = fix.speed >= 0 ? max(0, Int((fix.speed * 3.6).rounded())) : 0
        let course = fix.course >= 0 ? Int(fix.course.rounded()) : -1
        let acc = Int(fix.horizontalAccuracy.rounded())

        // 位置：移动够远、心跳到点，或后台补发
        let moved = lastPos.map { distance($0, fix.coordinate) >= posStepMeters } ?? true
        if force || moved || now - lastPosAt >= posHeartbeat {
            lastPos = fix.coordinate
            lastPosAt = now
            let lat = Int((fix.coordinate.latitude * 1_000_000).rounded())
            let lon = Int((fix.coordinate.longitude * 1_000_000).rounded())
            BleLink.shared.sendOnce("#GPS,\(lat),\(lon),\(course),\(acc)")
        }

        // 速度：非导航期用 GPS 速度（阈值 + 心跳）；导航期只在导航侧断流时补发同源值，
        // 保证匀速/停车时表盘不会因为导航侧"只在变化时发"而掉成 NO SPEED。
        if let nav = navigationKmh {
            if force || now - lastSpeedAt >= speedHeartbeat {
                lastSpeedAt = now
                lastKmh = nav
                BleLink.shared.sendOnce("#v,\(nav)")
            }
        } else {
            let changed = lastKmh.map { abs(kmh - $0) >= speedStepKmh } ?? true
            if force || changed || now - lastSpeedAt >= speedHeartbeat {
                lastKmh = kmh
                lastSpeedAt = now
                BleLink.shared.sendOnce("#v,\(kmh)")
            }
        }
    }

    /// 定位不可用：10s 一次无效包。同时清掉防抖基准，恢复定位后第一帧必定发出。
    /// 导航中不动速度：导航侧有自己的定位源，GPS 抖一下不该把表盘打成 NO SPEED。
    private func sendInvalid(_ now: TimeInterval) {
        // PLAN-052 / PLAN-063：定位失效也不能在模拟期发 "#v,-1"，否则模拟速度会被清成 NO SPEED
        if NaviBridge.shared.cruiseLocalSim || NaviBridge.shared.speedSimActive { return }
        guard now - lastInvalidAt >= invalidHeartbeat else { return }
        lastInvalidAt = now
        BleLink.shared.sendOnce("#GPS,0,0,-1,-1")
        if navigationKmh == nil {
            BleLink.shared.sendOnce("#v,-1")
            lastKmh = -1
            lastSpeedAt = now
        }
        lastPos = nil
        lastPosAt = now
    }

    /// haversine，米。不依赖导航模块，避免为算距离把 NaviBridge 拉起来。
    private func distance(_ a: CLLocationCoordinate2D, _ b: CLLocationCoordinate2D) -> Double {
        let r = 6_371_000.0
        let rad = Double.pi / 180
        let dLat = (b.latitude - a.latitude) * rad
        let dLon = (b.longitude - a.longitude) * rad
        let h = sin(dLat / 2) * sin(dLat / 2)
            + cos(a.latitude * rad) * cos(b.latitude * rad) * sin(dLon / 2) * sin(dLon / 2)
        return 2 * r * asin(min(1, sqrt(max(0, h))))
    }
}
