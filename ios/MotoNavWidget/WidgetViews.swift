import SwiftUI
import WidgetKit

/// 小组件视图：仅用 iOS 15 已有 API 与 SF Symbols，兼容 iOS 16 锁屏与主屏。
private let widgetCardLight = UIColor(red: 1, green: 1, blue: 1, alpha: 1)
private let widgetCardDark = UIColor(red: 0.110, green: 0.110, blue: 0.118, alpha: 1)
private let widgetAccent = Color(red: 0.039, green: 0.518, blue: 1.000)

private struct WidgetCard<Content: View>: View {
    let content: Content

    init(@ViewBuilder content: () -> Content) {
        self.content = content()
    }

    var body: some View {
        ZStack(alignment: .topLeading) {
            Color(UIColor { traits in
                traits.userInterfaceStyle == .dark ? widgetCardDark : widgetCardLight
            })
            content.padding()
        }
        .widgetURL(WidgetSnapshot.appURL)
    }
}

private struct FooterLine: View {
    let text: String
    var body: some View {
        Text(text)
            .font(.system(size: 10))
            .foregroundColor(.secondary)
            .frame(maxWidth: .infinity, alignment: .leading)
    }
}

struct HYCScreenStatusView: View {
    let entry: HYCSnapshotEntry
    @Environment(\.widgetFamily) private var family

    var body: some View {
        WidgetCard {
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 5) {
                    Image(systemName: "bluetooth")
                    Text("HYC 圆屏")
                    Spacer(minLength: 0)
                }
                .font(.system(size: 12, weight: .semibold))
                .foregroundColor(entry.snapshot?.connected == true ? widgetAccent : .secondary)

                if let s = entry.snapshot {
                    Text(s.screenName)
                        .font(.system(size: family == .systemSmall ? 15 : 18, weight: .bold))
                        .lineLimit(1)
                    Text(s.statusText)
                        .font(.system(size: 12))
                        .foregroundColor(.secondary)
                        .lineLimit(2)
                    if let b = s.battery {
                        HStack(spacing: 5) {
                            Image(systemName: s.charging ? "battery.100.bolt" : "battery.100")
                            Text("\(b)%" + (s.charging ? " 充电中" : ""))
                        }
                        .font(.system(size: family == .systemSmall ? 20 : 24, weight: .semibold))
                    } else {
                        Text("电量 --")
                            .font(.system(size: 18, weight: .semibold))
                            .foregroundColor(.secondary)
                    }
                } else {
                    Text("尚未收到 App 快照")
                        .font(.system(size: 14, weight: .semibold))
                    Text("打开 HYC 并检查 App Group")
                        .font(.system(size: 11))
                        .foregroundColor(.secondary)
                        .lineLimit(2)
                }

                Spacer(minLength: 0)
                FooterLine(text: entry.snapshot.map { "快照 \($0.updatedTimeText)" } ?? "等待快照 · \(WidgetSnapshot.diagnostic)")
            }
        }
    }
}

struct HYCTripSummaryView: View {
    let entry: HYCSnapshotEntry

    var body: some View {
        WidgetCard {
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 5) {
                    Image(systemName: iconName)
                    Text(sectionTitle)
                    Spacer(minLength: 0)
                }
                .font(.system(size: 12, weight: .semibold))
                .foregroundColor(widgetAccent)

                if let s = entry.snapshot {
                    Text(s.tripTitle)
                        .font(.system(size: 16, weight: .bold))
                        .lineLimit(2)
                    if !s.remainText.isEmpty {
                        Text(s.remainText)
                            .font(.system(size: 13))
                            .lineLimit(1)
                    }
                    if !s.turnText.isEmpty {
                        Text(s.turnText)
                            .font(.system(size: 13))
                            .lineLimit(1)
                    }
                    if !s.weatherText.isEmpty {
                        Text(s.weatherText)
                            .font(.system(size: 11))
                            .foregroundColor(.secondary)
                            .lineLimit(2)
                    }
                } else {
                    Text("尚未收到 App 快照")
                        .font(.system(size: 14, weight: .semibold))
                    Text("打开 HYC 并检查 App Group")
                        .font(.system(size: 11))
                        .foregroundColor(.secondary)
                }

                Spacer(minLength: 0)
                FooterLine(text: entry.snapshot.map { "快照 \($0.updatedTimeText)" } ?? "等待快照 · \(WidgetSnapshot.diagnostic)")
            }
        }
    }

    private var iconName: String {
        if let s = entry.snapshot {
            if s.navigating { return "navigation" }
            if s.cruising { return "car" }
        }
        return "cloud.sun"
    }

    private var sectionTitle: String {
        if let s = entry.snapshot {
            if s.navigating { return "导航中" }
            if s.cruising { return "巡航中" }
        }
        return "行程摘要"
    }
}
