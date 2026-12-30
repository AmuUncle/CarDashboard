import Foundation

/// 驾车路线偏好（路线选项，默认「默认」）。对应高德导航 SDK 的多路线驾车策略：
/// 默认 = 高德地图默认（躲避拥堵、路程较短、尽量缩短时间，策略 10）；其余四项为单选偏好。
enum RoutePreference: Int, CaseIterable, Identifiable {
    case standard = 0, avoidCongestion, avoidHighway, avoidCost, prioritiseHighway
    var id: Int { rawValue }
    var title: String {
        switch self {
        case .standard: return "默认"
        case .avoidCongestion: return "躲避拥堵"
        case .avoidHighway: return "不走高速"
        case .avoidCost: return "不走收费"
        case .prioritiseHighway: return "高速优先"
        }
    }
    /// 路线选项里的一行说明
    var detail: String {
        switch self {
        case .standard: return "同高德地图默认：躲避拥堵、路程较短、尽量缩短时间"
        case .avoidCongestion: return "按实时路况尽量避开拥堵路段"
        case .avoidHighway: return "不走高速，可能走其他收费路段"
        case .avoidCost: return "尽量少收费，优先免费道路"
        case .prioritiseHighway: return "优先选择高速路段"
        }
    }
    var usesAvoidCongestion: Bool { self == .avoidCongestion }
    var usesAvoidHighway: Bool { self == .avoidHighway }
    var usesAvoidCost: Bool { self == .avoidCost }
    var prefersHighway: Bool { self == .prioritiseHighway }
}

/// 版本：跟随 App 版本（见 Config.swift）
///
/// 圆屏相关的设置（存在手机里，连上圆屏时发过去）
final class Settings: ObservableObject {
    static let shared = Settings()
    private let ud = UserDefaults.standard

    /// 风格编号（和固件一样）；列表顺序
    static let themeOrder = [1, 0, 5, 11, 2, 3, 4, 6, 7, 8, 9, 10]
    static func themeName(_ t: Int) -> String {
        switch t {
        case 11: return "龙珠雷达"
        case 0: return "原版"; case 2: return "GTA5"; case 3: return "赛博朋克"; case 4: return "复古纸地图"
        case 5: return "极简黑白"; case 6: return "蓝图"; case 7: return "掌机像素"; case 8: return "雷达"
        case 9: return "寻宝罗盘"; case 10: return "卫星图"; default: return "罪恶都市"
        }
    }
    /// iOS v0.6 风格的一句话说明（和安卓版一样）
    static func themeDesc(_ t: Int) -> String {
        switch t {
        case 11: return "绿色雷达、路线与目标；不下载底图"
        case 0: return "高德默认底图与标注，按圆屏16色传输"
        case 2: return "深色地面、浅色道路、紫色路线，可叠加建筑"
        case 3: return "深色地面、青色道路、淡黄点状路线，可叠加建筑"
        case 4: return "米黄纸色，白天太阳下最清楚；夜间配色时自动换成霓虹"
        case 5: return "独立黑白道路网和导航路线，不含建筑、绿地、水面和文字"
        case 6: return "深蓝底 + 跟着地图走的网格"
        case 7: return "老掌机的 4 色绿屏，大像素，帧率更高"
        case 8: return "墨绿单色 + 转动的扫描线和距离圈"
        case 9: return "六边形网格、罗盘刻度、目的地菱形脉冲"
        case 10: return "高德卫星照片（数据大，范围小一些；要填高德 key）"
        default: return "浅色街区、深色道路、粉紫路线，可叠加建筑（默认）"
        }
    }

    static let bootBrands = ["HYC 默认", "本田 Honda", "雅马哈 Yamaha", "铃木 Suzuki", "川崎 Kawasaki", "宝马 BMW", "杜卡迪 Ducati", "KTM", "凯旋 Triumph", "哈雷 Harley-Davidson", "阿普利亚 Aprilia", "春风 CFMOTO", "钱江 QJMOTOR", "无极 VOGE", "升仕 ZONTES", "贝纳利 Benelli", "皇家恩菲尔德 Royal Enfield", "关闭开机动画"]
    @Published var bootBrand = UserDefaults.standard.integer(forKey: "boot_brand") {
        didSet { ud.set(bootBrand, forKey: "boot_brand"); syncBootBrand() }
    }
    @Published var bootStatus = "连接圆屏后自动同步"
    func syncBootBrand() {
        bootStatus = "等待圆屏确认（需支持开机动画的固件）"
        BleLink.shared.send("#BOOT,\(bootBrand)")
    }
    func bootReply(_ id: Int) {
        bootStatus = id == bootBrand ? "已保存，下次开机生效" : "保存失败，请重新选择"
    }

