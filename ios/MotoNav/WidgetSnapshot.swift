import Foundation

/// iOS 16 小组件快照（PLAN / T-137）
///
/// 纯 Foundation 类型，同时编译进主 App 与 MotoNavWidget 扩展。
/// 主 App 把关键状态写入 App Group，Widget 扩展只读，不做 BLE / 定位 / 后台任务。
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
    static let statusKind = "HYCScreenStatusWidget"
    static let tripKind = "HYCTripSummaryWidget"
    static let appURL = URL(string: "hyc://widget")
    private static let storageKey = "snapshot.v1"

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

    static func load() -> WidgetSnapshot? {
        guard let defaults = UserDefaults(suiteName: groupID),
              let data = defaults.data(forKey: storageKey) else { return nil }
        return try? JSONDecoder().decode(WidgetSnapshot.self, from: data)
    }

    @discardableResult
    static func store(_ snapshot: WidgetSnapshot) -> Bool {
        guard let defaults = UserDefaults(suiteName: groupID),
              let encoded = try? JSONEncoder().encode(snapshot) else { return false }
        defaults.set(encoded, forKey: storageKey)
        return true
    }
}
