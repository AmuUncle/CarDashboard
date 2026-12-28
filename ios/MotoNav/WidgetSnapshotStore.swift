import Foundation
import Combine
import UIKit
import WidgetKit

/// 主 App → 小组件快照桥接（PLAN / T-137）
///
/// 订阅现有单例状态，0.5 秒节流写入 App Group / Widget 沙盒，并仅在业务字段变化时刷新两个 timeline。
/// 进后台瞬间补发一次，尽量让切到桌面时看到的是最新快照；不改动 BLE / 导航 / 天气原有逻辑。
final class WidgetSnapshotStore {
    static let shared = WidgetSnapshotStore()

    private var cancellables: Set<AnyCancellable> = []
    private var started = false
    private var lastSignature = ""

    private init() {}

    func start() {
        guard !started else { return }
        started = true

        let tick = PassthroughSubject<Void, Never>()
        BleLink.shared.objectWillChange.sink { _ in tick.send() }.store(in: &cancellables)
        NaviBridge.shared.objectWillChange.sink { _ in tick.send() }.store(in: &cancellables)
        Weather.shared.objectWillChange.sink { _ in tick.send() }.store(in: &cancellables)

        // objectWillChange 在 willSet 发出，异步读取以保证拿到更新后的值
        tick
            .throttle(for: .seconds(0.5), scheduler: DispatchQueue.main, latest: true)
            .sink { [weak self] _ in
                DispatchQueue.main.async { self?.publish() }
            }
            .store(in: &cancellables)

        NotificationCenter.default.addObserver(
            forName: UIApplication.didBecomeActiveNotification,
            object: nil, queue: .main
        ) { [weak self] _ in self?.publish() }

        // 切后台瞬间补发一次：让桌面小组件尽量从最新快照开始，减少时间滞后
        NotificationCenter.default.addObserver(
            forName: UIApplication.didEnterBackgroundNotification,
            object: nil, queue: .main
        ) { [weak self] _ in self?.publish() }

        // 兜底轮询：Widget 首次运行写入沙盒标记后，即使 BLE/导航无状态变化也能补写快照
        Timer.scheduledTimer(withTimeInterval: 3, repeats: true) { [weak self] _ in
            self?.publish()
        }

        publish()
    }

    private func publish() {
        let ble = BleLink.shared
        let navi = NaviBridge.shared
        let weather = Weather.shared

        var snap = WidgetSnapshot()
        let online = ble.isReady && ble.verified
        snap.connected = online
        snap.statusText = online ? "已连接" : ble.status
        snap.screenName = ble.screenName.isEmpty ? "圆屏" : ble.screenName
        snap.battery = ble.screenBattery
        snap.charging = ble.screenCharging
        snap.navigating = navi.navigating
        snap.cruising = navi.cruising

        if navi.navigating || navi.routeReady {
            snap.tripTitle = navi.routeSummary.isEmpty ? navi.info : navi.routeSummary
            if navi.uiRemainM > 0 {
                let km = String(format: "%.1f km", Double(navi.uiRemainM) / 1000.0)
                let mins = max(0, navi.uiRemainS / 60)
                snap.remainText = String(format: "%@ · 约 %d 分钟", km, mins)
            }
            if !navi.uiDir.isEmpty {
                snap.turnText = navi.uiDist >= 0 ? "\(navi.uiDir) \(navi.uiDist) m" : navi.uiDir
            }
        } else if navi.cruising {
            snap.tripTitle = navi.cruiseRaw.isEmpty ? "巡航中" : "巡航中 · \(navi.cruiseRaw)"
        }

        if snap.tripTitle.isEmpty {
            snap.tripTitle = "待机"
            snap.weatherText = weather.info
        }

        let sig = snap.signature
        guard sig != lastSignature, WidgetSnapshot.store(snap) else { return }
        lastSignature = sig
        WidgetCenter.shared.reloadTimelines(ofKind: WidgetSnapshot.statusKind)
        WidgetCenter.shared.reloadTimelines(ofKind: WidgetSnapshot.tripKind)
    }
}
