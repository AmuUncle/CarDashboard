import Foundation
import ObjectiveC
import CoreLocation
import UIKit

/// 版本：跟随 App 版本（见 Config.swift）
///
/// 高德导航 ↔ 圆屏：
/// - 规划路线、开始 / 停止导航（实时 GPS 或模拟）
/// - 高德每秒给一次导航信息：转向图标、到路口的距离、路名、剩余里程和时间 → 按安卓版同样的格式发给圆屏
/// - 两次导航信息之间按车速推算距离（每 0.2 秒），圆屏上的数字和进度环走得更顺
/// - 车速、电子眼限速、播报文字（交给 Speech 念，播报时压低音乐）
/// - iOS v0.2 和安卓版对齐：
///   · 路口实际转弯角度 "L,153,-128"（第三个数：负数向左、正数向右），按路线形状算
///   · 车道 "#j,…"（扩展码 "#J,…"）；前方红绿灯距离 "#g,米"（300 米内）
///   · 测速牌按车速提前提醒（500~1000 米），按位置跟踪到经过为止；前方 1 公里电子眼画在小地图上 "#c,…"
///   · 小地图：位置 "#p"、路线和路上红绿灯（MapFeeder）、路况颜色 "#u"
///   · GPS 信号弱 "#x"、更快路线 "#h"（导航画面上可以一键切换）、拥堵重算也显示“重新规划中”
/// - iOS v0.3：
///   · 一次规划最多 3 条路线（躲避拥堵），可选“不走高速”，界面上对比后选一条
///   · 按导入的高德分享路线规划（沿路挑途经点，见 AmapShare.swift），偏航后按原路线回去（ShareGuide）
///   · 巡航模式（不设目的地）：高德“智能巡航”提醒电子眼和道路安全设施，"#z,1/0"，小地图照常显示
/// - iOS v0.4：途经点（最多 3 个，按顺序经过，比如先去加油站）
/// - iOS v0.5.2：打开高德多路线导航模式（途中才会推荐更快的路线）；到达后圆屏显示“已到达”4 秒再清屏回到待机
/// - iOS v0.6：规划失败自动重试一次 + 可点“重新规划”；模拟导航暂停 / 调速；首页剩余里程；
///   导航中也把前方 1 公里的道路安全设施（急弯、事故多发、落石、村庄…，来自高德路线数据）画在小地图上
extension RoutePreference {
    /// 高德驾车算路策略：multiple = true 返回多路线，按所选偏好（默认 → 高德默认策略 10、躲避拥堵 12、
    /// 不走高速 13、不走收费 14、高速优先 19）；multiple = false 为单路线（分享路线沿用原路线，不躲拥堵）。
    func drivingStrategy(multiple: Bool) -> AMapNaviDrivingStrategy {
        ConvertDrivingPreferenceToDrivingStrategy(multiple, multiple && usesAvoidCongestion,
                                                  usesAvoidHighway, usesAvoidCost, prefersHighway)
    }
}

final class NaviBridge: NSObject, ObservableObject {
    static let shared = NaviBridge()

    @Published var calculating = false
    @Published var routeReady = false
    @Published var navigating = false
    @Published var info = "（还没开始导航）"
    @Published var routeSummary = ""
    // 给界面看
    @Published var uiDir = ""
    @Published var uiDist = -1
    @Published var uiSpeed = 0
    @Published var uiRoad = ""
    @Published var uiSuggestMin = 0                 // 更快路线能省几分钟（0 = 没有）
    @Published var uiRemainM = 0                    // iOS v0.6 剩余里程（米）、剩余时间（秒），首页显示
    @Published var uiRemainS = 0
    @Published var planFailed = false               // iOS v0.6 规划失败 / 超时：界面上显示“重新规划”
    // iOS v0.6 模拟导航：暂停 / 继续、机动车档位 60 → 100 → 120 循环（NavigationSpeed 统一策略）
    @Published private(set) var emulating = false
    @Published private(set) var emuPaused = false
    @Published private(set) var emuSpeed = NavigationSpeed.motorDefault
    @Published var preferredSimulationSpeed = NavigationSpeed.motorDefault
    // 调试信息
    @Published var laneRaw = "（还没收到车道信息）"
    @Published private(set) var uiLaneImage: UIImage?
    @Published private(set) var uiCrossImage: UIImage?
    @Published var camRaw = "（还没收到电子眼信息）"
    @Published var extraInfo = ""
    @Published var showArrived = false              // 刚到达目的地（手机和圆屏显示“已到达”4 秒）
    private var arriveSeq = 0
    // iOS v0.3 选路线
    struct RouteOption: Identifiable {
        let id: Int                                 // 高德的路线编号
        let label: String
        let timeS: Int, length: Int, lights: Int, toll: Int
        let coords: [CLLocationCoordinate2D]
    }
    @Published var routeOptions: [RouteOption] = []
    @Published var selectedRouteID = -1
    @Published var shareMatch = ""                  // 和分享路线的吻合程度
    @Published private(set) var shareRoute: AmapShare.Route?
    struct Via { let name: String; let lat: Double; let lng: Double }
    @Published private(set) var vias: [Via] = []     // iOS v0.4 途经点（分享的路线自带途经点，不用这个）
    var destCoord: CLLocationCoordinate2D? { destLat.isNaN ? nil : CLLocationCoordinate2D(latitude: destLat, longitude: destLng) }
    private var destLat = Double.nan, destLng = Double.nan
    private var planOrigin: (lat: Double, lng: Double)?
    private var planSeq = 0
    private var lastRouteDoneAt = Date.distantPast
    // iOS v0.3 巡航
    @Published var cruising = false
    @Published var cruiseRaw = "（还没收到巡航数据）"
    // PLAN-036 模拟巡航标记（区分真实巡航，供 UI 显示与结束逻辑区分）
    @Published var cruiseSimulating = false
    // PLAN-052 / T-074：内置模拟中——统一闸门，切断 6 类真实数据回调
    @Published var cruiseLocalSim = false
    // PLAN-063 / T-086：长按车速模拟中——独立闸门，切断真实遥测 #v/#GPS；归零后自动恢复
    @Published var speedSimActive = false

    // PLAN-046 巡航界面控制状态：背景套系/布局，UserDefaults 记忆，ACK/查询回包校正。
    // 用 object(forKey:) 区分「没存过」与「存了 0」，避免 0 被误判成缺省。
    @Published var cruiseBgStyle: Int = {
        let d = UserDefaults.standard
        return d.object(forKey: "cruise_bg_style") == nil ? 0 : d.integer(forKey: "cruise_bg_style")
    }()
    @Published var cruiseBgCount = 3                 // PLAN-048：默认 3（含用户上传套）；固件 #BG? 回包校正
    @Published var cruiseLayout: Int = {
        let d = UserDefaults.standard
        return d.object(forKey: "cruise_layout") == nil ? 1 : d.integer(forKey: "cruise_layout")
    }()

    // PLAN-068 自动关机档位：0=永不，其余为秒。固件 NVS 为权威值，ACK/查询回包校正本地缓存。
    static let autoPowerOffOptions = [0, 300, 900, 1800, 3600, 10800]
    @Published private(set) var autoPowerOffSec: Int = {
        let d = UserDefaults.standard
        return d.object(forKey: "auto_power_off_sec") == nil ? 0 : d.integer(forKey: "auto_power_off_sec")
    }()

    // PLAN-075 屏保配置：开关默认开启、闲时档位默认 60s。固件 NVS 权威，ACK/查询回包校正本地缓存。
    static let ssIdleOptions = [30, 60, 120, 300, 600]
    @Published private(set) var ssEnabled: Bool = {
        let d = UserDefaults.standard
        return d.object(forKey: "ss_enabled") == nil ? true : d.bool(forKey: "ss_enabled")
    }()
    @Published private(set) var ssIdleSec: Int = {
        let d = UserDefaults.standard
        return d.object(forKey: "ss_idle_sec") == nil ? 60 : d.integer(forKey: "ss_idle_sec")
    }()

    private var manager: AMapNaviDriveManager { AMapNaviDriveManager.sharedInstance() }
    private var attached = false
    private let arrival = ArrivalPolicy()
    private var sessionCallbacks: NaviSessionCallbacks?

    // Each SDK delegate captures its own generation. Queued or retained old delegates
    // cannot finish, restart, or publish guidance for a newer trip.
    private func installCallbacks() {
        let m = manager
        if let old = sessionCallbacks?.asRepresentative { m.removeDataRepresentative(old) }
        m.delegate = nil
        let callbacks = NaviSessionCallbacks(bridge: self, token: arrival.generation)
        sessionCallbacks = callbacks
        m.delegate = callbacks.asDelegate
        if let r = callbacks.asRepresentative { m.addDataRepresentative(r) }
    }

    func acceptsCallback(_ token: UInt64) -> Bool { arrival.acceptsCallbacks(token) }
    func performCallback(_ token: UInt64, _ body: (NaviBridge) -> Void) {
        dispatchPrecondition(condition: .onQueue(.main))
        guard arrival.acceptsCallbacks(token) else { return }
        body(self)
    }

    private func invalidateArrival() {
        arriveSeq += 1
        showArrived = false
    }

    private static let TICK = 0.2                   // 推算频率：每秒 5 次
    private static let MAX_PREDICT = 1.2            // 超过 1.2 秒没新数据就不再推算，减少急停时的误差
    private static let CAMERA_TIMEOUT = 90.0        // 90 秒没有任何更新就不再显示测速牌
    private static let LIGHT_SHOW_M = 300           // 红绿灯 300 米以内才在圆屏上显示
    /// PLAN-038 进度条路况桶数：整条路线按里程等分，每桶一个 '0'..'3' 字符经 "#U,<hex>" 下发；
    /// 与固件 FIG_GUIDANCE_JAM_N 一致（96 桶）。
    static let jamBuckets = 96

    // 推算用
    private var curDir = ""
    private var curAngle: Int?                       // 当前路口的实际转弯角度（度），算不出来时为 nil
    private var angleKey = ""
    private var lastRouteKey = ""                    // 已发给小地图的路线
    private var baseDist = 0
    private var baseAt = Date()
    private var speedMps = 0.0
    private var speedKmhNow = 0
    private var shownDir = ""
    private var shownDist = -1
    private var lastSent = ""
    private var tick: Timer?
    private var lastRoadText = ""
    private var lastBottomText = ""
    private var tripMeters = 0.0, tripMaxKmh = 0, tripStarted = Date()
    private var tripPosition: (lat: Double,lng: Double)?
    private var lastTrip = ""
    private var lastNA = ""
    private var cachedRouteLength = -1 // 高德 routeLength 缓存：naviRoute 瞬时为 nil 时仍能发全 #NA 第 5 段
    private var lastSpeedMsg = ""
    private var rerouting = false
    private var myLat = Double.nan, myLng = Double.nan
    // PLAN-034 巡航精简仪表：道路名逆地理编码节流 + 预警文本去重
    // CLGeocoder 没有取消 API：用 token 让 resetState 之后的旧回调自动失效，避免污染下一次巡航
    private var cruiseGeo = CLGeocoder()
    private var cruiseGeocodeToken: UInt64 = 0
    private var lastGeoAt = Date.distantPast
    private var lastGeoLat = Double.nan, lastGeoLng = Double.nan
    private var lastCruiseRoadMsg = ""
    private var lastCruiseWarnMsg = ""
    private var lastCruiseJLMsg = ""
    var lastLocation: CLLocation? {
        guard (navigating && !emulating) || cruising, myLat.isFinite, myLng.isFinite else { return nil }
        return CLLocation(latitude: myLat, longitude: myLng)
    }
    // 红绿灯
    private var lightBase = -1                       // 最近一次算出的前方红绿灯距离（米，-1 = 没有）
    private var lightAt = Date()
    private var lastLightMsg = ""
    private var lastLightsToTurn = ""                // 到本次转向前经过的红绿灯数（#G，不含转向路口灯）
    private var lastLightsToTurnAt = Date.distantPast // #G 心跳重发节流（PLAN-031 双保险）
    // 测速（正在跟踪的测速点）
    private var lastCamMsg = ""
    private var lastCamAt = Date.distantPast
    private var camLimit = 0
    private var camLat = 0.0, camLng = 0.0
    private var camMinDist = Int.max
    private var lastCamMapMsg = ""
    /// 小地图上的一个电子眼 / 道路安全提示点
    struct MapPt { let x: Int, y: Int, spd: Int, icon: Int, dist: Int; var at = Date() }
    private var camPts: [MapPt] = []                 // 导航中的电子眼
    private var cruiseCamPts: [MapPt] = []           // 巡航中的电子眼
    private var facPts: [String: MapPt] = [:]        // 道路安全提示（按位置合并，20 秒没更新就去掉）
    private let cruiseIdle = CruiseIdleTimer()
    private var cruiseTick: Timer?
    private var cruiseHeading = 0.0
    // iOS v0.6 导航中的道路安全设施：路线上每个设施离路线起点多远（米）、位置、图标；当前前方 1 公里内的画在小地图上
    private var routeFacs: [(along: Double, lat: Double, lng: Double, icon: Int)] = []
    private var routeFacKey = ""
    private var navFacPts: [MapPt] = []
    // 车道、路况、GPS、更快路线
    private var lastLaneMsg = ""
    private var lastTrafficMsg = ""
    private var lastJamMsg = ""                      // PLAN-038：进度条路况桶 "#U" 去重
    private var lastTrafficAt = Date.distantPast
    private var gpsWeakSent = false
    private weak var suggestRoute: AMapNaviRoute?
    private var suggestTimer: Timer?
    private var tunnelRouteKey = ""
    private var tunnelPath: TunnelRoute?
    private var lastTunnelFix = Date.distantPast

    /// 测速提前提醒：按车速留出约 20 秒反应时间，最少 500 米，最多 1000 米
    private var cameraRange: Int { min(1000, max(500, Int(Double(speedKmhNow) / 3.6 * 20))) }

