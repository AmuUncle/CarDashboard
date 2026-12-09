import SwiftUI

/// PLAN-055：带中文原因的轻量结果类型。
/// Swift 标准库 Result 要求 Failure: Error，String 不符合；这里用自定义枚举避免引入额外错误类型。
enum ValueResult<Success> {
    case success(Success)
    case failure(String)
}

/// PLAN-055 / T-077：全局错误弹窗中心。
/// 任何链路出错调用 AppErrorCenter.shared.show("原因")，根 View 的唯一 .alert 自动弹出。
/// 用 message 非空驱动弹窗；连续错误覆盖为最后一条，不堆积。
/// 所有写入都切到主线程，避免 Picker/BLE 回调线程直接改 @Published。
final class AppErrorCenter: ObservableObject {
    static let shared = AppErrorCenter()
    @Published var message: String?

    func show(_ text: String) {
        // 只捕获 String（Sendable），用静态单例赋值，避免 Swift 6 捕获非 Sendable 的 self。
        DispatchQueue.main.async { AppErrorCenter.shared.message = text }
    }

    func clear() {
        DispatchQueue.main.async { AppErrorCenter.shared.message = nil }
    }
}
