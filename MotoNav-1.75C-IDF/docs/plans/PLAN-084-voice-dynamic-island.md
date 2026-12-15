# PLAN-084 语音唤醒弹窗重设计（灵动岛风格）

| 项 | 内容 |
|---|---|
| 任务 | T-132（灵动岛弹窗）、T-134（聆听窄条常驻）；前序 T-131 修复静止表盘擦除 |
| 状态 | 已验收（用户烧录验证通过，2026-12-15；T-132 灵动岛弹窗 + T-134 聆听窄条常驻） |
| 改动范围 | `voice_ui.h`、`MotoNav.ino`（loop force 条件），不新增资源、不动分区 |

## 一、背景与目标

原语音弹窗是一条 200×40 的静态黑底描边胶囊（T-103），命中显示 3 秒后消失。用户反馈"没创意"，参考 iOS 灵动岛 / 小米小爱 / Siri 重新设计。

用户决策（AskUserQuestion）：
- **方案 A 灵动岛波形胶囊**：不遮车速数字、改动最小、风险最低。
- **全程动画**：3 秒显示期内每帧重画，波形/展开/收起流畅动起来；代价是静止表盘（Halo/GradientSpeed）短暂满帧耗电，用户接受。

备选方案 B（Siri 流光球）会遮数字、C（小爱光环）需挪位，均未采用。

**T-134 增量（用户后续要求）**：原弹窗 3 秒收起，但语音命令窗口是 6 秒（CONFIG_VP_CMD_WINDOW_MS），中间 3 秒出现"提示已消失但指令仍有效"的盲区。用户选择方案 3：唤醒弹窗 3 秒后不消失，收窄为**聆听条**常驻到窗口超时，让提示可见时长覆盖整个指令有效窗口。

## 二、设计规格

- 药丸：宽 232、高 48、圆角 24，顶部 y=44（避开状态栏角上的蓝牙/电量）。
- 描边与波形用每个语音词自己的专属色（11 个词：唤醒紫、开灯青、巡航 teal…），辨识度保留。
- **弹出** 260ms：宽度按 `easeOutCubic` 从 0 展开到满宽（232×48）；
- **满弹窗保持**：左侧 5 根波形条按不同相位的 `sin(millis()/150 + i*0.9)` 跳动，高度 4~22px；右侧 `cn24` 中文词（scale=0.78，视觉居中右移 26px 给波形让位）；
- **收窄**（仅唤醒）220ms：宽 232→112、高 48→30，缓出到聆听条；
- **聆听条常驻**（仅唤醒）：宽 112×30，居中 3 根波形条继续跳动、无文字，表示"仍在聆听"；
- **收起** 220ms：按 `easeInCubic` 缩回 0。
- 内容在尺寸系数 `scale>=0.92` 才落笔，避免动画过程中被裁切/溢出药丸。

## 三、状态机（voice_ui.h）

`VoiceUiState` 增加 `dismissAt`（0=保持中；非 0=收起动画开始时刻）。

- 命中入队：`resultId=id, shownAt=now, dismissAt=0`；
- `dismissAt==0` 且 `age>=holdMs` → `dismissAt=now`（进入收起，**resultId 仍≥0**），其中 `holdMs` 按 id 分流（T-134）：
  - **唤醒 id=0**：`holdMs=VOICE_UI_LISTEN_MS=CONFIG_VP_CMD_WINDOW_MS(6000)` —— 3 秒后绘制层进入聆听条，但状态机要等到 6 秒窗口超时才收起；
  - **指令 id≥1**：`holdMs=VOICE_UI_CAPSULE_MS(3000)` —— 识别成功即关窗，3 秒后直接收起。
- 收到新事件（含后续指令）重置 `shownAt`/`dismissAt`，自然打断聆听态；
- `dismissAt!=0 && now-dismissAt>=220ms` → `resultId=-1, dismissAt=0`（真正清显）。

**兼容 T-131**：收起期间 `resultId>=0`，loop 里 `voiceCapNow` 仍为 true，胶囊每帧重画；真正消失那一帧 `voiceJustDismissed=true`，触发一次 `drawHomeClock(true)` 整帧重画擦掉残留。

## 四、刷新链路

- `voiceUiTick()`：`resultId>=0` 期间每帧置 `needFlush=true`（驱动动画推屏）。
- `MotoNav.ino` loop：`drawHomeClock(voiceJustDismissed || voiceCapNow)` —— 动画期强制静止表盘逐帧重画，波形条才不会留在旧帧上。持续重画的表盘（默认扫秒、Summer）收 `force=true` 无副作用。

## 五、验证

- `tools/voice_preview/`：host shim（stub FreeRTOS/音频引擎/业务函数 + `voice_ui.h` 同目录快照），`zig c++` 编译零错误。
  - 注意：`voice_ui.h` 用引号 include 同目录真实 `audio_hw.h`/`sr_engine.h`，stub 目录 `-I` 优先级被绕过，故把 `voice_ui.h`/`voice_words.h` 复制成 shim 同目录快照再验证；快照与真源 `diff -q` 一致。
- 渲染 13 帧：`sheet_wake.png`（唤醒完整流程：弹出→满弹窗→收窄→聆听条常驻→收起→消失）、`sheet_cmd.png`（指令流程：满弹窗→收起→消失，无聆听态）。
  - shim 必须调用 `voiceUiInit()` 建队列，否则 `voiceUiTick()` 首行 `s_voiceCmdQ==nullptr` 早退，状态机不推进——曾因此误判为收起动画失效。
  - 用逐帧推进时间（`advanceTo`）而非手动塞 `dismissAt`，才能验证真实状态机流转；最终帧非黑像素数为 0，确认无残影。
- `git diff --check` 干净。

## 六、用户验收清单

**实机验收**：用户本地 `idf.py -p COM3 flash monitor` 烧录验证通过（2026-12-15），灵动岛展开/波形跳动/3 秒收窄为聆听条/常驻至 6 秒/收起消失均正常，指令流程无聆听态，各表盘切盘无残影。原验收清单如下（均已通过）：

1. `$VP,0` 注入唤醒词，观察弹窗从中间平滑展开（非瞬间出现）；
2. 保持期左侧 5 根波形条持续跳动，右侧"你好小鑫"紫色显示；
3. 3 秒后弹窗**收窄为聆听条**（3 根波形居中跳动、无文字），一直保持到约 6 秒才收起消失，不留残影；
4. 在聆听条期间（3~6s）说指令，弹窗应切回满弹窗显示识别结果、再 3 秒后收起；
5. 依次在默认表盘、Halo、GradientSpeed、Summer 下测试，切盘不影响弹窗；
6. 换其它命令（`$VP,8` 巡航等）确认描边/波形颜色随词变化，且指令走的是"3 秒满弹窗→收起"（无聆听条）；
7. 屏保/锁屏/系统菜单期间弹窗不显示（沿用原逻辑）。