    /// iOS v0.7 填了（或换了）高德 key：导航模块在没有 key 时初始化过，不会自己换 key，
    /// 销毁重建一次，用新 key 重新初始化（导航、巡航中不动，等下次）。
    /// 引擎的销毁 / 创建统一走 NavigationCoordinator（互斥单例的所有权归它管）。
    func rebuildManager() {
        if navigating || cruising || NavigationCoordinator.shared.navigationActive { return }
        if attached {
            let m = manager
            arrival.cancel(arrival.generation)
            if let r = sessionCallbacks?.asRepresentative { m.removeDataRepresentative(r) }
            sessionCallbacks = nil
            m.delegate = nil
            attached = false
        }
        if let failure = NavigationCoordinator.shared.deactivateAll() {
            extraInfo = failure
            return
        }
        routeReady = false; routeOptions = []; selectedRouteID = -1
        if attach() {
            extraInfo = "已用新的高德 key 重新初始化导航"
        } else {
            extraInfo = NavigationCoordinator.shared.lastFailure ?? "导航模块没能重建，重启一次 App 新 key 就生效了"
        }
    }

    /// 认领驾车引擎（NavigationCoordinator 负责先按固定顺序销毁互斥的骑行引擎）。
    /// 返回 false = 引擎没能就绪，本次操作不得继续。
    @discardableResult
    func attach() -> Bool {
        if attached { return true }
        guard NavigationCoordinator.shared.activate(.drive) == nil else {
            extraInfo = NavigationCoordinator.shared.lastFailure ?? "驾车引擎没能就绪，请重试"
            return false
        }
        WebRouteMetadata.shared.stop()
        attached = true
        let m = manager
        // Runtime protocol registration lives on the per-session callback relay.
        arrival.preparePlan()
        installCallbacks()
        m.allowsBackgroundLocationUpdates = true
        m.pausesLocationUpdatesAutomatically = false
        m.isUseInternalTTS = false              // 高德自己的播报关掉，文字交给我们念（播报时压低音乐）
        // 多路线导航模式：导航途中高德才会推荐更快的路线（onSuggestChangeMainNaviRoute）。
        // 要在算路前设置；还要求多路线策略、没有途经点、起终点直线 80 公里以内，否则高德自动按单路线导航
        m.setMultipleRouteNaviMode(true)
        m.updateCameraInfo = true
        m.updateTrafficInfo = true
        return true
    }

    /// 算路前把本次车牌交给高德（AMapNaviVehicleInfo）：开启限行且有用车时才设置，否则传 nil 清空。
    /// 高德要求必须在算路前设置（setVehicleInfo）才会按车牌规避限行；网页兼容路线不支持车牌。
    func applyPlanPlate(to m: AMapNaviDriveManager) {
        if let p = Settings.shared.activePlatePayload {
            let info = AMapNaviVehicleInfo()
            info.vehicleId = p.vehicleId          // 高德示例「京H1N11」：不带「·」的纯字符
            info.type = p.type                    // 0 燃油 / 2 纯电 / 4 插混 / 11 摩托
            info.isETARestriction = true          // 默认 YES；与车牌号同时具备才规避限行
            _ = m.setVehicleInfo(info)
        } else {
            _ = m.setVehicleInfo(nil)
        }
    }

    /// NavigationCoordinator 切换引擎时的第 1+2 步：先失效旧回调（会话代次），
    /// 再停止导航和相关任务。stopNavi 可能同步触发模拟结束回调，所以代次必须先失效。
    func stopForEngineSwitch() {
        planSeq += 1
        arrival.cancel(arrival.generation)
        invalidateArrival()
        tick?.invalidate(); tick = nil
        cruiseTick?.invalidate(); cruiseTick = nil
        cruiseIdle.stop()
        if cruising { endCruiseQuietly() }
        navigating = false
        emulating = false; emuPaused = false
        manager.stopNavi()
    }

    /// 第 3+4 步：解绑地图数据代表、delegate，释放持有的引用并清空规划状态。
    func unbindForEngineSwitch() {
        let m = manager
        if let r = sessionCallbacks?.asRepresentative { m.removeDataRepresentative(r) }
        sessionCallbacks = nil
        m.delegate = nil
        attached = false
        calculating = false; routeReady = false; planFailed = false
        routeOptions = []; selectedRouteID = -1; shareMatch = ""; routeSummary = ""
        destLat = .nan; destLng = .nan
        planOrigin = nil; shareRoute = nil; vias = []
        MapFeeder.shared.onNaviEnd()
        info = "（还没开始导航）"
    }

    /// Relinquish planning callbacks while independent guidance reads static camera metadata.
    /// The next SDK plan calls attach() and installs a new arrival/callback generation.
    func releaseForWebMetadata() -> Bool {
        guard !navigating, !cruising, !RideBridge.shared.navigating else { return false }
        guard NavigationCoordinator.shared.activate(.drive) == nil else { return false }
        planSeq += 1; arrival.cancel(arrival.generation)
        if let callbacks=sessionCallbacks?.asRepresentative { manager.removeDataRepresentative(callbacks) }
        sessionCallbacks=nil;manager.delegate=nil;attached=false
        calculating=false;routeReady=false;routeOptions=[];selectedRouteID = -1
        return true
    }

    // MARK: - 路线和导航

    /// 现在的位置（高德坐标）：真实导航定位优先；模拟进度不作为手机当前位置。
    func myPosition() -> (lat: Double, lng: Double)? {
        if let l = lastLocation { return (l.coordinate.latitude, l.coordinate.longitude) }
        guard let l = LocationService.shared.location else { return nil }
        let g = MapGeo.wgsToGcj(l.coordinate.latitude, l.coordinate.longitude)
        return (g.lat, g.lng)
    }

    /// 规划去 (lat, lng)（高德坐标）的路线。share 不为 nil 时按导入的高德分享路线走（沿路挑途经点，只要一条）；
    /// 否则一次规划最多 3 条，按「路线选项」的路线偏好（默认同高德地图默认策略）。
    func plan(toLat lat: Double, lng: Double, share: AmapShare.Route? = nil,
              origin: MotorPoint? = nil, viaPoints: [Via] = []) {
        guard !navigating, !NavigationCoordinator.shared.navigationActive else { return }
        guard MotorRequest.valid(lat, lng), viaPoints.count <= 3,
              origin.map({ MotorRequest.valid($0.lat, $0.lng) }) ?? true,
              viaPoints.allSatisfy({ MotorRequest.valid($0.lat, $0.lng) }),
              share == nil || viaPoints.isEmpty else {
            if !cruising { clearPlan() }
            info = "起终点或途经点无效，请重新选择"; planFailed = true
            return
        }
        guard attach() else { calculating = false; planFailed = true; return }
        destLat = lat; destLng = lng
        planOrigin = origin.map { ($0.lat, $0.lng) }
        shareRoute = share
        vias = viaPoints
        replan()
    }

    /// 加一个途经点（最多 3 个），重新规划
    func addVia(name: String, lat: Double, lng: Double) {
        if vias.count >= 3 || shareRoute != nil { return }
        vias.append(Via(name: name, lat: lat, lng: lng))
        replan()
    }

    func replaceVias(_ points:[MotorPoint]) {
        guard !navigating,!cruising,shareRoute == nil,points.count<=3,
              points.allSatisfy({MotorRequest.valid($0.lat,$0.lng)}) else{return}
        vias=points.map{Via(name:$0.name,lat:$0.lat,lng:$0.lng)}
        replan()
    }

    func clearVias() {
        if vias.isEmpty { return }
        vias = []
        replan()
    }

    /// 不去这个目的地了（换目的地）
    func clearPlan() {
        if navigating { return }
        let holdingArrival = arrival.canClearArrival(arrival.generation)
        arrival.cancel(arrival.generation)
        if holdingArrival { manager.stopNavi() }
        invalidateArrival()
        MapFeeder.shared.onNaviEnd()
        planSeq += 1
        destLat = .nan; destLng = .nan
        planOrigin = nil
        shareRoute = nil; vias = []
        calculating = false; routeReady = false; planFailed = false
        routeOptions = []; selectedRouteID = -1; shareMatch = ""; routeSummary = ""
        info = "（还没开始导航）"
    }

    /// 按上次的目的地重新规划（比如切换了路线偏好）
    func replan(retry: Int = 1) {
        guard !destLat.isNaN, !navigating, !NavigationCoordinator.shared.navigationActive else { return }
        planFailed = false
        MapFeeder.shared.onNaviEnd()
        if cruising { stopCruise() }
        let holdingArrival = arrival.canClearArrival(arrival.generation)
        arrival.cancel(arrival.generation)
        if holdingArrival { manager.stopNavi() }
        arrival.preparePlan()
        invalidateArrival()
        installCallbacks()
        guard let end = AMapNaviPoint.location(withLatitude: CGFloat(destLat), longitude: CGFloat(destLng)) else { return }
        planSeq += 1
        calculating = true
        routeReady = false
        routeOptions = []; selectedRouteID = -1; shareMatch = ""
        let pref = Settings.shared.routePreference
        let me = planOrigin ?? myPosition()
        var wps: [AMapNaviPoint] = []
        let strategy: AMapNaviDrivingStrategy
        if let sr = shareRoute {
            wps = AmapShare.waypoints(sr, myLat: me?.lat ?? .nan, myLng: me?.lng ?? .nan)
                .compactMap { AMapNaviPoint.location(withLatitude: CGFloat($0.lat), longitude: CGFloat($0.lng)) }
            strategy = pref.drivingStrategy(multiple: false)   // 单路线、不躲拥堵，免得绕开原路线
            info = "正在按高德分享的路线规划（\(wps.count) 个途经点）…"
        } else {
            wps = vias.compactMap { AMapNaviPoint.location(withLatitude: CGFloat($0.lat), longitude: CGFloat($0.lng)) }
            strategy = pref.drivingStrategy(multiple: true)    // 多条路线，按「路线选项」偏好（默认 / 躲避拥堵 / 不走高速 / 不走收费 / 高速优先）
            info = vias.isEmpty ? "正在规划路线…" : "正在规划路线（途经 \(vias.count) 个地方）…"
        }
        let ok: Bool
        applyPlanPlate(to: manager)              // 本次车牌写入高德（未开启限行 / 本次不使用 → 清空）
        if let me = me, let start = AMapNaviPoint.location(withLatitude: CGFloat(me.lat), longitude: CGFloat(me.lng)) {
            ok = manager.calculateDriveRoute(withStart: [start], end: [end], wayPoints: wps, drivingStrategy: strategy)
        } else {
            ok = manager.calculateDriveRoute(withEnd: [end], wayPoints: wps, drivingStrategy: strategy)
        }
        let seq = planSeq
        if !ok {
            calculating = false
            if retry > 0 {                          // 导航引擎可能还没准备好：1.5 秒后自动再试一次（和安卓一样）
                info = "规划路线没能开始，马上自动再试一次…"
                DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { [weak self] in
                    guard let self = self, seq == self.planSeq else { return }
                    self.replan(retry: retry - 1)
                }
            } else {
                planFailed = true
                info = "规划路线没能开始（还没定位？检查定位权限和高德 key）"
            }
            return
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 20) { [weak self] in
            guard let self = self, seq == self.planSeq, self.calculating else { return }
            self.calculating = false
            self.planFailed = true
            self.info = "规划超时"
        }
    }

    /// 选一条路线（开始导航时用这条）
    func select(routeID: Int) {
        selectedRouteID = routeID
        _ = manager.selectNaviRoute(withRouteID: routeID)
        if let o = routeOptions.first(where: { $0.id == routeID }) {
            routeSummary = "\(NaviBridge.distText(o.length))，约 \(NaviBridge.durText(o.timeS))"
            MapFeeder.shared.prepareRoute(key: "selected-\(routeID)", coords: o.coords.map { (lat: $0.latitude, lng: $0.longitude) })
        }
        checkShareMatch()
    }

    static func distText(_ m: Int) -> String { m >= 1000 ? String(format: "%.1f 公里", Double(m) / 1000) : "\(m) 米" }
    static func durText(_ s: Int) -> String {
        let m = max(1, (s + 30) / 60)
        return m >= 60 ? "\(m / 60) 小时 \(m % 60) 分" : "\(m) 分钟"
    }

    /// 比较 SDK 算出的路线和分享的路线，结果写在 shareMatch
    private func checkShareMatch() {
        guard let sr = shareRoute, let o = routeOptions.first(where: { $0.id == selectedRouteID }) else { return }
        let me = myPosition()
        let sdk = o.coords.map { (lat: $0.latitude, lng: $0.longitude) }
        let seq = planSeq
        shareMatch = "正在比较和分享路线的吻合程度…"
        DispatchQueue.global(qos: .userInitiated).async {
            let r = AmapShare.match(sr, sdk: sdk, myLat: me?.lat ?? .nan, myLng: me?.lng ?? .nan)
            DispatchQueue.main.async {
                guard seq == self.planSeq else { return }
                let pct = Int(r.ratio * 100)
                self.shareMatch = pct >= 95 ? "✓ 和分享的路线吻合 \(pct)%"
                    : "⚠ 和分享的路线吻合 \(pct)%，约 \(NaviBridge.distText(r.bad)) 不一样（地图上橙色虚线是原路线）"
            }
        }
    }

