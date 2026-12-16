#pragma once
// PLAN-077 / T-103 语音 UI 层 —— 主编译单元内实现（include 顺序：DeviceContext.h + CnText.h 之后）。
// core1 语音回调只 xQueueSend；core0 loop 帧首非阻塞消费 + 顶部胶囊显示（3 秒自动消失）。
// T-127 起：三条命令（8 开启巡航 / 9 关闭巡航 / 10 切换表盘）在 core0 消费时驱动真实业务；
// 其余 id 仍只显示胶囊。core1 回调依旧只入队，业务函数全部在 core0 的 voiceUiTick() 里调用。
// T-135：开启巡航改为 cruiseStartRequest() 只发 T,CS 请求 App；App 成功回 #z,1 才由 BLE 路径 cruiseStart() 进巡航。
//
// 依赖（由 MotoNav.ino 的 include 顺序保证）：
//   - DeviceContext.h  → gfx / millis() / RGB565 / 画布
//   - CnText.h         → cnTextCentered / cn24
//   - voice_words.h    → g_vp_words / VP_ID_*（独立 TU 定义）
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "voice_words.h"
#include "audio_hw.h"
#include "sr_engine.h"

#define VOICE_UI_CAPSULE_MS   3000UL
// PLAN-084 / T-132：灵动岛弹窗动效时长。弹出展开 260ms、收起收缩 220ms，动画期间需要持续重画。
#define VOICE_UI_INTRO_MS     260UL
#define VOICE_UI_OUTRO_MS     220UL
// PLAN-084 / T-134：唤醒弹窗 3s 后收窄为聆听条，常驻到识别窗口超时才消失。
// 与 sr_engine.c 的 CONFIG_VP_CMD_WINDOW_MS 对齐，让"提示可见时长"覆盖整个"指令有效窗口"。
#define VOICE_UI_SHRINK_MS    220UL                 // 满弹窗 → 聆听条的收窄动画
#ifndef CONFIG_VP_CMD_WINDOW_MS
#define CONFIG_VP_CMD_WINDOW_MS 6000               // 兜底；真机由 sdkconfig.h 提供
#endif
#define VOICE_UI_LISTEN_MS    ((uint32_t)CONFIG_VP_CMD_WINDOW_MS)
#define VOICE_UI_Q_LEN        4

// 显示状态（core0 独占写；core1 只通过队列传 id）
struct VoiceUiState {
    int  resultId;               // -1=无显示；0..10 = VP_ID_*
    uint32_t shownAt;            // millis() 命中时刻
    uint32_t dismissAt;          // T-132：0=保持中；非0=收起动画开始时刻（收起期间 resultId 仍 >=0）
};

static QueueHandle_t s_voiceCmdQ = nullptr;
VoiceUiState voiceCmd = { -1, 0, 0 };

// T-124: UI 链路打点（只读近似值，供 $VOICE 定位"wake=1 但界面无变化"的断点）。
// 三级计数应逐级递减但都 >0：cbEnq >= uiDeq >= drawCalls；哪一级停了断点就在那。
static volatile uint32_t s_vp_cb_enq    = 0;  // core1 回调成功入队次数
static volatile uint32_t s_vp_cb_drop   = 0;  // 回调被过滤/队列满丢弃次数
static volatile uint32_t s_vp_ui_deq    = 0;  // core0 loop 消费队列次数
static volatile uint32_t s_vp_draw_calls= 0;  // drawVoiceCapsule 实际落笔次数

// 供 $VOICE 读取（SerialConsole.h 与本页面同属主编译单元）。
static inline void voiceUiProbe(uint32_t *enq, uint32_t *drop, uint32_t *deq,
                                uint32_t *draw, int *resultId, uint32_t *shownAt)
{
    if (enq)     *enq     = s_vp_cb_enq;
    if (drop)    *drop    = s_vp_cb_drop;
    if (deq)     *deq     = s_vp_ui_deq;
    if (draw)    *draw    = s_vp_draw_calls;
    if (resultId)*resultId= voiceCmd.resultId;
    if (shownAt) *shownAt = voiceCmd.shownAt;
}

// T-127: 业务动作计数（仅 8/9/10 计入；供 $VOICE 验证"识别到了但业务没动"）。
static volatile uint32_t s_vp_act_cnt = 0;
static inline uint32_t voiceUiActionCount() { return s_vp_act_cnt; }

