#pragma once
// PLAN-077 / T-103 语音 UI 层 —— 主编译单元内实现（include 顺序：DeviceContext.h + CnText.h 之后）。
// core1 语音回调只 xQueueSend；core0 loop 帧首非阻塞消费 + 顶部胶囊显示（3 秒自动消失）。
// T-127 起：三条命令（8 开启巡航 / 9 关闭巡航 / 10 切换表盘）在 core0 消费时驱动真实业务；
// 其余 id 仍只显示胶囊。core1 回调依旧只入队，业务函数全部在 core0 的 voiceUiTick() 里调用。
//
// 依赖（由 MotoNav.ino 的 include 顺序保证）：
//   - DeviceContext.h  → gfx / millis() / RGB565 / 画布
//   - CnText.h         → cnTextCentered / cn24
//   - voice_words.h    → g_vp_words / VP_ID_*（独立 TU 定义）
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "voice_words.h"
#include "audio_hw.h"
#include "sr_engine.h"

#define VOICE_UI_CAPSULE_MS   3000UL
#define VOICE_UI_Q_LEN        4

// 显示状态（core0 独占写；core1 只通过队列传 id）
struct VoiceUiState {
    int  resultId;               // -1=无显示；0..10 = VP_ID_*
    uint32_t shownAt;            // millis() 命中时刻
};

static QueueHandle_t s_voiceCmdQ = nullptr;
VoiceUiState voiceCmd = { -1, 0 };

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
// cruiseStart/cruiseExit/dialCycle 的声明在 FunctionDeclarations.h（include 顺序早于本文件）。
// cruiseOn/inNav/dialStyle/needFlush/log 宏来自 DeviceContext.h + Log.h（同样早于本文件）。
static inline void voiceApplyBusiness(int id)
{
    switch (id) {
        case VP_ID_CRUISE_ON:  cruiseStart(); break;   // 与 BLE #z,1 同一入口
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
    // PLAN-077 实施遗漏补救：原工程在 sr_engine_init 之前先做 I2S/ES7210 初始化 + 3s RMS 自检。
    // 不做这一步时 feed_task 的 audio_hw_read() 永远返回 INVALID_STATE，语音链路等于没有麦克风。
    const int channels = (int)strlen(CONFIG_VP_AFE_INPUT_FORMAT);
    LOGI("voice UI: audio_hw_init channels=%d", channels);
    esp_err_t ae = audio_hw_init(channels);
    if (ae != ESP_OK) {
        LOGE("audio_hw_init failed: %d", (int)ae);
        return;
    }
    audio_hw_selftest(3000);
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
    while (xQueueReceive(s_voiceCmdQ, &id, 0) == pdTRUE) {
        voiceCmd.resultId = id;
        voiceCmd.shownAt  = millis();
        s_vp_ui_deq++;                    // T-124
        needFlush = true;                 // 让静止页面也推一帧，把胶囊画出来
        voiceApplyBusiness(id);           // T-127: core0 驱动真实业务（仅 8/9/10）
    }
    if (voiceCmd.resultId >= 0 && (uint32_t)(millis() - voiceCmd.shownAt) >= VOICE_UI_CAPSULE_MS) {
        voiceCmd.resultId = -1;
        needFlush = true;                 // 3 秒到期清显后也要推一帧擦掉
    }
}

// 24-bit 0xRRGGBB → RGB565（语音词表颜色是 24 位，主工程铁律用 565）
static inline uint16_t voiceWordColor565(uint32_t rgb)
{
    return RGB565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

// loop 绘制段（drawSysMenu 之后、flush 之前）：画顶部结果胶囊。
inline void drawVoiceCapsule()
{
    if (voiceCmd.resultId < 0 || voiceCmd.resultId >= VP_WORD_COUNT) return;
    const vp_word_t *w = &g_vp_words[voiceCmd.resultId];
    if (w == nullptr || w->display == nullptr) return;

    const int pillW = 200, pillH = 40;
    const int x = (LCD_WIDTH - pillW) / 2;
    const int y = 44;                       // 顶部、避开 drawStatus 状态栏（角上蓝牙/电量）
    const uint16_t fill = 0x0000;           // 黑底
    const uint16_t edge = voiceWordColor565(w->color);
    s_vp_draw_calls++;                      // T-124: 真正落笔画了一次胶囊
    gfx->fillRoundRect(x, y, pillW, pillH, 12, fill);
    gfx->drawRoundRect(x, y, pillW, pillH, 12, edge);
    cnTextCentered(cn24, w->display, LCD_WIDTH / 2, y + pillH / 2 + 6, edge, 0.72f);
}
