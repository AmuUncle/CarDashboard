import Foundation

/// iOS 16 小组件快照（PLAN / T-137）
///
/// 纯 Foundation 类型，同时编译进主 App 与 MotoNavWidget 扩展。
/// 主 App 优先写 App Group，巨魔未签名版按 marker 直写 Widget 沙盒；Widget 只读，不做 BLE / 定位 / 后台任务。
struct WidgetSnapshot: Codable {
    var updatedAt = Date()
    var connected = false
    var statusText = "未连接"
    var screenName = ""
    var battery: Int?
    var charging = false
    var navigating = false
    var cruising = false
    var tripTitle = ""
    var remainText = ""
    var turnText = ""
    var weatherText = ""

    static let groupID = "group.com.u238zyc.hyc.widget"
    /// 巨魔 ad-hoc 签名带 Team ID 前缀，官方签名两者归一到同一容器；按顺序取首个生效者
    static let groupIDs = ["group.com.u238zyc.hyc.widget", "TROLLTROLL.group.com.u238zyc.hyc.widget"]
    static let statusKind = "HYCScreenStatusWidget"
    static let tripKind = "HYCTripSummaryWidget"
    static let appURL = URL(string: "hyc://widget")
    private static let storageKey = "snapshot.v1"
    private static let localFileName = "snapshot.v1"
    private static let localMarkerName = "hyc_widget.marker"
    private static let widgetBundleID = "com.u238zyc.hyc.widget"
    private static var cachedWidgetContainer: URL?

    /// 业务字段签名：用于判断是否真的需要刷新 timeline（忽略 updatedAt）
    var signature: String {
        [
            connected ? "1" : "0",
            statusText, screenName,
            battery.map(String.init) ?? "-",
            charging ? "1" : "0",
            navigating ? "1" : "0",
            cruising ? "1" : "0",
            tripTitle, remainText, turnText, weatherText,
        ].joined(separator: "|")
    }

    var updatedTimeText: String {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f.string(from: updatedAt)
    }

    /// Widget 自身沙盒 Documents（巨魔下与 App Group 容器可能隔离）
    static func localDocumentsURL() -> URL? {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
    }

    /// Widget 扩展调用：在自身沙盒留标记，供主 App 定位容器（幂等）
    @discardableResult
    static func ensureLocalMarker() -> Bool {
        guard let dir = localDocumentsURL() else { return false }
        let url = dir.appendingPathComponent(localMarkerName)
        if FileManager.default.fileExists(atPath: url.path) { return true }
        do {
            try widgetBundleID.write(to: url, atomically: true, encoding: .utf8)
            return true
        } catch {
            return false
        }
    }

    /// 返回首个真正被系统授权的 App Group ID（无 entitlement 时为 nil）
    static func activeGroupID() -> String? {
        let fm = FileManager.default
        return groupIDs.first { fm.containerURL(forSecurityApplicationGroupIdentifier: $0) != nil }
    }

    /// 真机诊断码：G=App Group 授权，M=Widget 沙盒标记，F=本地快照文件
    static var diagnostic: String {
        let g = activeGroupID() != nil ? "1" : "0"
        let fm = FileManager.default
        let marker = localDocumentsURL().map { fm.fileExists(atPath: $0.appendingPathComponent(localMarkerName).path) } ?? false
        let file = localDocumentsURL().map { fm.fileExists(atPath: $0.appendingPathComponent(localFileName).path) } ?? false
        return "G\(g) M\(marker ? "1" : "0") F\(file ? "1" : "0")"
    }

    /// Widget 侧读取：仅当 App Group entitlement 真正生效时读共享容器，否则读自身沙盒文件
    static func load() -> WidgetSnapshot? {
        if let gid = activeGroupID(),
           let defaults = UserDefaults(suiteName: gid),
           let data = defaults.data(forKey: storageKey),
           let snap = try? JSONDecoder().decode(WidgetSnapshot.self, from: data) {
            return snap
        }
        guard let url = localDocumentsURL()?.appendingPathComponent(localFileName),
              let data = try? Data(contentsOf: url) else { return nil }
        return try? JSONDecoder().decode(WidgetSnapshot.self, from: data)
    }

    /// 主 App 侧写入：App Group 与 Widget 沙盒双写；巨魔未签名版主要靠 App Group（需签名注入 entitlement）。
    /// 返回值表示「至少一条真实可用的链路写入成功」，避免无 entitlement 时 UserDefaults 假成功。
    @discardableResult
    static func store(_ snapshot: WidgetSnapshot) -> Bool {
        guard let encoded = try? JSONEncoder().encode(snapshot) else { return false }
        var ok = false
        if let gid = activeGroupID(),
           let defaults = UserDefaults(suiteName: gid) {
            defaults.set(encoded, forKey: storageKey)
            ok = true
        }
        if writeIntoWidgetContainer(encoded) { ok = true }
        return ok
    }

    /// 巨魔主 App（unsandbox）按 marker 直写 Widget 沙盒。
    /// 兼容 iOS 15/16 的 PluginKitPlugin 与 iOS 14/17 的 Application 容器路径。
    private static func writeIntoWidgetContainer(_ data: Data) -> Bool {
        let fm = FileManager.default
        var candidates: [URL] = []
        if let cached = cachedWidgetContainer,
           fm.fileExists(atPath: cached.appendingPathComponent("Documents").appendingPathComponent(localMarkerName).path) {
            candidates.append(cached)
        } else {
            let roots = [
                "/var/mobile/Containers/Data/PluginKitPlugin",
                "/var/mobile/Containers/Data/Application",
            ]
            for root in roots {
                guard let dirs = try? fm.contentsOfDirectory(atPath: root) else { continue }
                for name in dirs {
                    let dir = URL(fileURLWithPath: root).appendingPathComponent(name)
                    let marker = dir.appendingPathComponent("Documents").appendingPathComponent(localMarkerName)
                    guard let content = try? String(contentsOf: marker, encoding: .utf8),
                          content.contains(widgetBundleID) else { continue }
                    candidates.append(dir)
                }
            }
            cachedWidgetContainer = candidates.first
        }
        var wrote = false
        for dir in candidates {
            let target = dir.appendingPathComponent("Documents").appendingPathComponent(localFileName)
            do {
                try data.write(to: target, options: .atomic)
                wrote = true
            } catch {
                continue
            }
        }
        return wrote
    }
}