// T-127: 把命令落到真实业务，全部在 core0（loop）执行——与触摸/BLE 命令同核，避免跨核写全局量。
// cruiseStartRequest/cruiseExit/dialCycle 的声明在 FunctionDeclarations.h（include 顺序早于本文件）。
// cruiseOn/inNav/dialStyle/needFlush/log 宏来自 DeviceContext.h + Log.h（同样早于本文件）。
static inline void voiceApplyBusiness(int id)
{
    switch (id) {
        case VP_ID_CRUISE_ON:  cruiseStartRequest(); break;  // T-135：只发 T,CS 请求 App 启动，App 成功回 #z,1 才进巡航
        case VP_ID_CRUISE_OFF: cruiseExit();  break;   // 与板端主动退出同一入口（完整清理 + 通知 App）
        case VP_ID_DIAL_NEXT:  dialCycle();   break;   // 与主页点按循环同一入口（dialStyleSet 会持久化）
        default: return;                              // 唤醒及其它命令只显示胶囊
    }
    s_vp_act_cnt++;
    needFlush = true;
    LOGI("[VPACT] id=%d act=%u cruise=%d inNav=%d dial=%d",
         id, (unsigned)s_vp_act_cnt, (int)cruiseOn, (int)inNav, dialStyle);
}

// T-124: 调试注入——从串口直接把一个语音结果塞进队列，绕过识别链路，
// 用来判断"屏幕不弹胶囊"是识别回调的问题还是显示链路的问题。0=唤醒词，8=开启巡航。
static inline int voiceUiInject(int id)
{
    if (s_voiceCmdQ == nullptr) return -1;
    if (id < 0 || id >= VP_WORD_COUNT) return -2;
    int copy = id;
    return (xQueueSend(s_voiceCmdQ, &copy, 0) == pdTRUE) ? 0 : -3;
}

// core1 回调（extern "C"，匹配 vp_sr_cb_t）：只投递 id，不写 core0 全局量。
extern "C" void voice_on_sr_event(const vp_sr_evt_t *ev, void *ctx)
{
    (void)ctx;
    if (s_voiceCmdQ == nullptr || ev == nullptr) { s_vp_cb_drop++; return; }
    // 只显示唤醒与命令事件；超时不显示。
    if (ev->type != VP_SR_WAKE && ev->type != VP_SR_CMD) { s_vp_cb_drop++; return; }
    int id = (ev->type == VP_SR_WAKE) ? VP_ID_WAKE : ev->word_id;
    if (id < 0 || id >= VP_WORD_COUNT) { s_vp_cb_drop++; return; }
    if (xQueueSend(s_voiceCmdQ, &id, 0) == pdTRUE) s_vp_cb_enq++;
    else s_vp_cb_drop++;   // 队列满则丢弃最新
}

// T-126: 语音灵敏度 NVS 持久化（与工程其它设置共用 "motonav" 命名空间）。
// 键：vpwake(float, 0=未设过=模型默认), vpcmd(int, 0=未设过=用编译默认), vpgain(float, 0=未设过=用24dB)。
// 依赖 DeviceContext.h 已 include <Preferences.h> 且在本文件之前；pendingVoiceAck 亦在其内定义。
inline void voiceSettingsRestore()
{
    float wake = 0.0f; int cmd = 0; float gain = 0.0f;
    Preferences pr;
    if (pr.begin("motonav", true)) {          // readonly
        wake = pr.getFloat("vpwake", 0.0f);
        cmd  = pr.getInt   ("vpcmd",  0);
        gain = pr.getFloat ("vpgain", 0.0f);
        pr.end();
    }
    if (wake > 0.0f) sr_engine_set_wake_threshold(wake);
    if (cmd  > 0)    sr_engine_set_cmd_threshold(cmd);
    if (gain > 0.0f) audio_hw_set_gain(gain);
    LOGI("voice settings restore: wake=%.4f cmd=%d gain=%.1f",
         wake, cmd, gain);
}

// 把当前生效值构造为 BLE ACK：VP,wake,x,cmd,y,gain,z（x=0 表示模型默认）。
inline void voiceSettingsAck()
{
    float wake = 0.0f; int cmd = 0;
    sr_engine_get_thresholds(&wake, &cmd);
    pendingVoiceAck = String("VP,wake,") + String(wake, 4) +
                      ",cmd," + String(cmd) +
                      ",gain," + String(audio_hw_get_gain(), 1);
}

