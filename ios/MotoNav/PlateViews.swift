import SwiftUI

// MARK: - 车牌徽章（按车辆类型着蓝 / 绿 / 黄牌底色）

struct PlateBadge: View {
    let text: String
    let type: PlateVehicleType
    var fontSize: CGFloat = 15

    var body: some View {
        Text(text)
            .font(.system(size: fontSize, weight: .semibold, design: .monospaced))
            .foregroundColor(type == .motorcycle ? .black : .white)
            .lineLimit(1)
            .minimumScaleFactor(0.6)
            .padding(.horizontal, fontSize * 0.5)
            .padding(.vertical, fontSize * 0.26)
            .background(RoundedRectangle(cornerRadius: fontSize * 0.32).fill(Self.color(type)))
            .overlay(RoundedRectangle(cornerRadius: fontSize * 0.32).stroke(Color.white.opacity(0.45), lineWidth: 0.5))
    }

    /// 蓝牌：燃油客车；绿牌：纯电 / 插混；黄牌：摩托车
    static func color(_ type: PlateVehicleType) -> Color {
        switch type {
        case .fuel: return Color(red: 0.10, green: 0.34, blue: 0.78)
        case .electric, .hybrid: return Color(red: 0.13, green: 0.58, blue: 0.32)
        case .motorcycle: return Color(red: 0.93, green: 0.72, blue: 0.15)
        }
    }
}

// MARK: - 车牌管理（我的 › 通用 › 车牌）

struct PlateSettingsView: View {
    @ObservedObject private var settings = Settings.shared
    @State private var editor: PlateEditorTarget?
    @State private var pendingDelete: PlateVehicle?

    struct PlateEditorTarget: Identifiable {
        let id = UUID()
        var plate: PlateVehicle?
        var makeDefault: Bool
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                if settings.plates.isEmpty {
                    CardView {
                        Text("还没有车牌").font(.headline).foregroundColor(AppTheme.text)
                        Text("添加车牌后，每次规划路线会自动按默认车牌规避限行；也可以临时关闭或换用其他车牌。")
                            .font(.caption).foregroundColor(AppTheme.sub)
                    }
                } else {
                    CardView {
                        ForEach(Array(settings.plates.enumerated()), id: \.element.id) { idx, p in
                            row(p)
                            if idx < settings.plates.count - 1 { Divider().opacity(0.35) }
                        }
                    }
                    Text("点击车牌设为默认。默认车牌在每次进入规划时会自动开启「车牌限行」；手动关闭或临时换牌只对本次规划生效。")
                        .font(.caption2).foregroundColor(AppTheme.sub)
                }
                PillButton(title: "添加车牌", color: AppTheme.accent) {
                    editor = PlateEditorTarget(plate: nil, makeDefault: settings.plates.isEmpty)
                }
                Text("车牌只保存在本机，不会上传；仅在驾车算路时通过高德导航 SDK 的车辆信息接口用于规避限行（高德网页兼容路线不支持车牌）。")
                    .font(.caption2).foregroundColor(AppTheme.sub)
            }
            .padding(.horizontal, 16)
            .padding(.top, 12)
            .padding(.bottom, 32)
        }
        .background(AppTheme.bg.ignoresSafeArea())
        .navigationTitle("车牌管理")
        .navigationBarTitleDisplayMode(.inline)
        .sheet(item: $editor) { t in
            PlateEditorView(original: t.plate, makeDefault: t.makeDefault)
        }
        .alert("删除车牌？", isPresented: Binding(get: { pendingDelete != nil },
                                              set: { if !$0 { pendingDelete = nil } })) {
            Button("删除", role: .destructive) {
                if let p = pendingDelete { settings.deletePlate(p.id) }
                pendingDelete = nil
            }
            Button("取消", role: .cancel) { pendingDelete = nil }
        } message: {
            Text(pendingDelete.map { "将删除 \($0.display)（\($0.type.title)）" } ?? "")
        }
    }

    private func row(_ p: PlateVehicle) -> some View {
        let isDefault = settings.defaultPlate?.id == p.id
        return HStack(spacing: 10) {
            Button { settings.setDefaultPlate(p.id) } label: {
                HStack(spacing: 12) {
                    PlateBadge(text: p.display, type: p.type, fontSize: 15)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(p.type.title).font(.subheadline).foregroundColor(AppTheme.text)
                        Text(isDefault ? "默认车牌" : "点击设为默认")
                            .font(.caption)
                            .foregroundColor(isDefault ? AppTheme.accent : AppTheme.sub)
                    }
                    Spacer(minLength: 0)
                    Image(systemName: isDefault ? "largecircle.fill.circle" : "circle")
                        .font(.system(size: 19))
                        .foregroundColor(isDefault ? AppTheme.accent : AppTheme.sub.opacity(0.7))
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            Menu {
                Button("编辑") { editor = PlateEditorTarget(plate: p, makeDefault: false) }
                Button("删除", role: .destructive) { pendingDelete = p }
            } label: {
                Image(systemName: "ellipsis")
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundColor(AppTheme.sub)
                    .frame(width: 32, height: 36)
                    .contentShape(Rectangle())
            }
        }
        .padding(.vertical, 4)
    }
}