    func start(emulate: Bool) {
        guard routeReady, !navigating, !NavigationCoordinator.shared.navigationActive else { return }
        guard attach() else { info = "导航没能开始：\(extraInfo)"; return }
        if cruising { endCruiseQuietly() }
        // Stop a previous arrival hold before attaching a new trip's callbacks.
        arrival.cancel(arrival.generation)
        manager.stopNavi()
        if selectedRouteID >= 0 { _ = manager.selectNaviRoute(withRouteID: selectedRouteID) }
        resetState()
        invalidateArrival()
        let token = arrival.begin(simulation: emulate)
        installCallbacks()
        navigating = true // Arm before start: SDK callbacks may be synchronous.
        BleLink.shared.send("C")
        MapFeeder.shared.onNaviStart()
        let me = myPosition()
        ShareGuide.shared.start(shareRoute, preference: Settings.shared.routePreference, emulate: emulate,
                                myLat: me?.lat ?? .nan, myLng: me?.lng ?? .nan)          // 偏航跟随原路线 + 圆屏原路线细线
        emulating = emulate; emuPaused = false
        if emulate { emuSpeed = NavigationSpeed.normalized(preferredSimulationSpeed, bicycle: false); manager.setEmulatorNaviSpeed(Int32(emuSpeed)) }
        let ok = emulate ? manager.startEmulatorNavi() : manager.startGPSNavi()
        if ok && arrival.acceptsGuidance(token) {
            if !emulate { RideRecorder.shared.start("导航"); LocationService.shared.setPrecise(true) }
            info = emulate ? "模拟导航中" : "导航中"
            tick?.invalidate()
            tick = Timer.scheduledTimer(withTimeInterval: NaviBridge.TICK, repeats: true) { [weak self] _ in
                guard let self = self, self.arrival.acceptsGuidance(token) else { return }
                self.onTick()
            }
        } else if !ok && arrival.acceptsGuidance(token) {
            finish("C", "导航没能开始")
        }
    }

    /// 模拟导航：暂停 / 继续
    func toggleEmuPause() {
        guard navigating, emulating else { return }
        emuPaused.toggle()
        if emuPaused { manager.pauseNavi(); speedMps = 0 } else { manager.resumeNavi() }   // 暂停时不再按车速往前推算距离
    }

    /// 模拟导航车速：机动车档位 60 → 100 → 120 km/h 循环（驾车引擎始终机动车档）
    func cycleEmuSpeed() {
        guard navigating, emulating else { return }
        emuSpeed = NavigationSpeed.next(emuSpeed, bicycle: false)
        manager.setEmulatorNaviSpeed(Int32(emuSpeed))
    }

    func stop() {
        // stopNavi may emit emulator-end immediately. Close the gate first.
        arrival.cancel(arrival.generation)
        // 独立导航接管时会调用这里：引擎可能已切到骑行（或尚未创建），
        // 只有驾车引擎是当前所有者时才允许触碰，绝不为停止而重建旧单例
        NavigationCoordinator.shared.driveManagerIfActive()?.stopNavi()
        finish("C", "已退出导航")
    }

    private func finish(_ msg: String, _ text: String, event: ArrivalPolicy.EndEvent? = nil) {
        let token = arrival.generation
        let arrived = msg == "A,0"
        if arrived {
            guard let event = event, arrival.complete(token, event: event) else { return }
        } else { arrival.cancel(token) }
        myLat = .nan; myLng = .nan
        emulating = false; emuPaused = false
        RideRecorder.shared.finish()
        LocationService.shared.setPrecise(false)
        MapFeeder.shared.onNaviEnd()
        ShareGuide.shared.stop()
        Settings.shared.resetTunnel()
        tick?.invalidate(); tick = nil
        arriveSeq += 1
        showArrived = arrived                       // 先设这个再设 navigating：导航画面据此决定马上关还是等 4 秒
        navigating = false
        info = text
        shownDir = ""; shownDist = -1
        clearSuggest()
        if arrived {
            let minutes = max(1,Int(Date().timeIntervalSince(tripStarted)/60))
            BleLink.shared.send("#O\(Int(tripMeters))/\(minutes)/\(tripMaxKmh)")
        }
        send(msg)
        if arrived {
            // 和安卓一样：圆屏显示“已到达”4 秒，然后清屏回到待机（测速牌、车道、电子眼这些都清掉）
            let seq = arriveSeq
            DispatchQueue.main.asyncAfter(deadline: .now() + 4) { [weak self] in
                guard let self = self, seq == self.arriveSeq, self.arrival.canClearArrival(token),
                      !self.navigating, !self.cruising else { return }
                // 引擎可能已被切换销毁：不能为了收尾而重建旧单例
                NavigationCoordinator.shared.driveManagerIfActive()?.stopNavi()
                self.resetState()
                self.showArrived = false
                self.lastSent = "C"
                BleLink.shared.send("C")
            }
        }
    }

    private func resetState() {
        myLat = .nan; myLng = .nan
        tunnelRouteKey = ""; tunnelPath = nil; lastTunnelFix = .distantPast
        Settings.shared.resetTunnel()
        tripMeters = 0; tripMaxKmh = 0; tripStarted = Date(); tripPosition = nil
        curDir = ""; curAngle = nil; angleKey = ""; lastRouteKey = ""
        baseDist = 0; speedMps = 0
        shownDir = ""; shownDist = -1; lastSent = ""
        lastRoadText = ""; lastBottomText = ""; lastTrip = ""; lastNA = ""; cachedRouteLength = -1
        lastSpeedMsg = ""; rerouting = false
        lastGeoAt = .distantPast; lastGeoLat = .nan; lastGeoLng = .nan; cruiseGeocodeToken &+= 1
        lastCruiseRoadMsg = ""; lastCruiseWarnMsg = ""; lastCruiseJLMsg = ""   // PLAN-034
        lightBase = -1; lastLightMsg = ""; lastLightsToTurn = ""; lastLightsToTurnAt = .distantPast
        lastCamMsg = ""; lastCamAt = .distantPast; camLimit = 0; camMinDist = Int.max; lastCamMapMsg = ""
        camPts = []; cruiseCamPts = []; facPts = [:]; navFacPts = []; routeFacKey = ""; uiRemainM = 0; uiRemainS = 0
        lastLaneMsg = ""; lastTrafficMsg = ""; lastJamMsg = ""; lastTrafficAt = .distantPast; gpsWeakSent = false
        uiLaneImage = nil; uiCrossImage = nil; dropCrossOnWatch()   // PLAN-040：会话复位顺手撤下放大图
        suggestRoute = nil; uiSuggestMin = 0; suggestTimer?.invalidate()
        uiDir = ""; uiDist = -1; uiRoad = ""; extraInfo = ""
    }

    /// 高德转向图标编号 → 圆屏方向代码（和安卓版一样）
    static func iconToDir(_ icon: Int) -> String {
        switch icon {
        case 2, 6, 21: return "L"       // 左转、左后方、环岛左转
        case 3, 7, 22: return "R"       // 右转、右后方、环岛右转
        case 4, 65: return "SL"         // 左前方、靠左
        case 5, 66: return "SR"         // 右前方、靠右
        case 8, 19, 24: return "U"      // 掉头
        case 15: return "A"             // 前方终点提示；不是已到达，发往圆屏时转换为 S
        default: return "S"             // 直行及其他
        }
    }

    private func roundDist(_ d: Int) -> Int { d >= 1000 ? (d + 50) / 100 * 100 : d }

    private func send(_ msg: String) {
        if msg != lastSent { lastSent = msg; BleLink.shared.send(msg) }
    }

    private func pushNav(_ dir: String, _ dist: Int, real: Bool) {
        guard arrival.acceptsGuidance(arrival.generation) else { return }
        let d = roundDist(dist)
        // 同一方向下，推算值不让数字往回跳（真实数据来了允许小幅修正）
        if dir == shownDir && shownDist >= 0 && d > shownDist {
            if !real || d - shownDist < 20 { return }
        }
        shownDir = dir; shownDist = d
        uiDir = dir; uiDist = d
        // Reserve wire A,0 for a real terminal callback, even when prediction reaches zero.
        let wireDir = ArrivalPolicy.wireDirection(dir)
        send(curAngle != nil ? "\(wireDir),\(d),\(curAngle!)" : "\(wireDir),\(d)")
    }

    /// 两次真实数据之间按车速推算距离；顺便检查测速提示是否过期、每分钟刷新路况
    private func onTick() {
        guard arrival.acceptsGuidance(arrival.generation) else { return }
        let el = Date().timeIntervalSince(baseAt)
        if speedMps > 0.5 && el < NaviBridge.MAX_PREDICT && !curDir.isEmpty {
            pushNav(curDir, max(0, Int((Double(baseDist) - speedMps * el).rounded())), real: false)
            if lightBase >= 0 { pushLight(max(0, Int((Double(lightBase) - speedMps * Date().timeIntervalSince(lightAt)).rounded()))) }
        }
        trackCamera()
        if Date().timeIntervalSince(lastTrafficAt) > 60 { pushTraffic(nil) }
    }

    // MARK: - 路口实际转弯角度

    /// 方位角：0 = 正北，顺时针为正（度）
    private static func bearing(_ lat1: Double, _ lng1: Double, _ lat2: Double, _ lng2: Double) -> Double {
        let k = Double.pi / 180
        let x = (lng2 - lng1) * cos((lat1 + lat2) / 2 * k)
        return atan2(x, lat2 - lat1) * 180 / .pi
    }

    /// 两点间距离（米），短距离用平面近似足够
    static func distM(_ lat1: Double, _ lng1: Double, _ lat2: Double, _ lng2: Double) -> Double {
        let k = Double.pi / 180
        let x = (lng2 - lng1) * k * cos((lat1 + lat2) / 2 * k)
        let y = (lat2 - lat1) * k
        return (x * x + y * y).squareRoot() * 6_371_000.0
    }

    /// 用路线坐标算当前路段终点（下一个路口）的转弯角度：进路口前 30 米的方向 → 出路口后 30 米的方向。
    /// 负数 = 向左，正数 = 向右。只对左转/右转/左前/右前计算；算不出来或方向对不上时返回 nil（圆屏用默认角度）。
    private func turnAngle(step: Int, icon: Int, dir: String) -> Int? {
        if !["L", "R", "SL", "SR"].contains(dir) { return nil }
        let fallback: Int? = icon == 6 ? -135 : (icon == 7 ? 135 : nil)   // 左后方 / 右后方
        guard let segs = manager.naviRoute?.routeSegments, step >= 0, step + 1 < segs.count else { return fallback }
        let inC = segs[step].coordinates, outC = segs[step + 1].coordinates
        if inC.count < 2 || outC.count < 2 { return fallback }
        func ll(_ p: AMapNaviPoint) -> (Double, Double) { (Double(p.latitude), Double(p.longitude)) }
        let j = ll(inC[inC.count - 1])
        // 往回走 30 米找进路口方向的起点
        var a = ll(inC[inC.count - 2]), acc = 0.0
        for i in stride(from: inC.count - 1, through: 1, by: -1) {
            let p = ll(inC[i]), q = ll(inC[i - 1])
            acc += NaviBridge.distM(p.0, p.1, q.0, q.1)
            a = q
            if acc >= 30 { break }
        }
        // 往前走 30 米找出路口方向的终点
        var b = ll(outC[1]); acc = 0
        for i in 0..<(outC.count - 1) {
            let p = ll(outC[i]), q = ll(outC[i + 1])
            acc += NaviBridge.distM(p.0, p.1, q.0, q.1)
            b = q
            if acc >= 30 { break }
        }
        var t = NaviBridge.bearing(j.0, j.1, b.0, b.1) - NaviBridge.bearing(a.0, a.1, j.0, j.1)
        while t > 180 { t -= 360 }
        while t <= -180 { t += 360 }
        let left = dir == "L" || dir == "SL"
        // 方向对不上（比如高德说左转，几何上却是右转）就不用
        if left && t > -10 { return fallback }
        if !left && t < 10 { return fallback }
        let mag = min(150, max(20, abs(t)))
        let r = Int((mag / 5).rounded()) * 5                 // 取到 5 度，避免箭头抖动
        return left ? -r : r
    }

    // MARK: - 路名、底部信息、行程

    private func updateTexts(dir: String, curRoad: String, nextRoad: String, remainM: Int, remainS: Int, lights: Int, totalM: Int = -1) {
        let road: String
        if dir == "A" { road = "前方为目的地" }
        else if dir == "S" && !curRoad.isEmpty { road = "沿 \(curRoad) 直行" }
        else if !nextRoad.isEmpty { road = "进入 \(nextRoad)" }
        else { road = "" }
        uiRoad = road
        if road != lastRoadText {
            lastRoadText = road
            TextImage.send(slot: 0, road, maxW: 290, size: 26, minSize: 18)
            // PLAN-025: also push the guidance line as #CN text so figOS can render it with its own fonts (the
            // navigate HUD reads fig_cruise.road). The bitmap channel above stays for the map build; this is the
            // lightweight text side.
            BleLink.shared.send("#CN,\(road)")
        }
        let km = remainM >= 1000 ? String(format: "%.1fkm", Double(remainM) / 1000) : "\(remainM)m"
        let eta = Calendar.current.date(byAdding: .second, value: remainS, to: Date()) ?? Date()
        let hh = Calendar.current.component(.hour, from: eta), mm = Calendar.current.component(.minute, from: eta)
        var bottom = String(format: "%@ · %02d:%02d到达", km, hh, mm)
        if lights > 0 { bottom += " · \(lights)个红绿灯" }
        if bottom != lastBottomText {
            lastBottomText = bottom
            TextImage.send(slot: 1, bottom, maxW: 240, size: 19, minSize: 15)
        }
        let rm = remainM >= 1000 ? (remainM + 50) / 100 * 100 : remainM
        let trip = "#e,\(rm),\(hh * 100 + mm),\(max(0, lights))"
        if trip != lastTrip { lastTrip = trip; BleLink.shared.send(trip) }
        // PLAN-025: the whole-route trip as #NA (remaining metres, remaining seconds, light count, route length).
        // routeLength comes straight from AMapNaviRoute, so the HUD can compute trip progress without accumulating.
        let na = totalM > 0 ? "#NA,\(remainM),\(remainS),\(max(0, lights)),\(totalM)"
                            : "#NA,\(remainM),\(remainS),\(max(0, lights))"
        if na != lastNA { lastNA = na; BleLink.shared.send(na) }
    }

    // MARK: - 前方红绿灯