    @Published var theme: Int {
        didSet {
            ud.set(theme, forKey: "map_theme")
            BleLink.shared.send(MapStyleTransfer.command(theme))
            // 卫星图和普通地图的数据不一样：切换时重新下载
            if oldValue != theme {
                MapSampleReport.shared.failIfWaiting("风格已切换，请重新生成对照图。")
                MapFeeder.shared.resetChunk()
            }
        }
    }
    // iOS v0.2 小地图
    @Published var mapOn: Bool {
        didSet {
            ud.set(mapOn, forKey: "map_on")
            BleLink.shared.send(mapOn ? "#m,1" : "#m,0")
            MapFeeder.shared.resetChunk()
            if mapOn { MapFeeder.shared.resendAll() }
        }
    }
    @Published var buildings: Bool = MapDefaults.buildings() {
        didSet { ud.set(buildings, forKey: "map_buildings"); MapFeeder.shared.resetChunk() }
    }
    @Published private(set) var mapSource: Int { didSet { ud.set(mapSource, forKey: "map_src"); MapFeeder.shared.resetChunk() } }
    /// 走过的路线：1 变灰，2 擦除
    @Published var trail: Int { didSet { ud.set(trail, forKey: "map_trail"); BleLink.shared.send("#r,\(trail)") } }
    /// 清爽模式：小地图保留，去掉红绿灯、电子眼、安全提示、测速牌和行程信息
    @Published var clean: Bool { didSet { ud.set(clean, forKey: "clean_mode"); BleLink.shared.send(clean ? "#w,1" : "#w,0") } }
    /// 圆屏方向（度，0~359，顺时针）。iOS v0.5 起 360° 可调：发 "#R,最接近的90°档,角度"，
    /// 固件 v7.10.1 起解析第二项精确角度；旧固件只认第一项，转到最接近的 90°
    @Published var rotationDeg: Int { didSet { ud.set(rotationDeg, forKey: "screen_rot_deg"); sendRotation() } }
    var rotationMsg: String {
        let d = ((rotationDeg % 360) + 360) % 360
        return "#R,\(((d + 45) / 90) & 3),\(d)"
    }
    private var rotTimer: Timer?
    private var rotLastSent = Date.distantPast
    /// 转圆盘时最多每 0.15 秒发一次（圆屏跟着手指实时转，又不会每一度都发），停下时补发最后的角度
    private func sendRotation() {
        rotTimer?.invalidate()
        let wait = 0.15 - Date().timeIntervalSince(rotLastSent)
        if wait <= 0 {
            rotLastSent = Date()
            BleLink.shared.send(rotationMsg)
            return
        }
        rotTimer = Timer.scheduledTimer(withTimeInterval: wait, repeats: false) { [weak self] _ in
            guard let self = self else { return }
            self.rotLastSent = Date()
            BleLink.shared.send(self.rotationMsg)
        }
    }
    /// 手动亮度（关掉“亮度自动”时用）
    @Published var brightness: Double { didSet { ud.set(brightness, forKey: "bright"); if !brightAuto { sendBrightness() } } }
    /// iOS v0.4 亮度跟着昼夜自动（和安卓版一样：日出后用白天亮度，日落后用夜间亮度）
    @Published var brightAuto: Bool { didSet { ud.set(brightAuto, forKey: "bright_auto"); sendBrightness() } }
    @Published var brightDay: Double { didSet { ud.set(brightDay, forKey: "bright_day"); if brightAuto { sendBrightness() } } }
    @Published var brightNight: Double { didSet { ud.set(brightNight, forKey: "bright_night"); if brightAuto || tunnelDimmed { sendBrightness() } } }
    @Published var tunnelAuto: Bool {
        didSet {
            ud.set(tunnelAuto, forKey: "tunnel_auto")
            if oldValue != tunnelAuto { resetTunnel() }
        }
    }
    @Published private(set) var tunnelDimmed = false
    private var tunnelPolicy = TunnelDimmingPolicy()
    private var tunnelOverride: Bool?

    func updateTunnel(_ evidence: TunnelEvidence, now: TimeInterval = ProcessInfo.processInfo.systemUptime) {
        guard tunnelAuto else { return }
        let wasDimmed = tunnelPolicy.isDimmed
        let dimmed = tunnelPolicy.update(evidence, now: now)
        if wasDimmed && !dimmed { tunnelOverride = nil }
        refreshTunnel()
    }

    func toggleTunnelMode() { setTunnelMode(!tunnelDimmed) }

    func setTunnelMode(_ dimmed: Bool) {
        tunnelOverride = dimmed == (tunnelAuto && tunnelPolicy.isDimmed) ? nil : dimmed
        refreshTunnel()
    }

