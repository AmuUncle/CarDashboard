import WidgetKit
import SwiftUI

/// 快照型小组件入口（PLAN / T-137）
/// 一个 WidgetKit 扩展包含两个 StaticConfiguration 小组件，仅占 1 个 App ID。
struct HYCSnapshotEntry: TimelineEntry {
    let date: Date
    let snapshot: WidgetSnapshot?
}

struct HYCSnapshotProvider: TimelineProvider {
    func placeholder(in context: Context) -> HYCSnapshotEntry {
        HYCSnapshotEntry(date: Date(), snapshot: nil)
    }

    func getSnapshot(in context: Context, completion: @escaping (HYCSnapshotEntry) -> Void) {
        WidgetSnapshot.ensureLocalMarker()
        completion(HYCSnapshotEntry(date: Date(), snapshot: WidgetSnapshot.load()))
    }

    func getTimeline(in context: Context, completion: @escaping (Timeline<HYCSnapshotEntry>) -> Void) {
        WidgetSnapshot.ensureLocalMarker()
        let now = Date()
        let entry = HYCSnapshotEntry(date: now, snapshot: WidgetSnapshot.load())
        // 主 App 变化时会主动 reloadTimelines；1 分钟兜底轮询，方便巨魔下首次标记后尽快显示
        let next = Calendar.current.date(byAdding: .minute, value: 1, to: now) ?? now.addingTimeInterval(60)
        completion(Timeline(entries: [entry], policy: .after(next)))
    }
}

@main
struct MotoNavWidgetBundle: WidgetBundle {
    var body: some Widget {
        HYCScreenStatusWidget()
        HYCTripSummaryWidget()
    }
}

struct HYCScreenStatusWidget: Widget {
    static let kind = WidgetSnapshot.statusKind
    var body: some WidgetConfiguration {
        StaticConfiguration(kind: Self.kind, provider: HYCSnapshotProvider()) { entry in
            HYCScreenStatusView(entry: entry)
        }
        .configurationDisplayName("HYC 圆屏状态")
        .description("圆屏连接状态与电量快照，点击打开 HYC。")
        .supportedFamilies([.systemSmall, .systemMedium])
    }
}

struct HYCTripSummaryWidget: Widget {
    static let kind = WidgetSnapshot.tripKind
    var body: some WidgetConfiguration {
        StaticConfiguration(kind: Self.kind, provider: HYCSnapshotProvider()) { entry in
            HYCTripSummaryView(entry: entry)
        }
        .configurationDisplayName("HYC 行程摘要")
        .description("导航、巡航与天气快照，点击打开 HYC。")
        .supportedFamilies([.systemMedium])
    }
}