    /// 算到前方下一个红绿灯还有多少米（1 公里内找不到返回 nil）。
    /// 高德路线由“路段(segment) → 小段(link)”组成，每个 link 标明终点有没有红绿灯；
    /// 当前 link 剩余长度 = 当前路段剩余距离 − 本路段后面几个 link 的长度。
    private func nextLightDist(step: Int, curLink: Int, stepRemain: Int) -> Int? {
        guard curLink >= 0, let segs = manager.naviRoute?.routeSegments, step >= 0, step < segs.count else { return nil }
        var ls = segs[step].links
        if curLink >= ls.count { return nil }
        var after = 0
        for k in (curLink + 1)..<max(curLink + 1, ls.count) { after += ls[k].length }
        var acc = max(0, stepRemain - after)
        if ls[curLink].isHadTrafficLights { return acc }
        var s = step, k = curLink + 1
        while acc <= 1000 {
            if k >= ls.count {
                s += 1
                if s >= segs.count { return nil }
                ls = segs[s].links
                k = 0
                continue
            }
            acc += ls[k].length
            if ls[k].isHadTrafficLights { return acc }
            k += 1
        }
        return nil
    }

    /// 整条路线上所有红绿灯的位置：优先用高德直接给的，没有就取“有红绿灯的小段”的终点
    private func routeLights(_ r: AMapNaviRoute) -> [(lat: Double, lng: Double)] {
        if let pts = r.routeTrafficLights, !pts.isEmpty { return pts.map { (Double($0.latitude), Double($0.longitude)) } }
        var out: [(lat: Double, lng: Double)] = []
        for s in r.routeSegments {
            for l in s.links where l.isHadTrafficLights {
                if let p = l.coordinates.last { out.append((Double(p.latitude), Double(p.longitude))) }
            }
        }
        return out
    }

    private func pushLight(_ d: Int) {
        let show = d >= 0 && d <= NaviBridge.LIGHT_SHOW_M
        let m = show ? "#g,\((d + 5) / 10 * 10)" : "#g"
        if m != lastLightMsg { lastLightMsg = m; BleLink.shared.send(m) }
    }

    /// 从当前位置到本次转向路口前会经过几个红绿灯（不含已通过的灯，也不含转向路口本身的灯）。
    /// 高德把转向动作放在 segs[step] 末尾，link 的 isHadTrafficLights 标在该 link 终点；
    /// 因此统计当前 link 到倒数第二个 link 终点有灯的条数，最后一个 link 的终点即路口灯，排除。
    private func lightsBeforeTurn(step: Int, curLink: Int) -> Int? {
        guard curLink >= 0, let segs = manager.naviRoute?.routeSegments,
              step >= 0, step < segs.count else { return nil }
        let ls = segs[step].links
        guard curLink < ls.count else { return nil }
        let last = max(curLink, ls.count - 1)
        var n = 0
        for k in curLink..<last where ls[k].isHadTrafficLights { n += 1 }
        return n
    }

    /// 到本次转向前的红绿灯数："#G,<count>"；未知发裸 "#G" 清除。不受 300 m 显示门槛限制。
    /// 数量变化时立即发；有效计数每 3 s 心跳重发一次，防止偶发丢包或固件侧状态被清后长时间不恢复。
    private func pushLightsToTurn(_ count: Int?) {
        let m = count.map { "#G,\($0)" } ?? "#G"
        let now = Date()
        let heartbeat: TimeInterval = 3.0
        let due = count != nil && now.timeIntervalSince(lastLightsToTurnAt) >= heartbeat
        if m != lastLightsToTurn || due {
            lastLightsToTurn = m
            lastLightsToTurnAt = now
            BleLink.shared.send(m)
        }
    }

    // MARK: - 测速

    /// 每 0.2 秒：用当前位置算到测速点的直线距离，经过之后自动消失
    private func trackCamera() {
        if camLimit <= 0 { return }
        if Date().timeIntervalSince(lastCamAt) > NaviBridge.CAMERA_TIMEOUT { clearCamera(); return }
        if camLat == 0 || myLat.isNaN { return }
        let d = Int(NaviBridge.distM(myLat, myLng, camLat, camLng).rounded())
        if d > cameraRange + 150 { clearCamera(); return }
        // 离测速点最近时不到 60 米，之后又远离 30 米以上 → 已经经过
        if camMinDist < 60 && d > camMinDist + 30 { clearCamera(); return }
        updateCamDist(d)
    }

    private func updateCamDist(_ d: Int) {
        if cruiseLocalSim { return }                 // PLAN-052：内置模拟期间挡真实 #k
        if d < camMinDist { camMinDist = d }
        let m = "#k,\(camLimit),\((d + 5) / 10 * 10)"
        if m != lastCamMsg { lastCamMsg = m; BleLink.shared.send(m) }
    }

    private func clearCamera() {
        if cruiseLocalSim { return }                 // PLAN-052：内置模拟期间挡真实 #k 清除
        camLimit = 0
        camMinDist = Int.max
        if lastCamMsg != "#k" { lastCamMsg = "#k"; BleLink.shared.send("#k") }
    }

    /// 电子眼类型 → 圆屏图标编号（和固件 CAM_ICONS 一致）：
    /// 0 电子眼 1 监控 2 测速 3 闯红灯 4 违章拍照 5 公交道 6 应急车道 7 非机动车道 8 区间起点 9 区间终点 10 流动测速 11 ETC
    static func camIcon(_ type: Int) -> Int {
        [0: 2, 1: 1, 2: 3, 3: 4, 4: 5, 5: 6, 6: 7, 8: 8, 9: 9, 10: 10, 11: 11][type] ?? 0
    }
    private static let CAM_NAMES = ["电子眼", "监控", "测速", "闯红灯", "违章拍照", "公交道", "应急车道", "非机动车道",
                                    "区间起点", "区间终点", "流动测速", "ETC"]

    /// 高德道路设施类型（AMapNaviRoadFacilityType）→ 圆屏图标（16 急弯 18 事故多发 21 村庄 23 落石 25 注意）；限速标志、货车类的不画
    private static func roadFacIcon(_ t: Int) -> Int? {
        switch t {
        case 3, 4, 5: return 16                 // 急转弯、反向转弯、连续转弯
        case 6: return 18                       // 事故多发地
        case 7: return 23                       // 注意落石
        case 12: return 21                      // 村庄
        case 1, 2, 8, 9, 13, 14, 15, 16: return 25   // 合流、铁路道口、易滑、变窄、横风区
        default: return nil
        }
    }

    /// 导航中：路线变了就算一遍路线上每个道路设施的位置（离起点多远）；每次导航信息挑出前方 1 公里内的画在小地图上
    private func updateRouteFacilities(_ r: AMapNaviRoute, key: String, remain: Int) {
        if key != routeFacKey {
            routeFacKey = key
            routeFacs = []
            let pts = r.routeCoordinates
            if pts.count >= 2, let facs = r.roadFacilityInfo, !facs.isEmpty {
                var cum = [Double](repeating: 0, count: pts.count)
                for i in 1..<pts.count {
                    cum[i] = cum[i - 1] + NaviBridge.distM(Double(pts[i - 1].latitude), Double(pts[i - 1].longitude),
                                                         Double(pts[i].latitude), Double(pts[i].longitude))
                }
                for f in facs {
                    guard let icon = NaviBridge.roadFacIcon(f.type.rawValue), let c = f.coordinate else { continue }
                    let la = Double(c.latitude), lo = Double(c.longitude)
                    var best = Double.greatestFiniteMagnitude, bi = 0
                    for i in 0..<pts.count {
                        let d = NaviBridge.distM(la, lo, Double(pts[i].latitude), Double(pts[i].longitude))
                        if d < best { best = d; bi = i }
                    }
                    if best < 80 { routeFacs.append((cum[bi], la, lo, icon)) }
                }
            }
        }
        let done = Double(r.routeLength - remain)          // 已经走了多远
        var pts: [MapPt] = []
        for f in routeFacs {
            let ahead = f.along - done
            if ahead < -20 || ahead > 1000 { continue }
            guard let p = MapFeeder.shared.toFrame(f.lat, f.lng) else { continue }
            pts.append(MapPt(x: p.x, y: p.y, spd: 0, icon: f.icon, dist: max(0, Int(ahead))))
        }
        let changed = pts.map { "\($0.x),\($0.y)" } != navFacPts.map { "\($0.x),\($0.y)" }
        navFacPts = pts
        if changed { pushCamMap() }
    }

    /// 前方 1 公里内的电子眼（和巡航时的道路安全提示）画在小地图上："#c,坐标系,x,y,限速,图标,..."（最近的 10 个）
    private func pushCamMap() {
        let fid = MapFeeder.shared.frame?.id
        let all = (camPts + cruiseCamPts + Array(facPts.values) + navFacPts).sorted { ($0.dist < 0 ? 99_999 : $0.dist) < ($1.dist < 0 ? 99_999 : $1.dist) }.prefix(10)
        var m = "#c"
        if let fid = fid, !all.isEmpty {
            m += ",\(fid)"
            for p in all { m += ",\(p.x),\(p.y),\(p.spd),\(p.icon)" }
        }
        if m != lastCamMapMsg { lastCamMapMsg = m; BleLink.shared.send(m) }
    }

    // MARK: - 车道

    /// 高德的车道字符串（"1|0|0|4" 背景、"255|0|0|0" 推荐）→ 协议帧。
    /// 旧 `#j,<bg><fr>…` 每字段 1 位十六进制（0..14，f=不推荐，兼容 MotoNav 固件）；
    /// 出现 15..23（高德 16~21/23 等扩展码）时改发 `#J,<bb><ff>…`（每字段 2 位十六进制，255=不推荐）。
    private func onLanes(back: String, select: String) {
        let bg = back.split(separator: "|").map { Int($0.trimmingCharacters(in: .whitespaces)) ?? 255 }
        let fr = select.split(separator: "|").map { Int($0.trimmingCharacters(in: .whitespaces)) ?? 255 }
        var n = bg.firstIndex(of: 255) ?? bg.count
        n = min(n, 8)
        var sb = ""
        var wide = false
        for i in 0..<n {
            let b = bg[i], f = i < fr.count ? fr[i] : 255
            let bOk = (0...14).contains(b)
            let fOk = f == 255 || (0...14).contains(f)
            if !bOk || !fOk { wide = true }
            sb += bOk ? String(b, radix: 16) : "f"
            sb += f == 255 ? "f" : (fOk ? String(f, radix: 16) : "f")
        }
        var m: String
        if wide {
            var wsb = ""
            for i in 0..<n {
                let b = bg[i], f = i < fr.count ? fr[i] : 255
                let bv = (0...23).contains(b) ? b : 255
                let fv = (f == 255 || (0...23).contains(f)) ? f : 255
                wsb += String(format: "%02x%02x", bv, fv)
            }
            m = n > 0 ? "#J,\(wsb)" : "#J"
        } else {
            m = n > 0 ? "#j,\(sb)" : "#j"
        }
        let mode = wide ? "宽" : "窄"
        let shown = wide ? String(m.dropFirst(3)) : sb
        laneRaw = "车道 \(n) 条：背景 \(back)，推荐 \(select)（\(mode)编码 \(shown)）"
        uiLaneImage = n > 0 ? CreateLaneInfoImageWithLaneInfo(back, select) : nil
        if m != lastLaneMsg {
            lastLaneMsg = m; BleLink.shared.send(m)
        }
    }

    // MARK: - 路况、重新规划、GPS、更快路线

    /// 路况：只发不畅通的路段（2 缓行、3 拥堵、4 严重拥堵）："#u,起点米,终点米,状态,..."（米 = 离路线起点）
    /// 同时下发进度条路况桶 "#U,<hex>"（PLAN-038）；拿不到路况状态时清空桶，等下一次回调重发。
    /// 数据源三级兜底（PLAN-038 §8）：① 主动查 [0, routeLength-1)（避开 startPosition+distance==routeLength
    /// 的边界，SDK 取到边界时可能返回 nil）；② updateTrafficStatus 回调数组（高德 AMapNaviTrafficBarView
    /// 即用此数组绘制全程光柱）；③ getTrafficStatuses()。任一拿到非空列表即下发，全空才清桶。
    private func pushTraffic(_ callback: [AMapNaviTrafficStatus]? = nil) {
        lastTrafficAt = Date()
        let total = manager.naviRoute?.routeLength ?? cachedRouteLength
        var list: [AMapNaviTrafficStatus]?
        var src = "none"
        if total > 1 {
            let d = Int32(total - 1)
            if let v = manager.getTrafficStatuses(withStartPosition: 0, distance: d), !v.isEmpty {
                list = v; src = "query(\(d))"
            }
        }
        if list == nil, let cb = callback, !cb.isEmpty { list = cb; src = "callback" }
        if list == nil, let v = manager.getTrafficStatuses(), !v.isEmpty { list = v; src = "current" }
        guard let list = list, total > 0 else {
            print("[traffic] no list total=\(total) -> #U clear")
            MapPipelineTrace.event("traffic-none", ["total": total, "clear": true])
            sendJam("#U")
            return
        }
        let sumLen = list.reduce(0) { $0 + max(0, $1.length) }
        var dist: [Int: Int] = [:]
        for o in list { let k = o.status.rawValue; dist[k, default: 0] += 1 }
        print("[traffic] src=\(src) total=\(total) n=\(list.count) sum=\(sumLen) states=\(dist)")
        MapPipelineTrace.event("traffic-src", ["total": total, "sum": sumLen, "index": list.count, "ready": BleLink.shared.isReady])
        var segs: [[Int]] = []
        var pos = 0
        for o in list {
            let len = o.length, st = o.status.rawValue
            if st >= 2 && st <= 4 && len > 0 {
                if let last = segs.last, last[2] == st, last[1] >= pos - 5 { segs[segs.count - 1][1] = pos + len }
                else { segs.append([pos, pos + len, st]) }
            }
            pos += len
        }
        var m = "#u"
        for sg in segs {
            let part = ",\(sg[0]),\(sg[1]),\(sg[2])"
            if m.count + part.count > 480 { break }
            m += part
        }
        if m != lastTrafficMsg { lastTrafficMsg = m; BleLink.shared.send(m) }
        pushJam(list, total: total, sumLen: sumLen)
    }

