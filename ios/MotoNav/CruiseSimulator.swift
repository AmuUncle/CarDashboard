import Foundation
import CoreLocation

/// PLAN-036 模拟巡航：沿一条已规划的真实路线（MotorRoute）推进，喂给 NaviBridge.onCruiseLocation，
/// 让圆屏巡航仪表在手机上不移动就能跑完整链路。
///
/// 数据源分工：
/// - 车速 / 位置 / 道路名：构造 WGS-84 假 CLLocation → onCruiseLocation（内部带出 #v / #CN）
/// - 预警 / 限速 / 里程：高德巡航回调不可注入，直接组 #CW / #k / #JL 命令
///
/// 不 attach 高德引擎、不写轨迹、不抓地图、不碰 NaviBridge 的真实状态变量。
final class CruiseSimulator {
    static let shared = CruiseSimulator()

    /// 假限速：机动车档 100/120 车速超过它 → 圆屏画超速红环
    static let limit = 80
    private static let warnings = ["前方学校 300米", "前方急弯 200米", "前方测速 500米"]

    private var timer: Timer?
    private var route: MotorRoute?
    private var shape: RouteShape?
    private var progress = 0.0          // 沿路线的累计米数（米）
    private var elapsed = 0.0           // 模拟时长（秒）
    private var lastTick = 0.0
    private var camAt = 0.0             // 虚拟测速点里程（路线 60% 处）
    private var camCleared = false
    private var lastCamCmd = ""
    private var lastJL = ""
    private var lastWarn = ""
    private var lastWarnAt = 0.0
    private var warnIdx = 0
    private(set) var running = false
    private var speedKmh = 60

    func start(_ route: MotorRoute, speedKmh: Int) {
        stop()
        guard route.points.count >= 2, route.cum.count == route.points.count,
              let total = route.cum.last, total > 0 else { return }
        self.route = route
        self.shape = RouteShape(points: route.points)
        self.speedKmh = max(1, speedKmh)
        self.progress = 0
        self.elapsed = 0
        self.lastTick = ProcessInfo.processInfo.systemUptime
        self.camAt = total * 0.6
        self.camCleared = false
        self.lastCamCmd = ""; self.lastJL = ""; self.lastWarn = ""
        self.lastWarnAt = 0; self.warnIdx = 0
        self.running = true
        timer = Timer.scheduledTimer(withTimeInterval: 0.3, repeats: true) { [weak self] _ in self?.tick() }
    }

    func stop() {
        timer?.invalidate(); timer = nil
        running = false
        route = nil; shape = nil
    }

    private func tick() {
        guard running, let shape = shape, let route = route, let total = route.cum.last else { return }
        let now = ProcessInfo.processInfo.systemUptime
        let dt = min(1.0, max(0, now - lastTick))
        lastTick = now
        elapsed += dt

        let step = Double(speedKmh) / 3.6 * dt
        if progress >= total {
            NaviBridge.shared.cruiseRaw = "模拟巡航：已到终点 \(Int(total))m，可点结束巡航"
            return
        }
        progress = min(total, progress + step)

        // 折线上插值取当前点与航向；路线点是 GCJ-02，喂 onCruiseLocation 前先反转换到 WGS-84
        let p = shape.at(progress)
        let prev = shape.at(max(0, progress - max(step, 1)))
        let heading = RouteShape.bearing(prev, p)
        let w = MapGeo.gcjToWgs(p.lat, p.lng)
        let loc = CLLocation(coordinate: CLLocationCoordinate2D(latitude: w.lat, longitude: w.lng),
                             altitude: 0,
                             horizontalAccuracy: 10,      // onCruiseLocation 要求 0~100，否则丢弃
                             verticalAccuracy: 10,
                             course: heading,
                             speed: Double(speedKmh) / 3.6, // m/s，固件 ×3.6 还原 km/h
                             timestamp: Date())
        // feedMap:false：精简巡航仪表不显示地图，模拟时不抓图、不发地图块
        NaviBridge.shared.onCruiseLocation(loc, feedMap: false)

        // 里程 / 时长（elapsed 每 0.3s 累加 → 实际每整数秒发一次）
        let jl = "#JL,\(Int(progress)),\(Int(elapsed))"
        if jl != lastJL { lastJL = jl; BleLink.shared.send(jl) }

        // 虚拟测速点：#k 距离按 10m 取整去重，经过后发一次 #k 清除
        let dist = Int(max(0, camAt - progress))
        if dist > 0 {
            let rounded = (dist + 5) / 10 * 10
            let cmd = "#k,\(Self.limit),\(rounded)"
            if cmd != lastCamCmd { lastCamCmd = cmd; BleLink.shared.send(cmd) }
        } else if !camCleared {
            camCleared = true; lastCamCmd = "#k"; BleLink.shared.send("#k")
        }

        // 前方预警：每 8 秒轮换一条
        if elapsed - lastWarnAt >= 8 {
            lastWarnAt = elapsed
            let cmd = "#CW," + Self.warnings[warnIdx % Self.warnings.count]
            warnIdx += 1
            if cmd != lastWarn { lastWarn = cmd; BleLink.shared.send(cmd) }
        }

        NaviBridge.shared.cruiseRaw = "模拟巡航：\(Int(progress))/\(Int(total))m · \(speedKmh)km/h · 限速\(Self.limit)"
    }
}