    func resetTunnel() {
        tunnelPolicy.reset()
        tunnelOverride = nil
        fadeTimer?.invalidate()
        fadeTimer = nil
        fadeTarget = nil
        refreshTunnel()
    }

    private func refreshTunnel() {
        let dimmed = tunnelOverride ?? (tunnelAuto && tunnelPolicy.isDimmed)
        if tunnelDimmed != dimmed {
            brightTimer?.invalidate()
            brightTimer = nil
            tunnelDimmed = dimmed
        }
        applyDayNight()
    }
    @Published var brightDesc = ""
    /// 夜间配色：0 自动（按当地日出日落切换），1 一直白天，2 一直夜间（iOS v0.3 起；原来只有开 / 关）
    @Published var nightMode: Int { didSet { ud.set(nightMode, forKey: "night_mode"); applyDayNight(force: true) } }
    @Published var nightDesc = ""                   // 例如“日出 06:12，日落 18:40”
    /// 现在用不用夜间配色（按上面的设置算出来的）；手机上的导航地图、选路线地图也跟着它切换白天 / 夜间样式
    @Published private(set) var paletteNight = false
    /// 驾车路线偏好（路线选项：默认 / 躲避拥堵 / 不走高速 / 不走收费 / 高速优先）；分享路线偏航重算也沿用
    @Published var routePreference: RoutePreference { didSet { ud.set(routePreference.rawValue, forKey: "route_pref") } }

    // MARK: - 车牌（我的 › 通用 › 车牌；存本机，算路时通过高德 AMapNaviVehicleInfo 规避限行）

    /// 已配置车牌（本机 UserDefaults，JSON 存在 `plates_v1`）
    @Published var plates: [PlateVehicle] = [] { didSet { savePlates() } }
    /// 默认车牌 id（nil = 取列表第一块）
    @Published var defaultPlateID: UUID? = nil { didSet { ud.set(defaultPlateID?.uuidString, forKey: "plate_default") } }
    /// 本次规划的「车牌限行」开关与「本次使用」选择：只在内存里，每次进入规划页 resetPlanPlate() 回到默认车牌
    @Published var planPlateRestricted = true
    @Published var planPlateChoice: PlanPlateChoice = .followDefault

    var defaultPlate: PlateVehicle? {
        if let id = defaultPlateID, let p = plates.first(where: { $0.id == id }) { return p }
        return plates.first
    }

    /// 本次算路实际生效的车牌：限行关闭 / 本次不使用 / 未配置车牌时为 nil
    var activePlanPlate: PlateVehicle? {
        guard planPlateRestricted, !plates.isEmpty else { return nil }
        switch planPlateChoice {
        case .followDefault: return defaultPlate
        case .none: return nil
        case .plate(let id): return plates.first(where: { $0.id == id }) ?? defaultPlate
        }
    }

    /// 交给高德算路的载荷（NaviBridge.applyPlanPlate 在每次 calculateDriveRoute 前读取）
    var activePlatePayload: (vehicleId: String, type: Int)? {
        guard let p = activePlanPlate else { return nil }
        return (p.vehicleId, p.amapType)
    }

    /// 进入规划页：有默认车牌就自动开启车牌限行并选默认车牌；手动关闭 / 临时换牌只在本次规划生效
    func resetPlanPlate() {
        planPlateRestricted = defaultPlate != nil
        planPlateChoice = .followDefault
    }

    /// 新增或修改车牌；makeDefault = true 时设为默认车牌
    func upsertPlate(_ plate: PlateVehicle, makeDefault: Bool) {
        if let i = plates.firstIndex(where: { $0.id == plate.id }) { plates[i] = plate } else { plates.append(plate) }
        if makeDefault || defaultPlateID == nil { defaultPlateID = plate.id }
    }

    func setDefaultPlate(_ id: UUID) {
        guard plates.contains(where: { $0.id == id }) else { return }
        defaultPlateID = id
    }

    /// 删除车牌：删的是默认车牌时自动顺延为第一块；删除空后默认 nil
    func deletePlate(_ id: UUID) {
        plates.removeAll { $0.id == id }
        if defaultPlateID == id || (defaultPlateID != nil && !plates.contains(where: { $0.id == defaultPlateID })) {
            defaultPlateID = plates.first?.id
        }
        if planPlateChoice == .plate(id) { planPlateChoice = .followDefault }
    }