    /// 进度条路况桶（PLAN-038）：整条路线按里程等分 96 桶，每桶一个字符 '0' 畅通 / '1' 缓行 /
    /// '2' 拥堵 / '3' 严重拥堵，经 "#U,<hex>" 发给圆屏给进度条着色（桶数 = 固件 FIG_GUIDANCE_JAM_N）。
    /// 桶中心里程落在哪个 AMapNaviTrafficStatus 路段就取该段状态。若列表累计长度与 total 接近，按绝对
    /// 里程定位；若明显小于 total（接口只返回局部光柱），按列表自身长度归一化，避免桶中心全部越界成全 0。
    private func pushJam(_ list: [AMapNaviTrafficStatus], total: Int, sumLen: Int? = nil) {
        let covered = sumLen ?? list.reduce(0) { $0 + max(0, $1.length) }
        guard total >= 300, !list.isEmpty, covered > 0 else { sendJam("#U"); return }
        let nb = NaviBridge.jamBuckets
        let digit: [Character] = ["0", "1", "2", "3"]
        var chars = [Character](repeating: "0", count: nb)
        var starts: [Int] = [], ends: [Int] = [], vals: [Int] = []
        var pos = 0
        for o in list {
            let len = max(0, o.length)
            let v: Int
            switch o.status.rawValue { case 2: v = 1; case 3: v = 2; case 4: v = 3; default: v = 0 }
            starts.append(pos); ends.append(pos + len); vals.append(v)
            pos += len
        }
        var si = 0
        for i in 0..<nb {
            let c = Int((Double(i) + 0.5) * Double(covered) / Double(nb))   // 桶中心（覆盖里程内按比例）
            while si < starts.count - 1 && c >= ends[si] { si += 1 }
            if c >= starts[si] && c < ends[si] && vals[si] > 0 { chars[i] = digit[vals[si]] }
        }
        let non0 = chars.filter { $0 != "0" }.count
        print("[traffic] #U nb=\(nb) non0=\(non0) head=\(String(chars.prefix(24)))")
        MapPipelineTrace.event("traffic-U", ["nb": nb, "non0": non0])
        sendJam("#U," + String(chars))
    }

    /// 发一帧 "#U"（同内容不重发）；裸 "#U" 表示清空路况桶。
    private func sendJam(_ m: String) {
        if m != lastJamMsg {
            lastJamMsg = m
            BleLink.shared.send(m)
            print("[traffic] send #U \(m.count) bytes")
            MapPipelineTrace.event("traffic-send", ["bytes": m.count])
        }
    }

    /// 圆屏上显示 / 收起 “REROUTING”（重新规划中，只在导航进行中）
    func setRerouting(_ on: Bool) {
        if on && !navigating { return }
        if on == rerouting { return }
        rerouting = on
        BleLink.shared.send(on ? "#y,1" : "#y,0")
    }

    private func setGpsWeak(_ w: Bool) {
        if w == gpsWeakSent { return }
        gpsWeakSent = w
        BleLink.shared.send(w ? "#x,1" : "#x,0")
        extraInfo = w ? "GPS 信号弱" : "GPS 信号恢复"
    }

    /// 导航画面上点了“换这条”：切到高德建议的更快路线
    @discardableResult
    func acceptSuggest() -> Bool {
        defer { clearSuggest() }
        guard let r = suggestRoute else { extraInfo = "更快路线已经失效"; return false }
        let id = (manager.naviRoutes ?? [:]).first { $0.value === r || $0.value.routeUID == r.routeUID }?.key
        guard let rid = id, manager.selectNaviRoute(withRouteID: rid.intValue) else {
            extraInfo = "没能切换路线"
            return false
        }
        extraInfo = "已换到更快的路线"
        return true
    }

    func clearSuggest() {
        suggestTimer?.invalidate(); suggestTimer = nil
        suggestRoute = nil
        if uiSuggestMin == 0 { return }
        uiSuggestMin = 0
        BleLink.shared.send("#h")
    }

    // MARK: - 巡航模式（iOS v0.3，和安卓 v4.7 一样）

    /// 官方骑行规划被巡航抢占时的短暂提示（4 秒后自动消失；不阻断接管）
    @Published var ridePlanNotice = ""

    /// 引擎抢占提示（产品裁定：不阻断接管）：官方骑行“已规划未导航”的路线被本次巡航取代。
    /// 与独立导航 WebMotorSession.start 里的提示完全同机制（同一文案来源、4 秒自动消失、不阻断接管）。
    /// 必须在 attach() 之前调用：attach 会销毁骑行引擎并清空 RideBridge 的规划状态。
    func surfaceRidePlanTakeoverNotice() {
        if let notice = IndependentTakeoverPolicy.ridePlanNotice(officialRidePlanned: RideBridge.shared.routeReady,
                                                                 rideNavigating: RideBridge.shared.navigating,
                                                                 takenOverBy: "巡航") {
            ridePlanNotice = notice
            DispatchQueue.main.asyncAfter(deadline:.now()+4) { [weak self] in
                guard let self = self, self.ridePlanNotice == notice else { return }
                self.ridePlanNotice = ""
            }
        }
    }

    /// 开始巡航（不设目的地）：返回 nil = 成功，否则是出错原因
    func startCruise() -> String? {
        if navigating || NavigationCoordinator.shared.navigationActive { return "导航中不能开巡航，先退出导航" }
        if cruising { return nil }
        SpeedSimulator.shared.cancel()       // PLAN-063：与长按车速模拟互斥，恢复真实遥测
        surfaceRidePlanTakeoverNotice()      // 引擎抢占提示：官方骑行“已规划未导航”被巡航取代（不阻断）
        guard attach() else { return NavigationCoordinator.shared.lastFailure ?? "巡航没能开始，请重试" }
        arrival.cancel(arrival.generation)
        manager.stopNavi()
        invalidateArrival()
        arrival.beginCruise()
        installCallbacks()
        resetState()
        MapFeeder.shared.onNaviStart()
        manager.detectedMode = .cameraAndSpecialRoad          // 电子眼和特殊道路设施都提醒
        enterCruiseState()                                     // PLAN-036：公共状态设置（真实 / 模拟共用）
        cruiseSimulating = false
        RideRecorder.shared.start("巡航")
        cruiseIdle.start()
        cruiseRaw = "巡航已开始，等高德发来数据…"
        info = "巡航中"
        LocationService.shared.setPrecise(true)               // 位置用手机定位（锁屏也继续）
        cruiseTick?.invalidate()
        cruiseTick = Timer.scheduledTimer(withTimeInterval: 0.3, repeats: true) { [weak self] _ in self?.onCruiseTick() }
        return nil
    }

    /// PLAN-036 巡航公共状态：真实巡航与模拟巡航都要做的部分（进入巡航 + 通知固件）。
    /// 高德引擎 attach、轨迹记录、停车计时、定位精度等差异部分留在各入口自己处理。
    private func enterCruiseState() {
        cruising = true
        BleLink.shared.send("#z,1")
    }

    /// PLAN-036 模拟巡航：沿一条已规划的真实路线推进，不 attach 高德引擎、不写轨迹、不抓地图。
    /// 车速/位置/道路名走 onCruiseLocation；预警/限速/里程由 CruiseSimulator 直接组命令。
    func startCruiseSimulation(route: MotorRoute, speedKmh: Int) -> String? {
        if navigating || NavigationCoordinator.shared.navigationActive { return "导航中不能开模拟巡航" }
        if cruiseLocalSim { stopCruiseLocalSim(); endCruiseQuietly() }   // PLAN-052：与内置模拟互斥
        if cruising { return nil }
        guard route.points.count >= 2, route.cum.count == route.points.count else { return "路线数据不完整" }
        resetState()
        enterCruiseState()
        cruiseSimulating = true
        info = "模拟巡航中"
        cruiseRaw = "模拟巡航已开始，沿规划路线推进…"
        // 不 SetPrecise（无需手机定位）、不 start 轨迹、不 start cruiseIdle、不装 cruiseTick
        CruiseSimulator.shared.start(route, speedKmh: speedKmh)
        return nil
    }

    /// 结束巡航，圆屏回到首页
    func stopCruise() {
        if !cruising { return }
        if cruiseLocalSim { stopCruiseLocalSim() }   // PLAN-052：模拟先停，再结束巡航
        BleLink.shared.send("C")                    // 先清屏并清掉队列里旧的导航指令（含 #z）
        endCruiseQuietly()                          // 后发 #z,0：若放在 C 之前会被 send("C") 的 queue.removeAll 吞掉
        resetState()
        info = "巡航已结束"
    }

    /// PLAN-069/T-092：圆屏板端长按主动退出巡航后收到 "T,CE"，App 侧同步收尾。
    /// 与 stopCruise() 等价的完整清理，但不回发 "C"（板子已自行 resetNavState + drawWaiting，回发多余）。
    func cruiseEndedByDevice() {
        if !cruising { return }
        endCruiseQuietly()          // 停模拟/高德引擎/定时器/定位，cruising=false，并发 "#z,0"（板子此时已非巡航态，幂等无害）
        resetState()
        info = "巡航已由圆屏结束"
    }

    /// T-135：圆屏板端语音「开启巡航」收到 "T,CS"，请求 App 启动巡航。
    /// 板端不再自己进巡航界面；只有 App 真正启动成功（startCruise 内部 enterCruiseState 发 "#z,1"）
    /// 才会让板子进巡航页，从而保证路名/预警/里程等高德数据齐备。
    func cruiseStartByDevice() {
        if cruising {
            // App 已在巡航（含模拟）：板子可能因重连/重启丢了 cruiseOn，补发 #z,1 幂等同步其进巡航页。
            BleLink.shared.send("#z,1")
            info = "巡航已在进行中"
            return
        }
        // 导航中 / 未认证 / 高德引擎失败：startCruise 返回原因，不发 #z,1，板子停在等待页。
        if let err = startCruise() {
            info = "语音开启巡航失败：\(err)"
        }
    }

    private func endCruiseQuietly() {
        if !cruising { return }
        arrival.cancel(arrival.generation)
        cruising = false
        cruiseSimulating = false
        cruiseLocalSim = false
        CruiseSimulator.shared.stop()      // PLAN-036
        BuiltinCruiseSimulator.shared.stop()   // PLAN-052
        RideRecorder.shared.finish()
        cruiseIdle.stop()
        MapFeeder.shared.onNaviEnd()
        cruiseTick?.invalidate(); cruiseTick = nil
        manager.detectedMode = .none
        LocationService.shared.setPrecise(false)
        BleLink.shared.send("#z,0")
    }

    // MARK: PLAN-052 / T-074 内置巡航模拟（数据全内置，不依赖路线/高德/定位）

    /// 模拟器专用：同步速度到 App UI（真实回调已由 cruiseLocalSim / speedSimActive 闸门切断）
    func applyLocalSimSpeed(_ kmh: Int) {
        guard cruiseLocalSim || speedSimActive else { return }
        speedKmhNow = kmh
        uiSpeed = kmh
    }

    /// PLAN-063：长按模拟归零收尾——开闸门、清去重、补一帧真实数据（不等 1s 心跳）。
    /// 只清速度相关状态，不碰巡航（长按模拟本就不进巡航）。
    func finishSpeedSim() {
        guard speedSimActive else { return }
        speedSimActive = false
        lastSpeedMsg = ""                           // 强制下一帧真实 #v 发出，避免被模拟值去重挡掉
        speedKmhNow = 0
        uiSpeed = 0
        TelemetryReporter.shared.forceTick()
    }

    /// 启动内置模拟：未在巡航先自动进巡航；导航中被拒；与沿路线模拟互斥。
    func startCruiseLocalSim() -> String? {
        if navigating || NavigationCoordinator.shared.navigationActive { return "导航中不能开模拟" }
        SpeedSimulator.shared.cancel()              // PLAN-063：与长按车速模拟互斥
        if cruiseLocalSim { return nil }
        if cruiseSimulating {                       // 与 PLAN-036 沿路线模拟互斥
            CruiseSimulator.shared.stop()
            cruiseSimulating = false
        }
        if !cruising, let err = startCruise() { return err }
        cruiseLocalSim = true
        info = "内置模拟巡航中"
        BuiltinCruiseSimulator.shared.start()
        return nil
    }

    /// 停止内置模拟：只停数据、不结束巡航，并立即补一帧真实数据（不等 1s 心跳）。
    func stopCruiseLocalSim() {
        guard cruiseLocalSim else { return }
        BuiltinCruiseSimulator.shared.stop()
        cruiseLocalSim = false
        lastSpeedMsg = ""                           // 强制下一帧真实 #v 发出，避免被模拟值去重挡掉
        info = "巡航中"
        TelemetryReporter.shared.forceTick()
        if let loc = LocationService.shared.location { onCruiseLocation(loc, feedMap: false) }
    }

    /// PLAN-042 巡航仪表布局切换：0=现有布局，1=新示意图布局（路名顶部/限速右上/里程底部）。
    /// 不发本地乐观更新：等固件 ACK "LAYOUT,n" 回来再校正状态（固件 NVS 是权威值）。
    func sendCruiseLayout(_ layout: Int) {
        BleLink.shared.send("#LAYOUT,\(max(0, min(1, layout)))")
    }

    /// PLAN-045/046 巡航背景套系切换：0=静态背景（background3），1=静态夜景（bg4-2）。
    /// 固件回 ACK "BG,n"（切换）或 "BG,n,count"（查询），NVS 持久化。
    func sendCruiseBg(_ style: Int) {
        let v = max(0, min(cruiseBgCount - 1, style))
        BleLink.shared.send("#BG,\(v)")
    }