// MARK: - 添加 / 编辑车牌（自绘车牌键盘 + 7/8 位即时校验）

struct PlateEditorView: View {
    @Environment(\.dismiss) private var dismiss
    @ObservedObject private var settings = Settings.shared
    private let original: PlateVehicle?
    @State private var number: String
    @State private var type: PlateVehicleType
    @State private var makeDefault: Bool

    init(original: PlateVehicle?, makeDefault: Bool) {
        self.original = original
        _number = State(initialValue: original?.number ?? "")
        _type = State(initialValue: original?.type ?? .fuel)
        _makeDefault = State(initialValue: makeDefault)
    }

    private var check: PlateCheck { PlateRule.check(number) }
    private var canSave: Bool { check.isValid }
    private var isInvalid: Bool { if case .invalid = check { return true }; return false }

    var body: some View {
        VStack(spacing: 0) {
            header
            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    previewCard
                    typeCard
                    defaultCard
                }
                .padding(16)
            }
            PlateKeyboard(number: $number)
        }
        .background(AppTheme.bg.ignoresSafeArea())
    }

    private var header: some View {
        ZStack {
            HStack {
                Button("取消") { dismiss() }.foregroundColor(AppTheme.sub)
                Spacer()
                Button("保存") { save() }
                    .font(.headline)
                    .foregroundColor(canSave ? AppTheme.accent : AppTheme.sub.opacity(0.5))
                    .disabled(!canSave)
            }
            Text(original == nil ? "添加车牌" : "编辑车牌")
                .font(.headline).foregroundColor(AppTheme.text)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
        .background(AppTheme.card)
    }

    private var previewCard: some View {
        CardView {
            HStack {
                Spacer()
                PlateBadge(text: number.isEmpty ? "请选择省份简称" : PlateRule.display(number),
                           type: type,
                           fontSize: number.isEmpty ? 15 : 26)
                Spacer()
            }
            .padding(.vertical, 6)
            HStack(spacing: 6) {
                Image(systemName: check.isValid ? "checkmark.circle.fill"
                                    : (isInvalid ? "exclamationmark.circle.fill" : "info.circle"))
                    .foregroundColor(check.isValid ? AppTheme.green : (isInvalid ? AppTheme.orange : AppTheme.sub))
                Text(check.message)
                    .font(.caption)
                    .foregroundColor(check.isValid ? AppTheme.green : (isInvalid ? AppTheme.orange : AppTheme.sub))
            }
            if check == .valid(.standard) && type.expectsNewEnergy {
                Text("提醒：\(type.title)通常为 8 位新能源号牌，请确认位数是否填错。")
                    .font(.caption2).foregroundColor(AppTheme.orange)
            }
        }
    }

    private var typeCard: some View {
        CardView {
            Text("车辆类型").font(.subheadline.weight(.semibold)).foregroundColor(AppTheme.text)
            Picker("车辆类型", selection: $type) {
                ForEach(PlateVehicleType.allCases) { t in Text(t.title).tag(t) }
            }
            .pickerStyle(.segmented)
            Text("高德按车辆类型判断限行规则；纯电、插混为 8 位新能源号牌，燃油、摩托为 7 位。")
                .font(.caption2).foregroundColor(AppTheme.sub)
        }
    }

    private var defaultCard: some View {
        CardView {
            Toggle("设为默认车牌", isOn: $makeDefault).foregroundColor(AppTheme.text).tint(AppTheme.accent)
            Text("默认车牌在每次进入规划时会自动开启「车牌限行」。")
                .font(.caption2).foregroundColor(AppTheme.sub)
        }
    }

    private func save() {
        guard canSave else { return }
        var p = original ?? PlateVehicle(number: number, type: type)
        p.number = number
        p.type = type
        settings.upsertPlate(p, makeDefault: makeDefault)
        dismiss()
    }
}

// MARK: - 自绘车牌键盘（不依赖系统 / 第三方输入法）

/// 第 1 位只出 31 个省份简称；选了省份后切到字母数字键盘：
/// 第 2 位只接受字母，第 3 位起接受字母和数字（均不含 I、O），最多 8 位。
struct PlateKeyboard: View {
    @Binding var number: String