    private func savePlates() {
        if let data = try? JSONEncoder().encode(plates) {
            ud.set(data, forKey: "plates_v1")
        } else {
            ud.removeObject(forKey: "plates_v1")
        }
    }
    @Published var curve: Bool { didSet { ud.set(curve, forKey: "map_curve"); BleLink.shared.send(curve ? "#Q,1" : "#Q,0") } }
    @Published var duck: Bool { didSet { ud.set(duck, forKey: "voice_duck") } }
    /// iOS v0.6 导航播报静音（导航画面上的按钮，下次还记得）
    @Published var musicHID: Bool = UserDefaults.standard.object(forKey: "music_hid") as? Bool ?? true {
        didSet {
            ud.set(musicHID, forKey: "music_hid")
            MusicBridge.shared.syncMode()
            MusicBridge.shared.refresh(force: true)
        }
    }
    /// Optional synced lyrics. Disabled on a fresh install and after upgrading existing installs.
    @Published var musicLyrics: Bool = UserDefaults.standard.bool(forKey: "music_lyrics") {
        didSet {
            ud.set(musicLyrics, forKey: "music_lyrics")
            MusicBridge.shared.syncLyrics(force: true)
            MusicBridge.shared.refresh(force: true)
        }
    }
    /// 显示专辑封面：App 控制模式直接取 Apple Music artwork，HID 模式按歌名到公开曲库搜索
    @Published var musicCover: Bool = UserDefaults.standard.object(forKey: "music_cover") as? Bool ?? true {
        didSet {
            ud.set(musicCover, forKey: "music_cover")
            MusicBridge.shared.refresh(force: true)
        }
    }
    /// 后台省电：锁屏且链路空闲（无导航/巡航/录制/音乐显示/传图）满 3 分钟断开圆屏，回前台自动重连；
    /// 期间后台心跳也已放慢。默认开；关闭则只放慢心跳不断开。
    @Published var idleLinkSave: Bool = UserDefaults.standard.object(forKey: "ble_idle_save") as? Bool ?? true {
        didSet { ud.set(idleLinkSave, forKey: "ble_idle_save") }
    }
    /// PLAN-051 / T-073：连接圆屏成功后自动开始巡航并切到巡航页（默认开）。
    /// 用 object(forKey:) as? Bool ?? true 而非 bool(forKey:)——后者 key 不存在时返回 false，与「默认开」冲突。
    @Published var autoCruiseOnConnect: Bool = UserDefaults.standard.object(forKey: "auto_cruise_on_connect") as? Bool ?? true {
        didSet { ud.set(autoCruiseOnConnect, forKey: "auto_cruise_on_connect") }
    }
    @Published var progressRing = UserDefaults.standard.object(forKey: "trip_prog") as? Bool ?? true {
        didSet { ud.set(progressRing,forKey:"trip_prog"); BleLink.shared.send(progressRing ? "#M1" : "#M0") }
    }
    @Published var leadMs = UserDefaults.standard.object(forKey: "lead_ms") as? Int ?? 300 {
        didSet { ud.set(leadMs,forKey:"lead_ms"); BleLink.shared.send("#L\(leadMs)") }
    }
    @Published private(set) var pageTransitionStyle = UserDefaults.standard.object(forKey: "page_transition_style") as? Int ?? 0
    @Published private(set) var pageTransitionStatus = "连接后读取圆屏设置"
    @Published var voiceMuted: Bool { didSet { ud.set(voiceMuted, forKey: "nav_muted") } }

    // Key 设置：用户在 App 里填自己的 key，只存在这台手机上。iOS v0.7 起代码里不再内置任何 key，没填时打开 App 会提醒
    /// 高德 key（iOS 平台，绑定这个 App 的 Bundle ID）：填好后 applyAmapKey() 马上交给高德
    @Published var amapKey: String { didSet { ud.set(amapKey.trimmingCharacters(in: .whitespacesAndNewlines), forKey: "key_amap") } }
    var amapKeyInUse: String { amapKey.trimmingCharacters(in: .whitespacesAndNewlines) }
    /// 高德 key 没填（打开 App 时提醒）
    var keysMissing: Bool { amapKeyInUse.isEmpty }

    /// 把高德 key 交给高德：搜索服务换成新 key 重建，导航用的 key 也一起换
    func applyAmapKey() {
        AMapServices.shared().apiKey = amapKeyInUse
        SearchService.shared.rebuildAPI()
        NaviBridge.shared.rebuildManager()
        MapFeeder.shared.resetChunk()
    }
    /// 界面上显示用：只露出头尾几位
    static func mask(_ k: String) -> String {
        if k.isEmpty { return "没填" }
        if k.count <= 10 { return "已填" }
        return "已填 \(k.prefix(4))…\(k.suffix(4))"
    }