    /// PLAN-046 校验固件回包并更新本地状态 + UserDefaults。
    /// - kind: "BG" 时 value=当前套系、count=固件套数（>0 时更新上界）；"LAYOUT" 时 value=0/1。
    func cruiseReply(_ kind: String, _ value: Int, _ count: Int = 0) {
        if kind == "BG" {
            if count > 0 { cruiseBgCount = count }
            cruiseBgStyle = max(0, min(cruiseBgCount - 1, value))
            UserDefaults.standard.set(cruiseBgStyle, forKey: "cruise_bg_style")
        } else if kind == "LAYOUT" {
            cruiseLayout = max(0, min(1, value))
            UserDefaults.standard.set(cruiseLayout, forKey: "cruise_layout")
        }
    }

    /// PLAN-046 查询固件当前背景/布局与套数（进巡航页 / 连接认证后调用）。
    func queryCruiseDisplay() {
        BleLink.shared.send("#BG?")
        BleLink.shared.send("#LAYOUT?")
    }

    // MARK: - PLAN-068 自动关机

    /// 下发档位（0=永不）。不发乐观更新，等固件 ACK "AUTOFF,n" 校正。
    func sendAutoPowerOff(_ sec: Int) {
        guard BleLink.shared.isReady, BleLink.shared.verified,
              Self.autoPowerOffOptions.contains(sec) else { return }
        BleLink.shared.send("#AUTOFF,\(sec)")
    }

    /// 固件 ACK/查询回包：以固件值为准，并持久化到本地缓存。
    func autoPowerReply(_ sec: Int) {
        guard Self.autoPowerOffOptions.contains(sec) else { return }
        autoPowerOffSec = sec
        UserDefaults.standard.set(sec, forKey: "auto_power_off_sec")
    }

    /// 查询固件当前自动关机档位（进电源设置页 / 连接认证后调用）。
    func queryAutoPowerOff() {
        BleLink.shared.send("#AUTOFF?")
    }

    // MARK: - PLAN-075 屏保配置

    /// 下发开关+闲时档位；不发乐观更新，等固件 ACK "SS,en,idle" 校正。
    func sendScreenSaver(enabled: Bool, idleSec: Int) {
        guard BleLink.shared.isReady, BleLink.shared.verified,
              Self.ssIdleOptions.contains(idleSec) else { return }
        BleLink.shared.send("#SS,\(enabled ? 1 : 0),\(idleSec)")
    }

    /// 固件 ACK/查询回包：以固件值为准，并持久化到本地缓存。
    func screenSaverReply(_ enabled: Bool, _ idleSec: Int) {
        guard Self.ssIdleOptions.contains(idleSec) else { return }
        ssEnabled = enabled; ssIdleSec = idleSec
        UserDefaults.standard.set(enabled, forKey: "ss_enabled")
        UserDefaults.standard.set(idleSec, forKey: "ss_idle_sec")
    }

    /// 查询固件当前屏保配置（进屏保设置页 / 连接认证后调用）。
    func queryScreenSaver() {
        BleLink.shared.send("#SS?")
    }

    // MARK: - PLAN-048 用户上传巡航背景
    enum BgUploadState: Equatable {
        case idle
        case uploading(Int)          // 0~100 百分比
        case success
        case failed(String)          // 失败原因
    }
    @Published var bgUploadState: BgUploadState = .idle
    private var bgUploadTimer: Timer?
    static let bgUploadType = 5      // bulk 类型：固件 bulks[5]；不用 0（iOS 时钟命令专用）

    /// 选图完成后的主入口：图片已由 Uploader 裁切/暗化/转码成 RGB565 小端字节流。
    /// 进度按已发分片估算；固件 ACK "BG,2,3" 成功 / "BGERR,*" 失败。
    func uploadCruiseBackground(_ rgb565: Data) {
        guard BleLink.shared.isReady, BleLink.shared.verified else {
            bgUploadState = .failed("请先连接圆屏")
            AppErrorCenter.shared.show("上传失败：请先连接圆屏并完成配对")
            return
        }
        // 用递增 id 区分每次上传；固件按 id 变化从头收。
        bgUploadId = (bgUploadId + 1) & 0xFF
        bgUploadState = .uploading(0)
        BleLink.shared.onBulkProgress = { [weak self] type, sent, total in
            guard let self = self, type == NaviBridge.bgUploadType, total > 0 else { return }
            let pct = min(99, Int(sent * 100 / total))
            if case .uploading = self.bgUploadState { self.bgUploadState = .uploading(pct) }
        }
        // PLAN-055：分片队列若因 MTU/数据异常静默拒收，立即弹窗并退出上传态。
        if let err = BleLink.shared.sendBulk(type: Self.bgUploadType, id: bgUploadId, data: rgb565) {
            bgUploadState = .failed(err)
            AppErrorCenter.shared.show("上传失败：\(err)")
            return
        }
        // 兜底超时：防止 ACK 丢失时永久停在"上传中"。
        bgUploadTimer?.invalidate()
        bgUploadTimer = Timer.scheduledTimer(withTimeInterval: 90, repeats: false) { [weak self] _ in
            guard let self = self else { return }
            if case .uploading = self.bgUploadState {
                self.bgUploadState = .failed("上传超时，请重试")
                BleLink.shared.onBulkProgress = nil
                AppErrorCenter.shared.show("上传失败：90 秒内未收到圆屏确认，请检查连接后重试")
            }
        }
    }

    private var bgUploadId = 0

    // MARK: - PLAN-023A 用户上传开屏图（同一条 bulk 链路，type=7，存固件 figstore 的独立槽位；6 被专辑封面占用）
    @Published var bootSplashUploadState: BgUploadState = .idle
    private var bootSplashUploadTimer: Timer?
    private var bootSplashUploadId = 0
    static let bootSplashUploadType = 7   // 固件 fig_userbg.c：'M' 帧 type=7 → HYCS 槽，下次开机生效

    // PLAN-040 路口放大图下发（bulk type=8 全图 / type=9 粗图，仅 style 2 显示；属性必须在类体内）
    private var crossImageId = 0
    private var crossCoarseId = 0
    private var crossEncodeGen = 0
    private var crossSentToWatch = false
    private var crossBgTask: UIBackgroundTaskIdentifier = .invalid
    private var crossCoarseSent = false
    private var crossFineSent = false
    private var crossBgDoneReported = false

    /// 固件回 "SP,2,3" 成功 / "SPERR,*" 失败（K,7,<id> 由 BleLink 的分片队列消化）。
    func uploadBootSplash(_ rgb565: Data) {
        guard BleLink.shared.isReady, BleLink.shared.verified else {
            bootSplashUploadState = .failed("请先连接圆屏")
            AppErrorCenter.shared.show("开屏图上传失败：请先连接圆屏并完成配对")
            return
        }
        // 两条 bulk 上传共用一个进度回调与分片队列，串行进行（UI 上传中会禁用按钮，这里再兑现一层）。
        if case .uploading = bgUploadState { bootSplashUploadState = .failed("巡航背景正在上传，请稍候"); return }
        bootSplashUploadId = (bootSplashUploadId + 1) & 0xFF
        bootSplashUploadState = .uploading(0)
        BleLink.shared.onBulkProgress = { [weak self] type, sent, total in
            guard let self = self, type == NaviBridge.bootSplashUploadType, total > 0 else { return }
            let pct = min(99, Int(sent * 100 / total))
            if case .uploading = self.bootSplashUploadState { self.bootSplashUploadState = .uploading(pct) }
        }
        if let err = BleLink.shared.sendBulk(type: Self.bootSplashUploadType, id: bootSplashUploadId, data: rgb565) {
            bootSplashUploadState = .failed(err)
            BleLink.shared.onBulkProgress = nil
            AppErrorCenter.shared.show("开屏图上传失败：\(err)")
            return
        }
        bootSplashUploadTimer?.invalidate()
        bootSplashUploadTimer = Timer.scheduledTimer(withTimeInterval: 90, repeats: false) { [weak self] _ in
            guard let self = self else { return }
            if case .uploading = self.bootSplashUploadState {
                self.bootSplashUploadState = .failed("上传超时，请重试")
                BleLink.shared.onBulkProgress = nil
                AppErrorCenter.shared.show("开屏图上传失败：90 秒内未收到圆屏确认，请检查连接后重试")
            }
        }
    }

    /// 固件 commit 结果：成功只写 flash（下次开机生效，不切换任何运行时状态）。
    func bootSplashReply(ok: Bool, reason: String = "") {
        bootSplashUploadTimer?.invalidate(); bootSplashUploadTimer = nil
        BleLink.shared.onBulkProgress = nil
        if ok {
            bootSplashUploadState = .success
        } else {
            let msg = reason.isEmpty ? "上传失败" : reason
            bootSplashUploadState = .failed(msg)
            AppErrorCenter.shared.show("开屏图上传失败：\(msg)")
        }
    }

    /// 固件上传结果：成功切到"我的背景"；失败停在错误态，用户可重试。
    func bgUploadReply(ok: Bool, reason: String = "") {
        bgUploadTimer?.invalidate(); bgUploadTimer = nil
        BleLink.shared.onBulkProgress = nil
        if ok {
            bgUploadState = .success
            cruiseReply("BG", 2, 3)       // 分段控件切到"我的背景"，与固件自动切换一致
        } else {
            let msg = reason.isEmpty ? "上传失败" : reason
            bgUploadState = .failed(msg)
            AppErrorCenter.shared.show("上传失败：\(msg)")   // 固件 BGERR / 转码失败统一弹窗
        }
    }

    /// 巡航时的手机定位（WGS-84）→ 小地图位置、车速、测速牌跟踪
    /// PLAN-036 feedMap=false：模拟巡航不抓地图、不发地图块（精简仪表不显示地图）。
    /// 默认 true，真实巡航链路零变化。
    /// PLAN-052：内置模拟期间整个出口短路（#v / 路名反查 / 地图推送 / 停车计时全挡）。
    func onCruiseLocation(_ l: CLLocation, feedMap: Bool = true) {
        if cruiseLocalSim { return }
        if cruising { cruiseIdle.onFix(l) }
        if l.horizontalAccuracy < 0 || l.horizontalAccuracy > 100 { return }
        let g = MapGeo.wgsToGcj(l.coordinate.latitude, l.coordinate.longitude)
        myLat = g.lat; myLng = g.lng
        let kmh = l.speed >= 0 ? Int((l.speed * 3.6).rounded()) : 0
        speedKmhNow = kmh; uiSpeed = kmh
        if l.course >= 0 { cruiseHeading = l.course }
        if feedMap { MapFeeder.shared.onLocation(lat: g.lat, lng: g.lng, bearing: cruiseHeading, kmh: kmh) }
        let msg = "#v,\(kmh)"
        if msg != lastSpeedMsg { lastSpeedMsg = msg; BleLink.shared.send(msg) }
        // PLAN-034：巡航道路名——CLGeocoder 用 WGS-84 原始坐标反查，按距离/时间节流，固件 cnText 直画
        refreshCruiseRoad(with: l)
    }

    /// PLAN-034 巡航道路名：距上次 >200m 或 >30s 才反查一次，取 thoroughfare（道路名）。
    /// 用苹果 CLGeocoder（不需要高德 delegate），网络失败静默跳过，不影响其他巡航数据。
    private func refreshCruiseRoad(with loc: CLLocation) {
        if cruiseLocalSim { return }                 // PLAN-052：异步反查在途时也要挡
        guard cruising, !cruiseGeo.isGeocoding else { return }
        let moved = lastGeoLat.isFinite ? loc.distance(from: CLLocation(latitude: lastGeoLat, longitude: lastGeoLng)) : .infinity
        let elapsed = Date().timeIntervalSince(lastGeoAt)
        guard moved > 200 || elapsed > 30 else { return }
        lastGeoAt = Date(); lastGeoLat = loc.coordinate.latitude; lastGeoLng = loc.coordinate.longitude
        let token = cruiseGeocodeToken
        cruiseGeo.reverseGeocodeLocation(loc) { [weak self] marks, _ in
            guard let self = self, self.cruising, !self.cruiseLocalSim,
                  token == self.cruiseGeocodeToken else { return }
            let road = marks?.first?.thoroughfare ?? marks?.first?.name ?? ""
            // PLAN-041：不再按字符数过滤；长路名原样下发，由固件按像素缩放/滚动显示
            guard !road.isEmpty else { return }
            let cmd = "#CN," + road.replacingOccurrences(of: ",", with: " ")
            guard cmd != self.lastCruiseRoadMsg else { return }
            self.lastCruiseRoadMsg = cmd
            BleLink.shared.send(cmd)
        }
    }

    private func onCruiseTick() {
        // PLAN-052：内置模拟期间跳过停车自停——模拟数据不动真实定位，不该被真实静止误停
        if !cruiseLocalSim && cruiseIdle.shouldStop() { stopCruise(); info = "连续停车 10 分钟，巡航已自动结束"; return }
        trackCamera()
        let now = Date()
        let before = facPts.count
        facPts = facPts.filter { now.timeIntervalSince($0.value.at) <= 20 }
        var changed = facPts.count != before
        if let f = cruiseCamPts.first, now.timeIntervalSince(f.at) > 20 { cruiseCamPts = []; changed = true }
        if changed { pushCamMap() }
    }

