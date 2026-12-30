import Foundation

/// 车牌车辆类型（映射高德 AMapNaviVehicleInfo.type）
enum PlateVehicleType: Int, Codable, CaseIterable, Identifiable {
    case fuel = 0, electric = 1, hybrid = 2, motorcycle = 3
    var id: Int { rawValue }

    var title: String {
        switch self {
        case .fuel: return "燃油客车"
        case .electric: return "纯电客车"
        case .hybrid: return "插混客车"
        case .motorcycle: return "摩托车"
        }
    }

    /// 高德 AMapNaviVehicleInfo.type：0 燃油客车 / 2 纯电客车 / 4 插混客车 / 11 摩托车（SDK 8.0.0 起）
    var amapType: Int {
        switch self {
        case .fuel: return 0
        case .electric: return 2
        case .hybrid: return 4
        case .motorcycle: return 11
        }
    }

    /// 纯电、插混按 8 位新能源号牌（绿牌）；燃油、摩托按 7 位
    var expectsNewEnergy: Bool { self == .electric || self == .hybrid }
}

/// 一块已保存的车牌。number 是规范化后的纯字母数字（省份简称 + 发牌机关字母 + 序号，大写、不含「·」）。
struct PlateVehicle: Codable, Equatable, Identifiable {
    var id = UUID()
    var number: String
    var type: PlateVehicleType

    /// 展示用：「京A·8K2M5」
    var display: String { PlateRule.display(number) }
    /// 发给高德的 vehicleId：不带「·」，如「京A8K2M5」
    var vehicleId: String { number }
    var amapType: Int { type.amapType }
}

/// 本次规划的车牌选择（只在内存里；每次进入规划页由 Settings.resetPlanPlate() 恢复默认车牌）
enum PlanPlateChoice: Equatable {
    case followDefault        // 跟随设置里的默认车牌
    case none                 // 本次不使用车牌
    case plate(UUID)          // 临时换成另一块已配置车牌（不修改默认车牌）
}

/// 7 位普通号牌 / 8 位新能源号牌
enum PlateKind: Equatable { case standard, newEnergy }

/// 车牌输入与保存校验结果
enum PlateCheck: Equatable {
    case empty
    case partial(Int)
    case invalid(String)
    case valid(PlateKind)

    var isValid: Bool {
        if case .valid = self { return true }
        return false
    }

    /// 输入框下方的即时提示
    var message: String {
        switch self {
        case .empty: return "请选择省份简称"
        case .partial(let n):
            if n == 1 { return "请选择发牌机关字母（A–Z）" }
            if n < 7 { return "已输入 \(n) 位，普通车牌还需 \(7 - n) 位" }
            return "已输入 \(n) 位，新能源车牌还需 \(8 - n) 位"
        case .invalid(let text): return text
        case .valid(.standard): return "普通车牌（7 位），可保存"
        case .valid(.newEnergy): return "新能源车牌（8 位），可保存"
        }
    }
}

/// 车牌号规则：
/// - 第 1 位：31 个省份简称（京津沪渝冀豫云辽黑湘皖鲁新苏浙赣鄂桂甘晋蒙陕吉闽贵粤青藏川宁琼）
/// - 第 2 位：发牌机关代号字母；第 3 位起为字母或数字；全程不含 I、O（避免与 1、0 混淆）
/// - 总长 7 位（普通 / 摩托）或 8 位（新能源）
/// - 特殊号牌（使 / 领 / 警 / 学 / 港 / 澳 及末位汉字）暂不支持
enum PlateRule {
    static let provinces: [Character] = Array("京津沪渝冀豫云辽黑湘皖鲁新苏浙赣鄂桂甘晋蒙陕吉闽贵粤青藏川宁琼")
    static let letters: [Character] = Array("ABCDEFGHJKLMNPQRSTUVWXYZ")
    static let digits: [Character] = Array("0123456789")
    static let standardLength = 7
    static let newEnergyLength = 8
    static let maxLength = 8

    /// 去掉空白与「· / • / - / .」并转大写（不做字符集判断，合法性交给 check）
    static func normalize(_ text: String) -> String {
        var out = ""
        for ch in text.uppercased() {
            if ch == "·" || ch == "•" || ch == "-" || ch == "." || ch == " " || ch == "\t" || ch == "\n" { continue }
            out.append(ch)
        }
        return out
    }

    /// 展示格式：「京A·8K2M5」（不足 2 位原样返回）
    static func display(_ raw: String) -> String {
        let s = normalize(raw)
        guard s.count >= 2 else { return s }
        return String(s.prefix(2)) + "·" + String(s.dropFirst(2))
    }

    static func isValid(_ raw: String) -> Bool { check(raw).isValid }

    /// 逐位校验：输入过程中也能给出即时提示
    static func check(_ raw: String) -> PlateCheck {
        let chars = Array(normalize(raw))
        if chars.isEmpty { return .empty }
        guard provinces.contains(chars[0]) else {
            return .invalid(chars[0].isASCII ? "第 1 位应为省份简称" : "暂不支持该省份简称或特殊号牌")
        }
        if chars.count == 1 { return .partial(1) }
        guard letters.contains(chars[1]) else {
            return .invalid("第 2 位应为发牌机关字母（不含 I、O）")
        }
        for ch in chars.dropFirst(2) where !(letters.contains(ch) || digits.contains(ch)) {
            return .invalid("只能包含字母和数字（不含 I、O）")
        }
        switch chars.count {
        case standardLength: return .valid(.standard)
        case newEnergyLength: return .valid(.newEnergy)
        default:
            return chars.count < standardLength ? .partial(chars.count) : .invalid("车牌号最多 8 位")
        }
    }
}