    private init() {
        amapKey = ud.string(forKey: "key_amap") ?? ""
        theme = Self.themeOrder.contains(ud.integer(forKey: "map_theme")) && ud.object(forKey: "map_theme") != nil ? ud.integer(forKey: "map_theme") : 1
        rotationDeg = ud.object(forKey: "screen_rot_deg") as? Int
            ?? ((ud.object(forKey: "screen_rot") as? Int ?? 0) & 3) * 90   // 老版本只存了 0~3 档
        brightness = ud.object(forKey: "bright") as? Double ?? 200
        brightAuto = ud.object(forKey: "bright_auto") as? Bool ?? true
        brightDay = ud.object(forKey: "bright_day") as? Double ?? 255
        brightNight = ud.object(forKey: "bright_night") as? Double ?? 70
        tunnelAuto = ud.object(forKey: "tunnel_auto") as? Bool ?? true
        if let m = ud.object(forKey: "night_mode") as? Int { nightMode = m }
        else { nightMode = ud.bool(forKey: "night") ? 2 : 0 }       // 老版本的“夜间配色”开关：开 = 一直夜间
        if let raw = ud.object(forKey: "route_pref") as? Int, let saved = RoutePreference(rawValue: raw) {
            routePreference = saved
        } else if ud.object(forKey: "avoid_hw") as? Bool == true {
            routePreference = .avoidHighway     // 兼容旧版「不走高速」开关
        } else {
            routePreference = .standard         // 新装默认「默认」，同高德地图默认策略
        }
        curve = ud.bool(forKey: "map_curve")
        duck = ud.object(forKey: "voice_duck") as? Bool ?? true
        voiceMuted = ud.bool(forKey: "nav_muted")
        mapOn = ud.object(forKey: "map_on") as? Bool ?? true
        mapSource = MapDefaults.source(ud)
        trail = ud.object(forKey: "map_trail") as? Int ?? 1
        clean = ud.bool(forKey: "clean_mode")
        if let data = ud.data(forKey: "plates_v1"), let saved = try? JSONDecoder().decode([PlateVehicle].self, from: data) {
            plates = saved
        }
        if let s = ud.string(forKey: "plate_default"), let id = UUID(uuidString: s) { defaultPlateID = id }
        planPlateRestricted = defaultPlate != nil
    }

    private var brightTimer: Timer?
    private var brightSent = -1
    private var fadeTimer: Timer?
    private var fadeTarget: Int?
    private var isDayNow = true                         // 最近一次按日出日落算出来的

    /// 现在该用的亮度
    var brightnessInUse: Int {
        let normal = brightAuto ? Int(isDayNow ? brightDay : brightNight) : Int(brightness)
        return TunnelDimmingPolicy.targetBrightness(normal: normal, night: Int(brightNight), dimmed: tunnelDimmed)
    }

    private func applyBrightness(_ target: Int, force: Bool) {
        if !force && fadeTarget == target { return }
        fadeTimer?.invalidate()
        fadeTimer = nil
        fadeTarget = nil
        if force || brightSent < 0 {
            brightSent = target
            BleLink.shared.send("#b,\(target)")
        } else if brightSent != target {
            fadeTarget = target
            let timer = Timer(timeInterval: 0.1, repeats: true) { [weak self] timer in
                guard let self, timer.isValid, self.fadeTarget == target else { return }
                self.brightSent = TunnelDimmingPolicy.nextBrightness(current: self.brightSent, target: target)
                BleLink.shared.send("#b,\(self.brightSent)")
                if self.brightSent == target {
                    timer.invalidate()
                    self.fadeTimer = nil
                    self.fadeTarget = nil
                }
            }
            fadeTimer = timer
            RunLoop.main.add(timer, forMode: .common)
        }
    }

    private func sendBrightness() {
        brightTimer?.invalidate()                       // 拖滑块时别每一下都发
        brightTimer = Timer.scheduledTimer(withTimeInterval: 0.15, repeats: false) { [weak self] _ in
            self?.applyDayNight(force: true)
        }
    }

    /// 连上圆屏时把所有设置发一遍
    func syncBuildingContinuity() {
        BleLink.shared.send(AmapCapturePolicy.supportsBuildings(theme) && buildings && mapOn && mapSource==MapFeeder.SRC_AMAP ? "#BC,1":"#BC,0")
    }
    func pushAll() {
        let b = BleLink.shared
        syncBootBrand()
        MusicBridge.shared.syncMode()
        MusicBridge.shared.refresh(force: true)
        applyDayNight(force: true)                      // 亮度、夜间配色
        b.send(MapStyleTransfer.command(theme))
        syncBuildingContinuity()
        b.send(rotationMsg)
        b.send(curve ? "#Q,1" : "#Q,0")
        b.send(mapOn ? "#m,1" : "#m,0")
        b.send("#r,\(trail)")
        b.send(progressRing ? "#M1" : "#M0")
        b.send("#L\(leadMs)")
        b.send(clean ? "#w,1" : "#w,0")
        b.send("#TRANS?")
    }