    /// 巡航电子眼 / 道路设施：取出位置、类型、限速、距离，合并后发给圆屏
    fileprivate func onCruiseItems(_ items: [AMapNaviTrafficFacilityInfo], camerasOnly camCb: Bool, name: String) {
        if cruiseLocalSim { return }                 // PLAN-052：内置模拟期间挡真实 #CW
        let f = DateFormatter(); f.dateFormat = "HH:mm:ss"
        if items.isEmpty {
            if camCb { cruiseCamPts = [] } else { facPts = [:] }
            pushCamMap()
            cruiseRaw = "\(name)：0 个（\(f.string(from: Date()))）"
            return
        }
        let now = Date()
        var raw = ""
        var cams: [MapPt] = []
        var best: MapPt?, bestLat = 0.0, bestLng = 0.0
        if !camCb { facPts = [:] }
        for o in items {
            let type = o.boardcastType
            let spd = max(0, o.limitSpeed), dist = o.distance
            let asCam = camCb || FacTypes.isCamera(type)
            if raw.count < 260 { raw += "[\(asCam ? "眼" : FacTypes.name(type)) 类型\(type) \(spd > 0 ? "限速\(spd) " : "")\(dist)米] " }
            guard let c = o.coordinate, c.latitude != 0, dist <= 1000 else { continue }
            let lat = Double(c.latitude), lng = Double(c.longitude)
            guard let p = MapFeeder.shared.toFrame(lat, lng) else { continue }
            if asCam {
                let mp = MapPt(x: p.x, y: p.y, spd: spd, icon: FacTypes.camIcon(type, spd: spd), dist: dist, at: now)
                cams.append(mp)
                if spd > 0 && dist >= 0 && dist <= cameraRange && (best == nil || dist < best!.dist) { best = mp; bestLat = lat; bestLng = lng }
            } else {
                facPts["\(p.x / 5),\(p.y / 5),\(type)"] = MapPt(x: p.x, y: p.y, spd: 0, icon: FacTypes.icon(type), dist: dist, at: now)
            }
        }
        if camCb || !cams.isEmpty {
            cruiseCamPts = cams
            // 巡航中也显示测速牌（导航中由 updateCameraInfos 负责）
            if let b = best {
                lastCamAt = Date()
                if b.spd != camLimit || camLat != bestLat || camLng != bestLng { camMinDist = Int.max }
                camLimit = b.spd; camLat = bestLat; camLng = bestLng
                updateCamDist(b.dist)
            }
        }
        cruiseRaw = "\(name)：\(items.count) 个 \(raw)（\(f.string(from: Date()))）"
        pushCamMap()
        // PLAN-034：前方设施预警——取最近一条，用 FacTypes.name 拼中文，固件 cnText 直画
        sendCruiseWarning(items)
    }

    /// PLAN-034 前方设施预警：从设施列表取最近的一条（≤1000m），拼"类型 距离米"发 #CW。
    /// 两个巡航回调（电子眼 / 道路设施）都会调，这里统一按距离选最近的，去重后发。
    private func sendCruiseWarning(_ items: [AMapNaviTrafficFacilityInfo]) {
        var best: AMapNaviTrafficFacilityInfo?
        var bestDist = Int.max
        for o in items where o.distance >= 0 && o.distance <= 1000 {
            if o.distance < bestDist { bestDist = o.distance; best = o }
        }
        guard let b = best else { return }
        let text = "前方\(FacTypes.name(Int(b.boardcastType))) \(b.distance)米"
        let cmd = "#CW," + text
        guard cmd != lastCruiseWarnMsg else { return }
        lastCruiseWarnMsg = cmd
        BleLink.shared.send(cmd)
    }
}

/// 道路设施类型（高德 iOS SDK 的 boardcastType）→ 圆屏图标（16~25，和固件 CAM_ICONS 一致）：
///   16 急弯  17 学校  18 事故多发  19 注意行人  20 陡坡  21 村庄  22 窄桥  23 落石  24 隧道  25 注意（其他）
/// 摄像头类的设施按电子眼画：2 测速 1 监控 3 闯红灯 4 违章拍照 5 公交道 6 应急车道 7 非机动车道
enum FacTypes {
    private static let cams: [Int: Int] = [4: 2, 5: 4, 28: 1, 29: 5, 92: 3, 93: 6, 94: 7]
    static func isCamera(_ t: Int) -> Bool { cams[t] != nil }
    static func camIcon(_ t: Int, spd: Int) -> Int { spd > 0 ? 2 : (cams[t] ?? 0) }
    static func icon(_ t: Int) -> Int {
        switch t {
        case 22, 23, 24, 25: return 16          // 向左 / 向右急弯、反向弯路、连续弯路
        case 18: return 17                      // 学校
        case 14, 53: return 18                  // 事故易发、事故多发
        case 47, 48: return 20                  // 上 / 下陡坡
        case 16: return 21                      // 村庄
        case 38: return 22                      // 窄桥
        case 13, 42: return 23                  // 左侧 / 右侧落石
        case 58: return 24                      // 隧道
        default: return 25
        }
    }
    private static let ZH = ["急弯", "学校", "事故多发", "注意行人", "陡坡", "村庄", "窄桥", "落石", "隧道", "注意"]
    static func name(_ t: Int) -> String { ZH[icon(t) - 16] }
}

// MARK: - 高德回调
// 这些回调都写明了 Objective-C 方法名（@objc(...)），高德按这个名字找到并调用。
// 注意这里故意不写 “: AMapNaviDriveManagerDelegate” —— 写了的话 Swift 会要求方法名和 SDK 的 Swift 名字一字不差，
// 否则报 “Objective-C method ... provided by method ...” 冲突。协议在 NaviSessionCallbacks 中登记，
// 由带有会话编号的代理在主线程检查后转发；这里不再直接注册成 SDK 代理。

extension NaviBridge {

    // 路线规划成功（老版本 / 新版本 SDK 各一个名字）；导航中偏航重算成功也会走这里
    @objc(driveManagerOnCalculateRouteSuccess:)
    func mnRouteSuccessOld(_ m: AMapNaviDriveManager) { routeDone() }
    @objc(driveManager:onCalculateRouteSuccessWithType:)
    func mnRouteSuccessNew(_ m: AMapNaviDriveManager, type: Int) { routeDone() }

    private func routeDone() {
        // 高德新旧两种“算路成功”回调可能都来一次：只处理第一次
        if Date().timeIntervalSince(lastRouteDoneAt) < 0.5 { return }
        lastRouteDoneAt = Date()
        if navigating {                              // 导航中的重新规划（偏航、拥堵、按分享路线回去）
            setRerouting(false)
            ShareGuide.shared.onCalcDone(ok: true)
            return
        }
        if !calculating && routeReady { return }     // 新旧两种回调可能都来一次，只处理第一次
        if destLat.isNaN { return }                  // 规划途中点了“换目的地”：结果不要了
        calculating = false
        routeReady = true
        planFailed = false
        let routes = manager.naviRoutes ?? [:]
        let ids = (manager.naviRouteIDs ?? []).map { $0.intValue }.filter { routes[NSNumber(value: $0)] != nil }
        var opts: [RouteOption] = []
        for (i, id) in (ids.isEmpty ? [manager.naviRouteID] : ids).prefix(3).enumerated() {
            guard let r = routes[NSNumber(value: id)] ?? (id == manager.naviRouteID ? manager.naviRoute : nil) else { continue }
            let label = r.routeLabels?.first(where: { !$0.content.isEmpty })?.content ?? (i == 0 ? "推荐" : "方案\(i + 1)")
            opts.append(RouteOption(id: id, label: label, timeS: r.routeTime, length: r.routeLength,
                                    lights: r.routeTrafficLightCount, toll: r.routeTollCost,
                                    coords: r.routeCoordinates.map { CLLocationCoordinate2D(latitude: Double($0.latitude), longitude: Double($0.longitude)) }))
        }
        routeOptions = opts
        info = opts.count > 1 ? "规划好了 \(opts.count) 条路线，点卡片选一条" : "路线规划好了"
        if let f = opts.first { select(routeID: f.id) }
    }

    @objc(driveManager:onCalculateRouteFailure:)
    func mnRouteFail(_ m: AMapNaviDriveManager, error: NSError?) {
        if navigating {
            setRerouting(false)
            extraInfo = "重新规划失败：\(error?.localizedDescription ?? "未知原因")"
            ShareGuide.shared.onCalcDone(ok: false)
            return
        }
        calculating = false
        routeReady = false
        planFailed = true
        info = "路线规划失败：\(error?.localizedDescription ?? "未知原因")（\(error?.code ?? 0)）"
    }

    // 播报文字 → 我们自己念（压低音乐）
    @objc(driveManager:playNaviSoundString:soundStringType:)
    func mnSound(_ m: AMapNaviDriveManager, text: String?, type: Int) {
        if let t = text { Speech.shared.speak(t) }
    }

    @objc(driveManagerIsNaviSoundPlaying:)
    func mnSoundPlaying(_ m: AMapNaviDriveManager) -> Bool { Speech.shared.isSpeaking }

    @objc(driveManagerOnArrivedDestination:)
    func mnArrived(_ m: AMapNaviDriveManager) { finish("A,0", "已到达目的地", event: .destination) }

    @objc(driveManagerDidEndEmulatorNavi:)
    func mnEmuEnd(_ m: AMapNaviDriveManager) { finish("A,0", "模拟导航结束", event: .emulator) }

    @objc(driveManagerNeedRecalculateRouteForYaw:)
    func mnYaw(_ m: AMapNaviDriveManager) { setRerouting(true); ShareGuide.shared.onYaw() }

    @objc(driveManagerNeedRecalculateRouteForTrafficJam:)
    func mnJam(_ m: AMapNaviDriveManager) { setRerouting(true) }

    // GPS 信号强弱：2 = 弱
    @objc(driveManager:updateGPSSignalStrength:)
    func mnGps(_ m: AMapNaviDriveManager, strength: Int) { setGpsWeak(strength == 2) }

    // 高德发现更快的路线
    @objc(driveManager:onSuggestChangeMainNaviRoute:)
    func mnSuggest(_ m: AMapNaviDriveManager, info s: AMapNaviSuggestChangeMainNaviRouteInfo?) {
        guard let s = s, let r = s.backupRoute else { return }
        let min = max(1, (s.savingTime + 30) / 60)
        suggestRoute = r
        uiSuggestMin = min
        BleLink.shared.send("#h,\(min)")
        extraInfo = "发现更快路线，能省约 \(min) 分钟"
        suggestTimer?.invalidate()
        suggestTimer = Timer.scheduledTimer(withTimeInterval: 30, repeats: false) { [weak self] _ in self?.clearSuggest() }
    }

    // 每秒一次的导航信息
    @objc(driveManager:updateNaviInfo:)
    func mnNaviInfo(_ m: AMapNaviDriveManager, info n: AMapNaviInfo?) {
        guard arrival.acceptsGuidance(arrival.generation), let n = n else { return }
        let icon = n.iconType.rawValue
        let dir = NaviBridge.iconToDir(icon)
        let step = n.currentSegmentIndex
        // PLAN-046：导航指纹（仅数值，用于对齐前后台同路段是否经过同一路口）
        MapPipelineTrace.event("nav-info", ["step": step, "icon": icon,
            "segRemain": Int(n.segmentRemainDistance), "routeRemain": Int(n.routeRemainDistance)])
        curDir = dir
        // 路线变化（新规划、偏航重算）时把整条路线连同红绿灯发给小地图
        var newRoute = false
        if let r = manager.naviRoute {
            cachedRouteLength = r.routeLength
            let rk = "\(manager.naviRouteID):\(r.routeUID):\(r.routeLength)"
            if rk != lastRouteKey {
                let coords = r.routeCoordinates.map { (lat: Double($0.latitude), lng: Double($0.longitude)) }
                if MapFeeder.shared.onRoute(key: rk, coords: coords, lights: routeLights(r)) {
                    lastRouteKey = rk
                    newRoute = true
                }
            }
            let ak = "\(rk):\(step):\(icon)"
            if ak != angleKey { angleKey = ak; curAngle = turnAngle(step: step, icon: icon, dir: dir) }
            updateRouteFacilities(r, key: rk, remain: n.routeRemainDistance)
        }
        uiRemainM = n.routeRemainDistance; uiRemainS = n.routeRemainTime
        let totalM = manager.naviRoute?.routeLength ?? cachedRouteLength
        baseDist = n.segmentRemainDistance
        baseAt = Date()
        pushNav(dir, n.segmentRemainDistance, real: true)
        updateTexts(dir: dir, curRoad: n.currentRoadName ?? "", nextRoad: n.nextRoadName ?? "",
                    remainM: n.routeRemainDistance, remainS: n.routeRemainTime, lights: n.routeRemainTrafficLightCount,
                    totalM: totalM)
        if newRoute {                                   // 新路线：等 #NA（新总长）发出后再重发路况 #u/#U，固件清桶后立即补回
            lastJamMsg = ""
            pushTraffic(nil)
        }
        lightBase = nextLightDist(step: step, curLink: n.currentLinkIndex, stepRemain: n.segmentRemainDistance) ?? -1
        lightAt = Date()
        pushLight(lightBase)
        pushLightsToTurn(lightsBeforeTurn(step: step, curLink: n.currentLinkIndex))
        setRerouting(false)                             // 有新的导航信息 = 重新规划好了
        info = "图标 \(icon) → \(dir)（角度 \(curAngle.map(String.init) ?? "无")），还有 \(n.segmentRemainDistance) 米" +
            (lightBase >= 0 ? "，红绿灯 \(lightBase) 米" : "")
    }

    // 位置和车速 → 圆屏车速、小地图位置
    @objc(driveManager:updateNaviLocation:)
    func mnLocation(_ m: AMapNaviDriveManager, location l: AMapNaviLocation?) {
        guard arrival.acceptsGuidance(arrival.generation), let l = l, !cruising else { return }     // 巡航时用手机定位（onCruiseLocation）
        updateTunnel(l, manager: m)
        let kmh = max(0, l.speed)
        speedKmhNow = kmh
        speedMps = emuPaused ? 0 : Double(kmh) / 3.6
        uiSpeed = kmh
        if let c = l.coordinate {
            myLat = Double(c.latitude); myLng = Double(c.longitude)
            if let p = tripPosition { let d = Self.distM(p.lat,p.lng,myLat,myLng); if d < 300 { tripMeters += d } }
            tripPosition = (myLat,myLng); tripMaxKmh = max(tripMaxKmh,kmh)
            ShareGuide.shared.onLocation(myLat, myLng)
            MapFeeder.shared.onLocation(lat: myLat, lng: myLng, bearing: l.heading, kmh: kmh)
        }
        let msg = "#v,\(kmh)"
        if msg != lastSpeedMsg { lastSpeedMsg = msg; BleLink.shared.send(msg) }
    }