// setup 末尾：建队列 + 启动语音引擎（回调绑定 core1 → 队列）。
inline void voiceUiInit()
{
    LOGI("voice UI: init begin");
    s_voiceCmdQ = xQueueCreate(VOICE_UI_Q_LEN, sizeof(int));
    if (s_voiceCmdQ == nullptr) {
        LOGE("voice UI queue create failed");
        return;
    }
    // PLAN-077 实施遗漏补救：sr_engine_init 之前必须先做 I2S/ES7210 初始化，
    // 否则 feed_task 的 audio_hw_read() 永远返回 INVALID_STATE（语音链路等于没有麦克风）。
    // T-137：RMS 自检只用于开机打一条电平诊断日志，并非初始化必需。原 3s 同步等待
    // 发生在 gfx->begin() 之前，是开机黑屏的主因；缩短到 200ms 保留诊断价值，
    // 又不长时间堵住屏幕点亮。真正的麦克风可用性由上面的 audio_hw_init 保证。
    const int channels = (int)strlen(CONFIG_VP_AFE_INPUT_FORMAT);
    LOGI("voice UI: audio_hw_init channels=%d", channels);
    esp_err_t ae = audio_hw_init(channels);
    if (ae != ESP_OK) {
        LOGE("audio_hw_init failed: %d", (int)ae);
        return;
    }
    audio_hw_selftest(200);
    LOGI("voice UI: sr_engine_init begin");
    esp_err_t e = sr_engine_init(voice_on_sr_event, nullptr);
    if (e != ESP_OK) LOGE("sr_engine_init failed: %d", (int)e);
    else {
        voiceSettingsRestore();   // T-126: 引擎就绪后恢复 iOS App 保存的灵敏度
        LOGI("voice UI ready: wake=%s, %d words", g_vp_words[VP_ID_WAKE].display, VP_WORD_COUNT);
    }
}

// loop 帧首（core0）：非阻塞消费队列 + 3 秒到期清显。
inline void voiceUiTick()
{
    if (s_voiceCmdQ == nullptr) return;
    int id;
    uint32_t now = millis();
    while (xQueueReceive(s_voiceCmdQ, &id, 0) == pdTRUE) {
        voiceCmd.resultId  = id;
        voiceCmd.shownAt   = now;
        voiceCmd.dismissAt = 0;           // T-132: 新命中重置收起态
        s_vp_ui_deq++;                    // T-124
        needFlush = true;                 // 让静止页面也推一帧，把胶囊画出来
        voiceApplyBusiness(id);           // T-127: core0 驱动真实业务（仅 8/9/10）
    }
    if (voiceCmd.resultId >= 0 && voiceCmd.dismissAt == 0) {
        const uint32_t age = now - voiceCmd.shownAt;
        // T-134: 3 秒到，按事件类型分流。
        //   指令(id>=1)：识别成功即关窗，直接收起消失；
        //   唤醒(id=0) ：收窄成聆听条常驻，直到识别窗口超时（VOICE_UI_LISTEN_MS）才收起。
        const uint32_t holdMs = (voiceCmd.resultId == VP_ID_WAKE)
                              ? VOICE_UI_LISTEN_MS : VOICE_UI_CAPSULE_MS;
        if (age >= holdMs) {
            voiceCmd.dismissAt = now;     // 进入收起动画（resultId 仍 >=0）
            needFlush = true;
        }
    }
    // T-132: 收起动画结束才真正清显。动画期间每帧置 needFlush 驱动波形/展开/收缩。
    if (voiceCmd.resultId >= 0) {
        needFlush = true;
        if (voiceCmd.dismissAt != 0 &&
            (uint32_t)(now - voiceCmd.dismissAt) >= VOICE_UI_OUTRO_MS) {
            voiceCmd.resultId  = -1;
            voiceCmd.dismissAt = 0;
            needFlush = true;             // 清显后再推一帧，让整帧重画擦掉残留
        }
    }
}

