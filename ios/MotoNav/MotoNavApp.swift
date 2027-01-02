import SwiftUI

/// 版本：跟随 App 版本（见 Config.swift）
///
/// 高德导航界面（AMapNaviDriveView）创建时会调用 UIApplication.shared.delegate.window 判断是不是刘海屏。
/// SwiftUI 默认的 AppDelegate 没有 window，会直接崩溃（iOS v0.1.1 点“开始导航”就闪退的原因），
/// 所以这里补一个 AppDelegate，window 返回当前显示的窗口。
final class AppDelegate: NSObject, UIApplicationDelegate {
    var window: UIWindow? {
        get {
            let wins = UIApplication.shared.connectedScenes
                .compactMap { $0 as? UIWindowScene }
                .flatMap { $0.windows }
            return wins.first { $0.isKeyWindow } ?? wins.first
        }
        set {}
    }
}

@main
struct MotoNavApp: App {
    @AppStorage("ui_appearance") private var appearance=0
    @UIApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    init() {
        // 高德：key + 隐私合规声明（高德要求在用任何功能前调用；自己用的 App，直接设为已同意）
        AMapServices.shared().apiKey = Settings.shared.amapKeyInUse     // 用户在 App 里填的（iOS v0.7 起没有内置 key；没填时是空的）
        AMapServices.shared().enableHTTPS = true
        AMapNaviManagerConfig.shared().updatePrivacyShow(.didShow, privacyInfo: .didContain)
        AMapNaviManagerConfig.shared().updatePrivacyAgree(.didAgree)
        AMapSearchAPI.updatePrivacyShow(.didShow, privacyInfo: .didContain)
        AMapSearchAPI.updatePrivacyAgree(.didAgree)
        MAMapView.updatePrivacyShow(.didShow, privacyInfo: .didContain)
        MAMapView.updatePrivacyAgree(.didAgree)

        // 圆屏发来的通知
        BleLink.shared.onNotify = { msg in
            if Settings.shared.deviceReply(msg) { return }
            let p = msg.split(separator: ",").map(String.init)
            if p.first == "TRANS", p.count == 2, let style = Int(p[1]) {
                Settings.shared.pageTransitionReply(style); return
            }
            // PLAN-046 巡航界面控制回显：切换 ACK "BG,n" 与查询回包 "BG,n,count" 兼容解析。
            // PLAN-048：上传成功时固件回 "BG,2,3"，顺带结束上传态（成功切到"我的背景"）。
            if p.first == "BG", p.count >= 2, let v = Int(p[1]) {
                let cnt = p.count >= 3 ? (Int(p[2]) ?? 0) : 0
                NaviBridge.shared.cruiseReply("BG", v, cnt)
                if case .uploading = NaviBridge.shared.bgUploadState, v == 2 {
                    NaviBridge.shared.bgUploadReply(ok: true)
                }
                return
            }
            // PLAN-048：用户背景上传失败（固件 commit 校验/分配失败）。
            if p.first == "BGERR" {
                NaviBridge.shared.bgUploadReply(ok: false, reason: p.count >= 2 ? String(p[1]) : "上传失败")
                return
            }
            // PLAN-023A：开屏图（bulk type=7）回包：成功 "SP,2,3"，失败 "SPERR,<原因>"。下次开机生效。
            if p.first == "SP", p.count >= 2, p[1] == "2" {
                NaviBridge.shared.bootSplashReply(ok: true)
                return
            }
            if p.first == "SPERR" {
                NaviBridge.shared.bootSplashReply(ok: false, reason: p.count >= 2 ? String(p[1]) : "上传失败")
                return
            }
            if p.first == "LAYOUT", p.count == 2, let v = Int(p[1]) {
                NaviBridge.shared.cruiseReply("LAYOUT", v); return
            }
            // T-126 语音灵敏度回包：ACK/查询同为 "VP,wake,x,cmd,y,gain,z"
            if p.first == "VP", p.count == 7 {
                VoiceSettings.shared.reply(p); return
            }
            // PLAN-068 自动关机档位回包：ACK "AUTOFF,n" 与查询回包同格式。
            if p.first == "AUTOFF", p.count == 2, let v = Int(p[1]) {
                NaviBridge.shared.autoPowerReply(v); return
            }
            // PLAN-075 屏保配置回包：ACK "SS,en,idle" 与查询回包同格式。
            if p.first == "SS", p.count == 3, let en = Int(p[1]), let idle = Int(p[2]), en == 0 || en == 1 {
                NaviBridge.shared.screenSaverReply(en == 1, idle); return
            }
            if p.first == "BOOT", p.count >= 2, let id = Int(p[1]) { Settings.shared.bootReply(id); return }
            if p.count >= 3, p[0] == "T", p[1] == "M" { MusicBridge.shared.handle(p[2]); return }
            if p.first == "T", p.count >= 2 {
                switch p[1] {
                case "W": Weather.shared.request()                    // 滑到了天气页
                case "WR": Weather.shared.onDeviceWeatherAsk()         // PLAN-045：HYC 缺天气时的 10s 兜底请求
                case "A": break                                       // 按住接电话：iOS 不允许 App 接电话
                case "CE": NaviBridge.shared.cruiseEndedByDevice()    // PLAN-069：板端长按主动退出巡航，App 同步收尾
                case "CS": NaviBridge.shared.cruiseStartByDevice()    // T-135：板端语音「开启巡航」请求 App 启动；成功由 startCruise 回 #z,1 让板子进巡航
                case "NE": NavigationCoordinator.shared.stopNavigationByDevice()  // 板端语音「关闭导航」请求 App 结束；App 收尾后回发 C 让板子退导航页
                default: break
                }
            }
        }
        BleLink.shared.connect()
        LocationService.shared.start()
        Settings.shared.startDayNight()                 // 夜间配色、亮度按日出日落自动切换（每分钟检查）
        // 驾车 / 骑行引擎不再在启动时无条件创建：由 NavigationCoordinator 按需认领（算路、巡航时）
        WidgetSnapshotStore.shared.start()   // PLAN / T-137：iOS 16 小组件快照
    }

    var body: some Scene {
        WindowGroup {
            ContentView()
                .background(AmapCaptureSurface().frame(width: 1, height: 1))
                .preferredColorScheme(AppearanceMode(rawValue:appearance)?.scheme)
                .onReceive(NotificationCenter.default.publisher(for:UIApplication.didEnterBackgroundNotification)) { _ in
                    GRecorder.shared.background()
                    MapPipelineTrace.event("did-enter-background",["bg":true])
                }
                .onReceive(NotificationCenter.default.publisher(for:UIApplication.willResignActiveNotification)){_ in
                    MapPipelineTrace.event("will-resign-active",["bg":true])
                    MapFeeder.shared.setRenderingAvailable(false)
                }
                .onReceive(NotificationCenter.default.publisher(for:UIApplication.didBecomeActiveNotification)){_ in
                    MapPipelineTrace.event("did-become-active",["bg":false])
                    MapFeeder.shared.setRenderingAvailable(true)
                    GRecorder.shared.foreground()
                    BleLink.shared.syncPhoneClock(force:true)
                    MusicBridge.shared.pollMetadata(force:true)
                }
        }
    }
}