    private let letterRows: [[Character]] = [Array("QWERTYUIOP"), Array("ASDFGHJKL"), Array("ZXCVBNM")]
    private let digitRow: [Character] = Array("1234567890")

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            if number.isEmpty {
                Text("第 1 位 · 省份简称").font(.caption2).foregroundColor(AppTheme.sub)
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 5), count: 8), spacing: 5) {
                    ForEach(Array(PlateRule.provinces.enumerated()), id: \.offset) { _, ch in
                        key(ch)
                    }
                }
            } else {
                Text(stepHint).font(.caption2).foregroundColor(AppTheme.sub)
                if number.count >= 2 {
                    HStack(spacing: 4) {
                        ForEach(Array(digitRow.enumerated()), id: \.offset) { _, ch in key(ch) }
                    }
                }
                ForEach(Array(letterRows.enumerated()), id: \.offset) { idx, row in
                    HStack(spacing: 4) {
                        ForEach(Array(row.enumerated()), id: \.offset) { _, ch in key(ch) }
                        if idx == letterRows.count - 1 {
                            Button { deleteLast() } label: {
                                Image(systemName: "delete.left")
                                    .font(.system(size: 17, weight: .medium))
                                    .foregroundColor(AppTheme.text)
                                    .frame(width: 52, height: 42)
                                    .background(RoundedRectangle(cornerRadius: 7).fill(AppTheme.secondaryFill))
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
            }
        }
        .padding(.horizontal, 8)
        .padding(.top, 10)
        .padding(.bottom, 10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(AppTheme.card)
    }

    private var stepHint: String {
        if number.count == 1 { return "第 2 位 · 发牌机关字母（A–Z）" }
        return "第 \(number.count + 1) 位 · 字母或数字（不含 I、O）"
    }

    private func key(_ ch: Character) -> some View {
        Button { tap(ch) } label: {
            Text(String(ch))
                .font(.system(size: number.isEmpty ? 17 : 18, weight: .medium))
                .foregroundColor(AppTheme.text)
                .frame(maxWidth: .infinity, minHeight: number.isEmpty ? 38 : 42)
                .background(RoundedRectangle(cornerRadius: 7).fill(AppTheme.sunken))
        }
        .buttonStyle(.plain)
    }

    private func tap(_ ch: Character) {
        if number.isEmpty {
            guard PlateRule.provinces.contains(ch) else { return }
        } else if number.count == 1 {
            guard PlateRule.letters.contains(ch) else { return }
        } else {
            guard number.count < PlateRule.maxLength,
                  PlateRule.letters.contains(ch) || PlateRule.digits.contains(ch) else { return }
        }
        number.append(ch)
    }

    private func deleteLast() {
        guard !number.isEmpty else { return }
        number.removeLast()
    }
}

// MARK: - 本次使用车牌（路线选项里的临时选择弹层；不改默认车牌）

struct PlatePickerSheet: View {
    @Environment(\.dismiss) private var dismiss
    @ObservedObject private var settings = Settings.shared
    /// 选完后通知规划页按新选择重新规划
    var onChange: () -> Void = {}

    var body: some View {
        NavigationView {
            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    CardView {
                        ForEach(Array(settings.plates.enumerated()), id: \.element.id) { idx, p in
                            Button {
                                settings.planPlateChoice = .plate(p.id)
                                settings.planPlateRestricted = true
                                onChange()
                                dismiss()
                            } label: {
                                optionRow(title: p.type.title,
                                          subtitle: settings.defaultPlate?.id == p.id ? "默认车牌" : nil,
                                          badge: p,
                                          selected: settings.planPlateRestricted && settings.planPlateChoice == .plate(p.id))
                            }
                            .buttonStyle(.plain)
                            if idx < settings.plates.count - 1 { Divider().opacity(0.35) }
                        }
                        Divider().opacity(0.35)
                        Button {
                            settings.planPlateChoice = .none
                            settings.planPlateRestricted = false
                            onChange()
                            dismiss()
                        } label: {
                            optionRow(title: "本次不使用车牌", subtitle: "本次规划不按限行规避", badge: nil,
                                      selected: !settings.planPlateRestricted || settings.planPlateChoice == .none)
                        }
                        .buttonStyle(.plain)
                    }
                    Text("临时换牌只对本次规划生效，不会修改默认车牌；每次重新进入规划页会恢复为默认车牌。")
                        .font(.caption2).foregroundColor(AppTheme.sub)
                }
                .padding(16)
            }
            .background(AppTheme.bg.ignoresSafeArea())
            .navigationTitle("本次使用车牌")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("关闭") { dismiss() } }
            }
        }
    }

    private func optionRow(title: String, subtitle: String?, badge: PlateVehicle?, selected: Bool) -> some View {
        HStack(spacing: 12) {
            if let b = badge {
                PlateBadge(text: b.display, type: b.type, fontSize: 14)
            } else {
                Image(systemName: "nosign").font(.system(size: 16)).foregroundColor(AppTheme.sub).frame(width: 92, alignment: .leading)
            }
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.subheadline).foregroundColor(AppTheme.text)
                if let s = subtitle { Text(s).font(.caption).foregroundColor(AppTheme.sub) }
            }
            Spacer(minLength: 0)
            Image(systemName: selected ? "largecircle.fill.circle" : "circle")
                .font(.system(size: 19))
                .foregroundColor(selected ? AppTheme.accent : AppTheme.sub.opacity(0.7))
        }
        .padding(.vertical, 8)
        .contentShape(Rectangle())
    }
}