// 24-bit 0xRRGGBB → RGB565（语音词表颜色是 24 位，主工程铁律用 565）
static inline uint16_t voiceWordColor565(uint32_t rgb)
{
    return RGB565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

// PLAN-084 / T-132 / T-134：灵动岛语音弹窗 + 聆听窄条。
// 唤醒(id=0)四段：弹出展开 260ms → 满弹窗保持 3s（波形+文字）→ 收窄为聆听条 220ms →
//                 聆听条常驻至识别窗口超时(CONFIG_VP_CMD_WINDOW_MS) → 收起 220ms 消失。
// 指令(id>=1)三段：弹出 → 满弹窗保持 3s → 收起 220ms（识别成功即关窗，无聆听态）。
// 全程由 voiceUiTick 每帧置 needFlush + loop 的 voiceCapNow 强制重画表盘驱动。
#define VOICE_UI_PILL_W    232
#define VOICE_UI_PILL_H    48
#define VOICE_UI_PILL_R    24
#define VOICE_UI_NARROW_W  112                 // 聆听条宽度（只放波形，无文字）
#define VOICE_UI_NARROW_H  30

// 缓出（弹出/收窄）/ 缓入（收起），输入 0..1，输出 0..1。
static inline float voiceEaseOut(float t) { float u = 1.f - t; return 1.f - u * u * u; }
static inline float voiceEaseIn (float t) { return t * t * t; }

// loop 绘制段（drawSysMenu 之后、flush 之前）：画顶部灵动岛弹窗。
inline void drawVoiceCapsule()
{
    if (voiceCmd.resultId < 0 || voiceCmd.resultId >= VP_WORD_COUNT) return;
    const vp_word_t *w = &g_vp_words[voiceCmd.resultId];
    if (w == nullptr || w->display == nullptr) return;

    const uint32_t now  = millis();
    const uint32_t age  = now - voiceCmd.shownAt;
    const bool isWake   = (voiceCmd.resultId == VP_ID_WAKE);

    // scale: 整体尺寸系数 0..1（收起动画用）；narrow: 宽窄插值 0=满弹窗 1=聆听条。
    float scale = 1.f, narrow = 0.f;
    if (voiceCmd.dismissAt != 0) {
        float t = (float)(now - voiceCmd.dismissAt) / (float)VOICE_UI_OUTRO_MS;
        if (t < 0.f) t = 0.f; else if (t > 1.f) t = 1.f;
        scale = 1.f - voiceEaseIn(t);         // 收起：整体缩到 0
        narrow = isWake ? 1.f : 0.f;          // 唤醒从聆听条收起，指令从满弹窗收起
    } else if (age < VOICE_UI_INTRO_MS) {
        float t = (float)age / (float)VOICE_UI_INTRO_MS;
        scale = voiceEaseOut(t < 0.f ? 0.f : (t > 1.f ? 1.f : t));   // 弹出展开
    } else if (isWake && age >= VOICE_UI_CAPSULE_MS) {
        // 唤醒 3s 后收窄为聆听条；SHRINK_MS 内插值，之后常驻 narrow=1。
        float t = (float)(age - VOICE_UI_CAPSULE_MS) / (float)VOICE_UI_SHRINK_MS;
        narrow = voiceEaseOut(t < 0.f ? 0.f : (t > 1.f ? 1.f : t));
    }
    if (scale <= 0.01f) return;

    const int pillW = (int)((VOICE_UI_PILL_W +
                    (VOICE_UI_NARROW_W - VOICE_UI_PILL_W) * narrow) * scale + 0.5f);
    const int pillH = (int)((VOICE_UI_PILL_H +
                    (VOICE_UI_NARROW_H - VOICE_UI_PILL_H) * narrow) * scale + 0.5f);
    const int cx    = LCD_WIDTH / 2;
    const int x     = cx - pillW / 2;
    const int y     = 44;                   // 顶部、避开 drawStatus 状态栏（角上蓝牙/电量）
    const int rad   = (pillH / 2 < pillW / 2) ? pillH / 2 : pillW / 2;
    const uint16_t fill = 0x0000;           // 黑底
    const uint16_t edge = voiceWordColor565(w->color);
    s_vp_draw_calls++;                      // T-124: 真正落笔画了一次弹窗

    gfx->fillRoundRect(x, y, pillW, pillH, rad, fill);
    if (scale > 0.35f) gfx->drawRoundRect(x, y, pillW, pillH, rad, edge);

    // 内容在尺寸到位后再落笔，避免动画过程中被裁切/溢出药丸。
    if (scale >= 0.92f) {
        const int midY = y + pillH / 2;
        const uint16_t dim = RGB565(((w->color >> 16) & 0xFF) >> 2,
                                    ((w->color >> 8) & 0xFF) >> 2,
                                    (w->color & 0xFF) >> 2);
        // 波形条：满弹窗 5 根靠左+文字；聆听条 3 根居中、无文字（表示仍在聆听）。
        const int  bars     = (narrow > 0.5f) ? 3 : 5;
        const int  barGap   = 11;
        const int  barW     = 4;
        const int  barMaxH  = (narrow > 0.5f) ? 16 : 22;
        const int  barsSpan = (bars - 1) * barGap + barW;
        const int  barBaseX = (narrow > 0.5f) ? (cx - barsSpan / 2)
                                              : (x + 20);
        for (int i = 0; i < bars; ++i) {
            float ph = (float)now / 150.f + i * 0.9f;
            float a  = 0.35f + 0.65f * (0.5f + 0.5f * sinf(ph));
            int h = (int)(barMaxH * a + 0.5f);
            if (h < 4) h = 4;
            uint16_t bc = (i % 2 == 0) ? edge : dim;
            gfx->fillRoundRect(barBaseX + i * barGap, midY - h / 2, barW, h, 2, bc);
        }
        // 满弹窗才画文字；聆听条收窄后文字让位给居中波形。
        if (narrow < 0.5f)
            cnTextVisualCenter(cn24, w->display, cx + 26, midY, edge, 0.78f);
    }
}