    /// 页面换页效果由圆屏保存；ACK 是固件当前值，切换后跨手机连接仍保持一致。
    func setPageTransitionStyle(_ style: Int) {
        guard (0...1).contains(style), BleLink.shared.isReady, BleLink.shared.verified else { return }
        pageTransitionStatus = "等待圆屏确认…"
        BleLink.shared.send("#TRANS,\(style)")
    }

    func pageTransitionReply(_ style: Int) {
        guard (0...1).contains(style) else { return }
        pageTransitionStyle = style
        ud.set(style, forKey: "page_transition_style")
        pageTransitionStatus = "圆屏已保存"
    }

    // Device-owned preferences are read before editing and are never replayed from the phone.
    @Published private(set) var deviceControlsSupported = false
    @Published private(set) var deviceAudioSupported = false
    @Published private(set) var deviceIMUSupported = false
    private var deviceDisplayReady = false
    private var deviceTunnel = DeviceTunnelSync()
    private var deviceSession = 0
    private var pendingPower: (Int, Int)?
    private var pendingSound: (Bool, Int)?
    @Published private(set) var deviceControlStatus = "连接支持此功能的圆屏后读取"
    @Published private(set) var devicePowerStatus = "等待读取圆屏设置"
    @Published private(set) var deviceAudioStatus = "等待读取圆屏设置"
    @Published private(set) var deviceCalibrationStatus = "等待读取圆屏校准"
    @Published private(set) var devicePowerRead = false
    @Published private(set) var deviceAudioRead = false
    @Published private(set) var deviceCalibrationRead = false
    @Published private(set) var deviceCalibrating = false
    @Published private(set) var usbSleep = 600
    @Published private(set) var batterySleep = 120
    @Published private(set) var bootSound = true
    @Published private(set) var bootVolume = 20
    @Published private(set) var mountReference = 1
    @Published private(set) var mountAngle = 0
    static let usbSleepOptions = [60, 120, 300, 600, 1800, 0]
    static let batterySleepOptions = [30, 60, 120, 180, 240]

    func deviceDisconnected() {
        deviceSession += 1
        deviceDisplayReady = false
        deviceControlsSupported = false; deviceAudioSupported = false; deviceIMUSupported = false
        devicePowerRead = false; deviceAudioRead = false; deviceCalibrationRead = false; deviceCalibrating = false
        deviceTunnel = DeviceTunnelSync()
        pendingPower = nil; pendingSound = nil
        fadeTimer?.invalidate(); fadeTimer = nil; fadeTarget = nil
        deviceControlStatus = "连接支持此功能的圆屏后读取"
        devicePowerStatus = "等待读取圆屏设置"; deviceAudioStatus = "等待读取圆屏设置"
        deviceCalibrationStatus = "等待读取圆屏校准"
    }