    private func updateTunnel(_ location: AMapNaviLocation, manager: AMapNaviDriveManager) {
        let settings = Settings.shared
        guard location.isMatchNaviPath, location.accuracy.isFinite,
              location.accuracy >= 0, location.accuracy <= 50,
              let date = location.timestamp, abs(date.timeIntervalSinceNow) <= 5,
              let coordinate = location.coordinate,
              MotorRequest.valid(Double(coordinate.latitude), Double(coordinate.longitude)),
              let route = manager.naviRoute else {
            settings.updateTunnel(.unknown)
            return
        }
        // Repeated SDK fixes must not count as fresh entry/exit confirmations.
        guard date > lastTunnelFix else { return }
        lastTunnelFix = date
        let segments = route.routeSegments ?? []
        let segmentIndex = Int(location.currentSegmentIndex), linkIndex = Int(location.currentLinkIndex)
        guard segments.indices.contains(segmentIndex) else { settings.updateTunnel(.unknown); return }
        let links = segments[segmentIndex].links ?? []
        guard links.indices.contains(linkIndex) else { settings.updateTunnel(.unknown); return }
        let key = "\(manager.naviRouteID):\(route.routeUID):\(route.routeLength)"
        if key != tunnelRouteKey {
            tunnelRouteKey = key
            tunnelPath = TunnelRoute(segments: segments.map { segment in
                (segment.links ?? []).map { TunnelRoute.Link(metres: Double($0.length), isTunnel: (0...4).contains($0.linkType.rawValue) ? $0.linkType == .underPass : nil) }
            })
            settings.updateTunnel(.unknown)
        }
        let link = links[linkIndex]
        let coordinates = link.coordinates ?? []
        let pointIndex = Int(location.currentPointIndex)
        var remaining: Double?
        if coordinates.indices.contains(pointIndex), coordinates[pointIndex...].allSatisfy({
            MotorRequest.valid(Double($0.latitude), Double($0.longitude))
        }) {
            let nextIndex = min(pointIndex + 1, coordinates.count - 1)
            let next = coordinates[nextIndex]
            var distance = Self.distM(Double(coordinate.latitude), Double(coordinate.longitude), Double(next.latitude), Double(next.longitude))
            for i in nextIndex..<(coordinates.count - 1) {
                let a = coordinates[i], b = coordinates[i + 1]
                distance += Self.distM(Double(a.latitude), Double(a.longitude), Double(b.latitude), Double(b.longitude))
            }
            // Geometry and the SDK's integer link length have different rounding.
            if distance.isFinite, distance <= Double(link.length) + max(5, location.accuracy) {
                remaining = min(Double(link.length), distance)
            }
        }
        let evidence = tunnelPath?.evidence(segment: segmentIndex, link: linkIndex, metresToEndOfLink: remaining) ?? .unknown
        settings.updateTunnel(evidence)
    }

    // 电子眼：测速牌取按车速提前范围内最近的一个有限速的；前方 1 公里内的都画在小地图上
    @objc(driveManager:updateCameraInfos:)
    func mnCameras(_ m: AMapNaviDriveManager, cams: [AMapNaviCameraInfo]?) {
        let list = cams ?? []
        var best: AMapNaviCameraInfo?
        var raw = ""
        var pts: [MapPt] = []
        for c in list {
            let t = c.cameraType.rawValue
            if raw.count < 240 {
                let name = NaviBridge.CAM_NAMES[safe: NaviBridge.camIcon(t)] ?? "电子眼"
                raw += "[类型\(t)(\(name)) 限速\(c.cameraSpeed) \(c.distance)米] "
            }
            if c.cameraSpeed > 0 && c.distance >= 0 && c.distance <= cameraRange && (best == nil || c.distance < best!.distance) { best = c }
            if c.distance >= 0 && c.distance <= 1000, let p = c.coordinate,
               let fp = MapFeeder.shared.toFrame(Double(p.latitude), Double(p.longitude)) {
                pts.append(MapPt(x: fp.x, y: fp.y, spd: max(0, c.cameraSpeed), icon: NaviBridge.camIcon(t), dist: c.distance))
            }
        }
        camPts = pts
        pushCamMap()
        let f = DateFormatter(); f.dateFormat = "HH:mm:ss"
        camRaw = "\(list.count) 个：\(raw)（\(f.string(from: Date()))）"
        lastCamAt = Date()
        if let b = best, let p = b.coordinate {
            // 新的（或同一个）测速点：开始跟踪
            let lat = Double(p.latitude), lng = Double(p.longitude)
            if b.cameraSpeed != camLimit || lat != camLat || lng != camLng { camMinDist = Int.max }   // 换了一个测速点
            camLimit = b.cameraSpeed; camLat = lat; camLng = lng
            updateCamDist(b.distance)
        } else if list.isEmpty {
            clearCamera()      // 高德明确告诉我们前方没有电子眼
        }
        // 列表里有电子眼但都不在提醒范围内 / 没有限速：保持当前正在跟踪的那个（如果有）
    }

    // 车道
    @objc(driveManager:showLaneBackInfo:laneSelectInfo:)
    func mnLaneShow(_ m: AMapNaviDriveManager, back: String?, select: String?) {
        onLanes(back: back ?? "", select: select ?? "")
    }

    @objc(driveManagerHideLaneInfo:)
    func mnLaneHide(_ m: AMapNaviDriveManager) {
        uiLaneImage = nil
        if lastLaneMsg != "#j" { lastLaneMsg = "#j"; BleLink.shared.send("#j") }
    }

    @objc(driveManager:showCrossImage:)
    func mnCrossShow(_ m: AMapNaviDriveManager, image: UIImage?) {
        let bg = UIApplication.shared.applicationState != .active
        let sz = image.map { "\(Int($0.size.width))x\(Int($0.size.height))" } ?? "nil"
        print("[cross] show bg=\(bg) size=\(sz) ready=\(BleLink.shared.isReady) verified=\(BleLink.shared.verified)")
        MapPipelineTrace.event("cross-show", ["bg": bg, "hasImage": image != nil, "ready": BleLink.shared.isReady, "verified": BleLink.shared.verified])
        // Native UI can consume this image and emit nil; only an explicit hide clears it.
        if let image = image {
            uiCrossImage = image
            sendCrossToWatch(image)          // PLAN-040：路口放大图下发圆屏（粗图 type=9 先、全图 type=8 后）
        }
    }

    @objc(driveManagerHideCrossImage:)
    func mnCrossHide(_ m: AMapNaviDriveManager) {
        let bg = UIApplication.shared.applicationState != .active
        print("[cross] hide bg=\(bg) sent=\(crossSentToWatch)")
        MapPipelineTrace.event("cross-hide", ["bg": bg, "ready": BleLink.shared.isReady])
        uiCrossImage = nil
        dropCrossOnWatch()                   // PLAN-040：#XH，圆屏立刻撤下放大图卡片
    }

    // MARK: - PLAN-040 路口放大图下发（粗图 type=9 先到、全图 type=8 后到；固件仅 style 2 显示，图只存 PSRAM 不写 flash）

    /// 后台线程把 UIImage 压成两段：粗图 100×64（约 1 KB，先出现）+ 全图 300×192（4~10 KB，随后替换）；
    /// 回主线程按顺序入 bulkQ（type=9 的包先 append，type=8 的包在后，FIFO 发完粗图才发全图）。
    /// 编码期间又来了新图 / 收起 / 会话结束（crossEncodeGen 变了）就丢弃旧结果。
    private func sendCrossToWatch(_ image: UIImage) {
        guard BleLink.shared.isReady, BleLink.shared.verified else {
            endCrossBgTask()
            print("[cross] skip: link not ready/verified")
            MapPipelineTrace.event("cross-skip", ["ready": BleLink.shared.isReady, "verified": BleLink.shared.verified])
            return
        }
        // 新图作废旧图的保活；同 type 新包会替换旧队列，旧后台任务不再需要
        endCrossBgTask()
        crossEncodeGen &+= 1
        let gen = crossEncodeGen
        crossCoarseSent = false
        crossFineSent = false
        crossBgDoneReported = false
        // 后台/锁屏收到图时申请执行时间，并一直保持到粗图+全图的分片全部真正写出（不只是入队）
        if UIApplication.shared.applicationState != .active {
            crossBgTask = UIApplication.shared.beginBackgroundTask(withName: "cross-image") { [weak self] in
                self?.endCrossBgTask()
            }
            let got = crossBgTask != .invalid
            print("[cross] bgTask=\(got) remain=\(UIApplication.shared.backgroundTimeRemaining)")
            MapPipelineTrace.event("cross-bgtask", ["bgTask": got, "remain": UIApplication.shared.backgroundTimeRemaining])
            // 兜底：异常情况下 10 秒后释放，避免后台任务泄漏
            DispatchQueue.main.asyncAfter(deadline: .now() + 10) { [weak self] in
                guard let self = self, self.crossEncodeGen == gen else { return }
                self.endCrossBgTask()
            }
        }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            guard let pair = CrossImageEncoder.encodePair(image) else {
                print("[cross] encode failed")
                MapPipelineTrace.event("cross-encode-failed", ["gen": gen])
                DispatchQueue.main.async { [weak self] in self?.endCrossBgTask() }
                return
            }
            DispatchQueue.main.async {
                guard let self = self, self.crossEncodeGen == gen,
                      BleLink.shared.isReady, BleLink.shared.verified else {
                    print("[cross] drop stale/unready gen=\(gen)")
                    MapPipelineTrace.event("cross-drop", ["gen": gen, "ready": BleLink.shared.isReady])
                    self?.endCrossBgTask()
                    return
                }
                self.crossCoarseId = (self.crossCoarseId + 1) & 0xFF
                self.crossImageId = (self.crossImageId + 1) & 0xFF
                let coarseId = self.crossCoarseId, fineId = self.crossImageId
                // 两段都真正写到 BLE 后才释放后台任务（同一时刻只跟踪最新一代图）
                BleLink.shared.onCrossBulkFinished = { [weak self] type, id in
                    guard let self = self, self.crossEncodeGen == gen, !self.crossBgDoneReported else { return }
                    if type == CrossImageEncoder.coarseBulkType, id == coarseId { self.crossCoarseSent = true }
                    if type == CrossImageEncoder.bulkType, id == fineId { self.crossFineSent = true }
                    if self.crossCoarseSent && self.crossFineSent {
                        self.crossBgDoneReported = true
                        print("[cross] bg-done gen=\(gen)")
                        MapPipelineTrace.event("cross-bg-done", ["gen": gen])
                        self.endCrossBgTask()
                    }
                }
                let okCoarse = BleLink.shared.sendBulk(type: CrossImageEncoder.coarseBulkType,
                                                       id: coarseId, data: pair.coarse) == nil
                let okFine = BleLink.shared.sendBulk(type: CrossImageEncoder.bulkType,
                                                     id: fineId, data: pair.fine) == nil
                if okCoarse || okFine { self.crossSentToWatch = true }
                else { self.endCrossBgTask() }
                print("[cross] queued coarse=\(pair.coarse.count)B fine=\(pair.fine.count)B ok=\(okCoarse)/\(okFine)")
                MapPipelineTrace.event("cross-queued", ["coarse": pair.coarse.count, "fine": pair.fine.count, "okCoarse": okCoarse, "okFine": okFine, "gen": gen])
            }
        }
    }

    private func endCrossBgTask() {
        guard crossBgTask != .invalid else { return }
        UIApplication.shared.endBackgroundTask(crossBgTask)
        crossBgTask = .invalid
    }

    /// 收起圆屏上的放大图：作废正在编码的图；曾下发过才发 #XH（避免无谓文本帧）。
    private func dropCrossOnWatch() {
        crossEncodeGen &+= 1
        crossBgDoneReported = false
        endCrossBgTask()
        guard crossSentToWatch else { return }
        crossSentToWatch = false
        if BleLink.shared.isReady, BleLink.shared.verified { BleLink.shared.send("#XH") }
    }

    // 巡航：道路设施（可能也带摄像头）、前方电子眼、巡航信息
    @objc(driveManager:updateTrafficFacilities:)
    func mnFacilities(_ m: AMapNaviDriveManager, list: [AMapNaviTrafficFacilityInfo]?) {
        if cruising { onCruiseItems(list ?? [], camerasOnly: false, name: "道路设施") }
    }

    @objc(driveManager:updateCruiseElecCameraInfos:)
    func mnCruiseCams(_ m: AMapNaviDriveManager, list: [AMapNaviTrafficFacilityInfo]?) {
        if cruising { onCruiseItems(list ?? [], camerasOnly: true, name: "电子眼") }
    }

    @objc(driveManager:updateCruiseInfo:)
    func mnCruiseInfo(_ m: AMapNaviDriveManager, info c: AMapNaviCruiseInfo?) {
        guard cruising, !cruiseLocalSim, let c = c else { return }   // PLAN-052：挡真实 #JL
        info = "巡航中：已走 \(NaviBridge.distText(c.cruisingDriveDistance))，\(NaviBridge.durText(c.cruisingDriveTime))"
        // PLAN-034：巡航里程(米)/时长(秒)发圆屏，固件 cnText 画在底部
        let distM = max(0, Int(c.cruisingDriveDistance))
        let durS = max(0, Int(c.cruisingDriveTime))
        let cmd = "#JL,\(distM),\(durS)"
        if cmd != lastCruiseJLMsg { lastCruiseJLMsg = cmd; BleLink.shared.send(cmd) }
    }

    // 路况光柱更新
    @objc(driveManager:updateTrafficStatus:)
    func mnTraffic(_ m: AMapNaviDriveManager, status: [AMapNaviTrafficStatus]?) {
        print("[traffic] cb n=\(status?.count ?? -1) navigating=\(navigating)")
        MapPipelineTrace.event("traffic-cb", ["cbN": status?.count ?? -1, "navigating": navigating])
        if navigating { pushTraffic(status) }
    }
}