    func deviceAuthenticated() {
        let session = deviceSession
        // shortcut: old firmware has no capability terminator; allow its legacy fade after discovery grace.
        DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in
            guard let self, self.deviceSession == session, BleLink.shared.isReady, BleLink.shared.verified,
                  !self.deviceControlsSupported else { return }
            self.deviceDisplayReady = true
            self.applyDayNight(force: true)
        }
    }

    @discardableResult func deviceReply(_ message: String) -> Bool {
        let p = message.split(separator: ",").map(String.init)
        if message == "CAP,CTL,1" {
            guard !deviceControlsSupported else { return true }
            deviceControlsSupported = true; deviceDisplayReady = false
            BleLink.shared.discardLegacyDisplayCommands()
            fadeTimer?.invalidate(); fadeTimer = nil; fadeTarget = nil
            deviceControlStatus = "正在读取实体按键状态…"
            BleLink.shared.sendOnce("#CTL"); BleLink.shared.sendOnce("#PS"); return true
        }
        if message == "CAP,AUD,1" {
            if !deviceAudioSupported { deviceAudioSupported = true; BleLink.shared.sendOnce("#BS") }
            return true
        }
        if message == "CAP,IMU,1" {
            if !deviceIMUSupported { deviceIMUSupported = true; BleLink.shared.sendOnce("#GQ") }
            return true
        }
        if p.first == "CTL", deviceControlsSupported, p.count == 6,
           p[1].count == 4, UInt16(p[1], radix: 16) != nil,
           p[2...5].allSatisfy({ $0 == "0" || $0 == "1" }) {
            let adopted = deviceTunnel.receive(p)
            guard deviceTunnel.revision == UInt16(p[1], radix: 16) else { return true }
            deviceDisplayReady = true
            deviceControlStatus = "隧道\(p[2] == "1" ? "开启" : "关闭") · 触摸\(p[3] == "1" ? "已锁定" : "未锁定") · 屏幕\(p[4] == "1" ? "休眠" : "唤醒")"
            if let adopted { setTunnelMode(adopted) } else { applyDayNight() }
            return true
        }
        if p.first == "PS", deviceControlsSupported, p.count == 3, let usb = Int(p[1]), let battery = Int(p[2]),
           Self.usbSleepOptions.contains(usb), Self.batterySleepOptions.contains(battery) {
            usbSleep = usb; batterySleep = battery; devicePowerRead = true
            devicePowerStatus = pendingPower.map { $0 == (usb, battery) ? "圆屏已确认保存" : "保存未确认，圆屏仍使用原设置，请重试" } ?? "已读取圆屏设置"
            pendingPower = nil; return true
        }
        if p.first == "BS", deviceAudioSupported, p.count == 3, ["0", "1"].contains(p[1]), let volume = Int(p[2]), (0...100).contains(volume) {
            bootSound = p[1] == "1"; bootVolume = volume; deviceAudioRead = true
            deviceAudioStatus = pendingSound.map { $0 == (bootSound, volume) ? "圆屏已确认保存，下次开机生效" : "保存未确认，圆屏仍使用原设置，请重试" } ?? "已读取圆屏设置"
            pendingSound = nil; return true
        }
        if message == "BS,ERR", deviceAudioSupported {
            pendingSound = nil; deviceAudioStatus = "圆屏拒绝保存，请重新读取后重试"; return true
        }
        if p.first == "GC", deviceIMUSupported, p.count == 4, let state = Int(p[1]), (0...5).contains(state),
           let reference = Int(p[2]), (0...2).contains(reference), let angle = Int(p[3]), (0...359).contains(angle) {
            GRecorder.shared.sensorState(state)
            deviceCalibrating = state == 3
            deviceCalibrationStatus = ["尚未校准", "等待静止并恢复估计", "校准已确认并保存", "校准中，请保持静止 3 秒…", "校准失败：请静止或更换参考方向，导航结束后重试", "传感器暂不可用"][state]
            deviceCalibrationRead = true
            if state == 1 || state == 2 { mountReference = reference; mountAngle = angle }
            if state == 3 {
                let session = deviceSession
                DispatchQueue.main.asyncAfter(deadline: .now() + 1) { [weak self] in
                    guard let self, self.deviceSession == session, self.deviceCalibrating, BleLink.shared.isReady else { return }
                    BleLink.shared.sendOnce("#GQ")
                }
            }
            return true
        }
        return false
    }

    func setDevicePower(usb: Int, battery: Int) {
        guard devicePowerRead, BleLink.shared.isReady, BleLink.shared.verified,
              Self.usbSleepOptions.contains(usb), Self.batterySleepOptions.contains(battery) else { return }
        pendingPower = (usb, battery)
        devicePowerStatus = "等待圆屏确认…"
        BleLink.shared.sendOnce("#PS,\(usb),\(battery)")
    }
    func setDeviceSound(enabled: Bool, volume: Int) {
        guard deviceAudioRead, BleLink.shared.isReady, BleLink.shared.verified, (0...100).contains(volume) else { return }
        pendingSound = (enabled, volume)
        deviceAudioStatus = "等待圆屏确认…"
        BleLink.shared.sendOnce("#BS,\(enabled ? 1 : 0),\(volume)")
    }
    func calibrateDevice(reference: Int, angle: Int) {
        guard deviceCalibrationRead, !deviceCalibrating, BleLink.shared.isReady, BleLink.shared.verified,
              (0...2).contains(reference), (0...359).contains(angle) else { return }
        deviceCalibrationStatus = "已请求校准，等待圆屏确认…"
        BleLink.shared.sendOnce("#GC,\(reference),\(angle)")
    }

    // MARK: - 昼夜自动切换（和安卓版 Brightness.kt 一样：每分钟按当地日出日落检查一次）
    // 夜间配色（自动模式）和亮度（自动时）都跟着它变

    private var nightSent = -1
    private var dayNightTimer: Timer?

    /// App 启动时调用一次
    func startDayNight() {
        dayNightTimer?.invalidate()
        dayNightTimer = Timer.scheduledTimer(withTimeInterval: 60, repeats: true) { [weak self] _ in self?.applyDayNight() }
        applyDayNight()
    }

    /// 算出现在是白天还是夜间：夜间配色、亮度变了就告诉圆屏
    func applyDayNight(force: Bool = false) {
        let loc = NaviBridge.shared.lastLocation ?? LocationService.shared.location
        let r = SunTimes.isDaytime(lat: loc?.coordinate.latitude, lng: loc?.coordinate.longitude)
        isDayNow = r.day
        var on: Bool
        switch nightMode {
        case 1: on = false; nightDesc = "一直用白天配色"
        case 2: on = true; nightDesc = "一直用夜间配色"
        default:
            on = !r.day
            nightDesc = r.desc + (on ? "（现在是夜间配色）" : "（现在是白天配色）")
        }
        if tunnelDimmed { on = true; nightDesc = "隧道模式 · 临时使用夜间配色" }
        if paletteNight != on { paletteNight = on }
        let v = on ? 1 : 0
        if deviceDisplayReady && !deviceControlsSupported && (v != nightSent || force) {
            nightSent = v
            BleLink.shared.send("#n,\(v)")
        }
        let lv = brightnessInUse
        brightDesc = brightAuto ? "\(r.desc)，现在用\(r.day ? "白天" : "夜间")亮度 \(lv)" : ""
        if tunnelDimmed { brightDesc = "隧道模式 · 临时亮度 \(lv)" }
        guard deviceDisplayReady else { return }
        if deviceControlsSupported {
            fadeTimer?.invalidate(); fadeTimer = nil; fadeTarget = nil
            let normal = brightAuto ? Int(isDayNow ? brightDay : brightNight) : Int(brightness)
            let baseNight = nightMode == 2 || (nightMode == 0 && !isDayNow)
            if let message = deviceTunnel.command(normal: normal, dim: Int(brightNight), night: baseNight, tunnel: tunnelDimmed) {
                BleLink.shared.sendOnce(message)
            }
        } else { applyBrightness(lv, force: force) }
    }
}

/// 当天日出、日落时间（NOAA 简化公式，精度在几分钟以内，够切换昼夜配色用；和安卓版一样）
enum SunTimes {
    /// 现在是不是白天；还没有位置时按 6:30~18:30 算白天
    static func isDaytime(lat: Double?, lng: Double?, now: Date = Date()) -> (day: Bool, desc: String) {
        let cal = Calendar.current
        let nowMin = cal.component(.hour, from: now) * 60 + cal.component(.minute, from: now)
        guard let lat = lat, let lng = lng else { return (nowMin >= 390 && nowMin < 1110, "白天 6:30~18:30（还没有定位）") }
        guard let t = sunTimes(lat, lng, now) else { return (true, "极昼/极夜，按白天处理") }
        let (rise, set) = t
        func fmt(_ m: Int) -> String { String(format: "%02d:%02d", m / 60, m % 60) }
        return (nowMin >= rise && nowMin < set, "日出 \(fmt(rise))，日落 \(fmt(set))")
    }

    /// 当天日出、日落的本地时间（从 0 点起的分钟数）
    static func sunTimes(_ latitude: Double, _ longitude: Double, _ date: Date) -> (Int, Int)? {
        let dayOfYear = Double(Calendar.current.ordinality(of: .day, in: .year, for: date) ?? 1)
        let tzHours = Double(TimeZone.current.secondsFromGMT(for: date)) / 3600.0
        let rad = Double.pi / 180
        func calc(_ rising: Bool) -> Double? {
            let lngHour = longitude / 15.0
            let t = dayOfYear + ((rising ? 6.0 : 18.0) - lngHour) / 24.0
            let m = 0.9856 * t - 3.289
            var l = m + 1.916 * sin(m * rad) + 0.020 * sin(2 * m * rad) + 282.634
            l = (l.truncatingRemainder(dividingBy: 360) + 360).truncatingRemainder(dividingBy: 360)
            var ra = atan(0.91764 * tan(l * rad)) / rad
            ra = (ra.truncatingRemainder(dividingBy: 360) + 360).truncatingRemainder(dividingBy: 360)
            let lQuad = floor(l / 90.0) * 90.0, raQuad = floor(ra / 90.0) * 90.0
            ra = (ra + (lQuad - raQuad)) / 15.0
            let sinDec = 0.39782 * sin(l * rad)
            let cosDec = cos(asin(sinDec))
            let cosH = (cos(90.833 * rad) - sinDec * sin(latitude * rad)) / (cosDec * cos(latitude * rad))
            if cosH > 1 || cosH < -1 { return nil }
            var h = rising ? 360 - acos(cosH) / rad : acos(cosH) / rad
            h /= 15.0
            let localT = h + ra - 0.06571 * t - 6.622
            let ut = ((localT - lngHour).truncatingRemainder(dividingBy: 24) + 24).truncatingRemainder(dividingBy: 24)
            return ((ut + tzHours).truncatingRemainder(dividingBy: 24) + 24).truncatingRemainder(dividingBy: 24)
        }
        guard let rise = calc(true), let set = calc(false) else { return nil }
        return (Int(rise * 60), Int(set * 60))
    }
}
