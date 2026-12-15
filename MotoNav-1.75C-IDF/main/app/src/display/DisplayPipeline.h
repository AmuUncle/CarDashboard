#pragma once
// 双缓冲、旋转和 QSPI 推屏。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
// ---- v2.2 双缓冲：核心 0 上的刷屏任务 ----
uint16_t *fbBuf[2] = {nullptr, nullptr};
int fbCur = 0;                    // 画布当前用的是哪一块
// 滑动换页期间锁定画布在 fbBuf[0]：此时 fbBuf[1] 被借去存旧画面，
// 不能再让 flushAsync 把画布换过去（见 PageNavigation::slidePrepare）。
bool slideFbFixed = false;
uint16_t *slideOut = nullptr;       // 滑动合成缓冲归显示管线所有；页面仅借用指针
// 滑动合成的独立输出块。非空时推屏读它，画布保持不动。
uint16_t *flushSrcOverride = nullptr;
SemaphoreHandle_t flushReq = nullptr, flushDone = nullptr;
uint16_t *volatile flushSrc = nullptr;
volatile uint32_t flushMsAcc = 0, flushCnt = 0;
// End-to-end flushTask time for slide-composition frames (packing + QSPI); read/reset after flushDone.
uint32_t slideFlushTaskUsTotal = 0, slideFlushTaskUsMax = 0, slideFlushTaskCount = 0;
enum DisplayPipelineMode : uint8_t { DISPLAY_UNAVAILABLE, DISPLAY_SYNC_SINGLE, DISPLAY_ASYNC_DOUBLE };
DisplayPipelineMode displayPipelineMode = DISPLAY_UNAVAILABLE;

const char *displayPipelineModeName() {
  switch (displayPipelineMode) {
    case DISPLAY_SYNC_SINGLE: return "sync-single";
    case DISPLAY_ASYNC_DOUBLE: return "async-double";
    default: return "unavailable";
  }
}

uint16_t *displayBeginSlide(size_t bytes) {
  if (!slideOut) {
    slideOut = (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    // slideCompose overwrites every pixel inside the round panel before queueing a frame;
    // the rectangular corners are outside the physical display, so clearing 434 KiB is unnecessary.
    if (!slideOut) resourceLogAllocFailure("display-slide-output", bytes, MALLOC_CAP_SPIRAM);
  }
  flushSrcOverride = slideOut;
  slideFbFixed = true;
  return slideOut;
}

void displayEndSlide() {
  flushSrcOverride = nullptr;
  if (slideOut) { free(slideOut); slideOut = nullptr; }
  if (fbBuf[1]) flushSrc = fbBuf[fbCur];
  slideFbFixed = false;
}

void displayUnlockCanvas() { slideFbFixed = false; }
uint16_t *displayOutputOverride() { return flushSrcOverride; }
void displayResetSlideMetrics() {
  slideFlushTaskUsTotal = 0;
  slideFlushTaskUsMax = 0;
  slideFlushTaskCount = 0;
}

// ---- v2.6 快速刷屏：自己往屏幕数据线上排队发送，两块缓冲轮流用（一块在传、一块在准备）----
#include "../../QuarterTurnBlit.h"
// T-122：FAST_PIX 4096→2048（每块 8KB→4KB，两块共 16KB→8KB）。
// 根因：BLE 前置后内部 DMA 被 BLE(40KB)+语音(60KB)挤压，initDoubleBuffer 时
// largest=7680 < 8192，两块 8KB fastBuf 分配失败 → panel fallback 同步绘制 → 卡顿拖影。
// 减到 4KB 后 largest=7680 足够；配合 displayFastBufReserve() 前置到内存最充裕处分配双保险。
#define FAST_PIX 2048                     // 每段像素数（4KB × 2 块 = 8KB）
// T-122：shifted / 90°/270° 路径的块必须整行对齐且 ≤ FAST_PIX，否则写爆 fastBuf。
// 原 LCD_WIDTH*8=3728 > 新容量 2048；改 4 行 = 1864 像素（< 2048，仍是整行）。
#define FAST_ROW_BLOCK (LCD_WIDTH * 4)
spi_device_handle_t fastDev = nullptr;
uint8_t *fastBuf[2] = {nullptr, nullptr};

// T-122：提前预留快速刷屏 DMA 缓冲。只做 heap 分配，不依赖 SPI/panel（gfx->begin 之后才可用），
// 故能在 setup 最前面、internal DMA 最充裕（baseline largest=57344）时拿到连续块，
// 之后 BLE/语音/显示大客户无论怎么挤压都动不了已到手的 fastBuf。
// fastFlushInit() 会检测 fastBuf 已就位后跳过重复分配。
bool displayFastBufReserve() {
  if (fastBuf[0] && fastBuf[1]) return true;             // 幂等：已预留
  for (int i = 0; i < 2; i++) {
    fastBuf[i] = (uint8_t *)heap_caps_aligned_alloc(16, FAST_PIX * 2, MALLOC_CAP_DMA);
    if (!fastBuf[i]) {
      resourceLogAllocFailure("display-dma", FAST_PIX * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
      for (int j = 0; j < 2; ++j) { free(fastBuf[j]); fastBuf[j] = nullptr; }
      return false;
    }
  }
  return true;
}

int screenRot = 0;                        // v6.2 圆屏方向：0 / 1 / 2 / 3 = 0° / 90° / 180° / 270°
// Small periodic output offset for OLED image-retention mitigation; touch hit-tests compensate below.
int8_t antiBurnShiftX = 0, antiBurnShiftY = 0;
int screenDeg = 0;                        // v6.4 圆屏方向（度，0~359）
bool rotFree = false;                     // v6.4 不是 90° 的整数倍：推屏时逐像素按角度取样
static inline void antiBurnTouchCompensate(int &x, int &y) {
  if (fastDev && !rotFree && screenRot == 0) {
    x -= antiBurnShiftX;
    y -= antiBurnShiftY;
  }
}
int32_t rotCos = 65536, rotSin = 0;       // v6.4 角度的 cos / sin（×65536）
float rotCosF = 1, rotSinF = 0;
unsigned long rotSaveAt = 0;              // v6.4 角度停下后过一会儿再存进板子
int16_t rotSpan[LCD_HEIGHT];              // v6.4 每一行圆里面的半宽（圆外面的像素直接涂黑）

// v6.4 设定圆屏角度。save = true：稍后存进板子
void setScreenDeg(int d, bool save) {
  d = ((d % 360) + 360) % 360;
  screenDeg = d;
  rotFree = (d % 90) != 0;
  screenRot = rotFree ? 0 : d / 90;
  float a = d * (float)M_PI / 180.0f;
  rotCosF = cosf(a); rotSinF = sinf(a);
  rotCos = (int32_t)lroundf(rotCosF * 65536.0f);
  rotSin = (int32_t)lroundf(rotSinF * 65536.0f);
  if (save) rotSaveAt = millis() + 1500;
}

void initRotSpan() {
  const int c = LCD_WIDTH / 2;
  for (int y = 0; y < LCD_HEIGHT; y++) {
    int dy = y - c;
    int r2 = c * c - dy * dy;
    rotSpan[y] = r2 > 0 ? (int16_t)sqrtf((float)r2) : 0;
  }
}

// v6.4 停下 1.5 秒后把角度存起来（loop 里调用）
void saveRotIfDue() {
  if (!rotSaveAt || (long)(millis() - rotSaveAt) < 0) return;
  rotSaveAt = 0;
  Preferences pr;
  pr.begin("motonav", false);
  pr.putInt("rotd", screenDeg);
  pr.putInt("rot", screenRot);
  pr.end();
}

bool fastFlushInit() {
  spi_device_interface_config_t dc;
  memset(&dc, 0, sizeof(dc));
  dc.command_bits = 8;
  dc.address_bits = 24;
  dc.mode = 0;
  dc.clock_source = SPI_CLK_SRC_DEFAULT;
  dc.clock_speed_hz = qspiMHz * 1000000;
  dc.spics_io_num = -1;                   // 片选自己控制（和屏幕库一样）
  dc.flags = SPI_DEVICE_HALFDUPLEX;
  dc.queue_size = 2;
  if (spi_bus_add_device(SPI2_HOST, &dc, &fastDev) != ESP_OK) { fastDev = nullptr; return false; }
  // T-122：DMA 块已在 setup 最前面由 displayFastBufReserve() 预留（internal 最充裕时）；
  // 这里只兜底（例如未走前置路径时现场分配），正常情况 fastBuf 已就位直接返回。
  if (!displayFastBufReserve()) { spi_bus_remove_device(fastDev); fastDev = nullptr; return false; }
  return true;
}

void fastFlushRelease() {
  for (int i = 0; i < 2; ++i) { free(fastBuf[i]); fastBuf[i] = nullptr; }
  if (fastDev) { spi_bus_remove_device(fastDev); fastDev = nullptr; }
}

// v7.7 RGB565 拆成 0x0GGRRBB 形式（绿、红、蓝之间留空），一次乘法就能三个颜色一起按权重混合
static inline uint32_t rgbSpread(uint16_t c) { return ((uint32_t)c | ((uint32_t)c << 16)) & 0x07E0F81Fu; }

void __attribute__((optimize("O3"))) fastPush(const uint16_t *fb) {
  panel->startWrite();
  panel->writeAddrWindow(0, 0, LCD_WIDTH, LCD_HEIGHT);   // 设置写入区域（整屏）+ 写显存命令
  panel->endWrite();
  spi_device_acquire_bus(fastDev, portMAX_DELAY);
  digitalWrite(LCD_CS, LOW);
  static spi_transaction_ext_t tr[2];
  const uint32_t total = (uint32_t)LCD_WIDTH * LCD_HEIGHT;
  uint32_t sent = 0;
  int bi = 0, inflight = 0;
  bool first = true;
  while (sent < total) {
    uint32_t l = total - sent;
    const bool shifted = !rotFree && screenRot == 0 && (antiBurnShiftX || antiBurnShiftY);
    const uint32_t block=shifted ? FAST_ROW_BLOCK : ((!rotFree && (screenRot==1 || screenRot==3))?FAST_ROW_BLOCK:FAST_PIX);
    if (l > block) l = block;
    if (inflight == 2) {                                  // 两块都在传：等最早那块传完再复用
      spi_transaction_t *r;
      spi_device_get_trans_result(fastDev, &r, portMAX_DELAY);
      inflight--;
    }
    // 拷贝并交换高低字节（屏幕要高字节在前）
    if (rotFree) {
      // v6.4 任意角度：屏幕上的点 (px,py) 取画布上转过去的点；圆外面涂黑
      uint16_t *d16 = (uint16_t *)fastBuf[bi];
      const int W = LCD_WIDTH, C = LCD_WIDTH / 2;
      int py = sent / W, px = sent - py * W;
      int32_t fx = 0, fy = 0;
      int xs = 0, xe = -1;
      bool rowInit = false;
      for (uint32_t i = 0; i < l; i++) {
        if (!rowInit) {
          int hw = rotSpan[py];
          xs = C - hw; xe = C + hw;
          // 以像素中心算（屏幕宽 466 是双数，正中心在 232.5）：dx2、dy2 是离中心距离的 2 倍
          int dx2 = 2 * px - (W - 1), dy2 = 2 * py - (W - 1);
          // 源点 = (dx·cos + dy·sin, −dx·sin + dy·cos) + 中心；+0.5 四舍五入
          fx = ((dx2 * rotCos + dy2 * rotSin) >> 1) + ((W - 1) << 15) + 32768;
          fy = ((-dx2 * rotSin + dy2 * rotCos) >> 1) + ((W - 1) << 15) + 32768;
          rowInit = true;
        }
        uint16_t v = 0;
        if (px >= xs && px <= xe) {
          // v7.7 双线性插值：取周围 4 个点按距离混合（以前只取最近的一个点，斜着转时字的笔画粗细不均、发糊）
          int32_t bx = fx - 32768, by = fy - 32768;          // 去掉“四舍五入”的 0.5，换成小数部分当权重
          int sx = bx >> 16, sy = by >> 16;
          if ((unsigned)sx < (unsigned)(W - 1) && (unsigned)sy < (unsigned)(W - 1)) {
            const uint16_t *r0 = fb + sy * W + sx, *r1 = r0 + W;
            uint32_t ax = (bx >> 11) & 31, ay = (by >> 11) & 31;   // 0~31 的权重
            uint32_t a = rgbSpread(r0[0]), b = rgbSpread(r0[1]), c = rgbSpread(r1[0]), d = rgbSpread(r1[1]);
            uint32_t top = ((a * (32 - ax) + b * ax) >> 5) & 0x07E0F81Fu;
            uint32_t bot = ((c * (32 - ax) + d * ax) >> 5) & 0x07E0F81Fu;
            uint32_t m = ((top * (32 - ay) + bot * ay) >> 5) & 0x07E0F81Fu;
            v = (uint16_t)(m | (m >> 16));
          } else {
            int nx = fx >> 16, ny = fy >> 16;                 // 画布最边上一圈：还按最近的点取
            if ((unsigned)nx < (unsigned)W && (unsigned)ny < (unsigned)W) v = fb[ny * W + nx];
          }
        }
        d16[i] = (uint16_t)((v >> 8) | (v << 8));
        fx += rotCos; fy -= rotSin;
        if (++px == W) { px = 0; py++; rowInit = false; }
      }
    } else if (shifted) {
      // Keep blocks row aligned so the two-pixel offset can be composed directly into DMA buffers.
      uint16_t *dst = (uint16_t *)fastBuf[bi];
      const int w = LCD_WIDTH, dx = antiBurnShiftX, dy = antiBurnShiftY;
      const int dstX = dx > 0 ? dx : 0;
      const int srcX = dx < 0 ? -dx : 0;
      const int copyW = w - abs(dx);
      const int firstY = sent / w;
      const int rows = l / w;
      for (int row = 0; row < rows; ++row) {
        const int outY = firstY + row, srcY = outY - dy;
        uint16_t *out = dst + row * w;
        memset(out, 0, w * sizeof(uint16_t));
        if ((unsigned)srcY >= (unsigned)LCD_HEIGHT || copyW <= 0) continue;
        const uint16_t *in = fb + srcY * w + srcX;
        const uint32_t *in32 = (const uint32_t *)in;
        uint32_t *out32 = (uint32_t *)(out + dstX);
        for (int x = 0; x < copyW / 2; ++x) {
          const uint32_t v = in32[x];
          out32[x] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
        }
      }
    } else if (screenRot == 0) {
      const uint32_t *src = (const uint32_t *)(fb + sent);
      uint32_t *dst = (uint32_t *)fastBuf[bi];
      for (uint32_t i = 0; i < l / 2; i++) {
        uint32_t v = src[i];
        dst[i] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
      }
    } else if((screenRot==1 || screenRot==3) && sent%LCD_WIDTH==0 && l%LCD_WIDTH==0) {
      QuarterTurnBlit::pack((uint16_t*)fastBuf[bi],fb,LCD_WIDTH,sent/LCD_WIDTH,l/LCD_WIDTH,screenRot);
    } else {
      // v6.2 转向：屏幕上第 j 个像素取画布上转过去的那个位置
      uint16_t *d16 = (uint16_t *)fastBuf[bi];
      const uint32_t W = LCD_WIDTH, N = (uint32_t)LCD_WIDTH * LCD_HEIGHT;
      uint32_t py = sent / W, px = sent - py * W;
      for (uint32_t i = 0; i < l; i++) {
        uint32_t idx;
        if (screenRot == 2) idx = N - 1 - (sent + i);
        else if (screenRot == 1) idx = (W - 1 - px) * W + py;
        else idx = px * W + (W - 1 - py);
        uint16_t v = fb[idx];
        d16[i] = (uint16_t)((v >> 8) | (v << 8));
        if (++px == W) { px = 0; py++; }
      }
    }
    spi_transaction_ext_t &t = tr[bi];
    memset(&t, 0, sizeof(t));
    if (first) {
      t.base.flags = SPI_TRANS_MODE_QIO;
      t.base.cmd = 0x32;
      t.base.addr = 0x003C00;
      first = false;
    } else {
      t.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
    }
    t.base.tx_buffer = fastBuf[bi];
    t.base.length = l * 16;
    spi_device_queue_trans(fastDev, (spi_transaction_t *)&t, portMAX_DELAY);
    inflight++;
    bi ^= 1;
    sent += l;
  }
  while (inflight) {
    spi_transaction_t *r;
    spi_device_get_trans_result(fastDev, &r, portMAX_DELAY);
    inflight--;
  }
  digitalWrite(LCD_CS, HIGH);
  spi_device_release_bus(fastDev);
}

// Fast DMA path for a full-width row band. Used by the watch-face carousel to
// avoid rewriting the unchanged header and screen margins on every animation frame.
void __attribute__((optimize("O3"))) fastPushRegion(const uint16_t *fb, int y, int h) {
  if (!fastDev || !fb || y < 0 || h <= 0 || y + h > LCD_HEIGHT) return;
  panel->startWrite();
  panel->writeAddrWindow(0, y, LCD_WIDTH, h);
  panel->endWrite();
  spi_device_acquire_bus(fastDev, portMAX_DELAY);
  digitalWrite(LCD_CS, LOW);
  static spi_transaction_ext_t tr[2];
  const uint16_t *src = fb + (uint32_t)y * LCD_WIDTH;
  const uint32_t total = (uint32_t)LCD_WIDTH * h;
  uint32_t sent = 0;
  int bi = 0, inflight = 0;
  bool first = true;
  while (sent < total) {
    uint32_t l = total - sent;
    if (l > FAST_PIX) l = FAST_PIX;
    if (inflight == 2) {
      spi_transaction_t *r;
      spi_device_get_trans_result(fastDev, &r, portMAX_DELAY);
      inflight--;
    }
    const uint32_t *s32 = (const uint32_t *)(src + sent);
    uint32_t *d32 = (uint32_t *)fastBuf[bi];
    for (uint32_t i = 0; i < l / 2; ++i) {
      const uint32_t v = s32[i];
      d32[i] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
    }
    if (l & 1) {
      const uint16_t v = src[sent + l - 1];
      ((uint16_t *)fastBuf[bi])[l - 1] = (uint16_t)((v >> 8) | (v << 8));
    }
    spi_transaction_ext_t &t = tr[bi];
    memset(&t, 0, sizeof(t));
    if (first) {
      t.base.flags = SPI_TRANS_MODE_QIO;
      t.base.cmd = 0x32;
      t.base.addr = 0x003C00;
      first = false;
    } else {
      t.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
    }
    t.base.tx_buffer = fastBuf[bi];
    t.base.length = l * 16;
    spi_device_queue_trans(fastDev, (spi_transaction_t *)&t, portMAX_DELAY);
    inflight++;
    bi ^= 1;
    sent += l;
  }
  while (inflight) {
    spi_transaction_t *r;
    spi_device_get_trans_result(fastDev, &r, portMAX_DELAY);
    inflight--;
  }
  digitalWrite(LCD_CS, HIGH);
  spi_device_release_bus(fastDev);
}

void flushTask(void *arg) {
  for (;;) {
    xSemaphoreTake(flushReq, portMAX_DELAY);
    const bool slideFrame = slideFbFixed;
    const uint16_t *src = flushSrc;
    uint32_t t0 = millis();
    uint32_t slideT0 = micros();
    if (fastDev) fastPush(src);
    else panel->draw16bitRGBBitmap(0, 0, src, LCD_WIDTH, LCD_HEIGHT);
    flushMsAcc += millis() - t0; flushCnt++;
    if (slideFrame) {
      const uint32_t elapsed = micros() - slideT0;
      slideFlushTaskUsTotal += elapsed;
      if (elapsed > slideFlushTaskUsMax) slideFlushTaskUsMax = elapsed;
      slideFlushTaskCount++;
    }
    xSemaphoreGive(flushDone);
  }
}

// v2.6 等刷屏完成；超过 3 秒还没完成，说明快速刷屏在这块板子上不工作：关掉它并重启
void flushWait() {
  if (xSemaphoreTake(flushDone, pdMS_TO_TICKS(3000)) == pdTRUE) return;
  if (fastFlushOn) saveAndRestart("fastf", 0, true);
  xSemaphoreTake(flushDone, portMAX_DELAY);
}

// 异步刷屏：把刚画好的这一块交给核心 0 推到屏幕，画布换到另一块继续画下一帧
void flushAsync() {
  if(deviceControls.asleep)return;
  if (!fbBuf[1]) { gfx->flush(); return; }
  flushWait();                                    // 等上一帧推完
  const bool slideFrame = slideFbFixed;
  flushSrc = flushSrcOverride ? flushSrcOverride : fbBuf[fbCur];
  xSemaphoreGive(flushReq);
  if (slideFrame) return;                       // 滑动中：画布固定，不换缓冲
  fbCur ^= 1;
  gfx->setFramebuffer(fbBuf[fbCur]);
}

// 同步刷屏（普通画面用，等推完再返回）
void flushSync() {
  if(deviceControls.asleep)return;
  if (!fbBuf[1]) { gfx->flush(); return; }
  flushWait();
  flushSrc = fbBuf[fbCur];
  xSemaphoreGive(flushReq);
  flushWait();                                    // 等这一帧推完
  xSemaphoreGive(flushDone);
}

// Picker motion changes only the central band. Sending that band alone reduces
// visible tearing on panels without a wired TE synchronization signal.
void flushRegionSync(int16_t y, uint16_t h, const uint16_t *pixels) {
  if (deviceControls.asleep || !pixels) return;
  if (fbBuf[1] && flushDone) flushWait();
  if (fastDev) fastPushRegion(pixels, y, h);
  else panel->draw16bitRGBBitmap(0, y, const_cast<uint16_t *>(pixels + (uint32_t)y * LCD_WIDTH), LCD_WIDTH, h);
  if (fbBuf[1] && flushDone) xSemaphoreGive(flushDone);
}

void initDoubleBuffer() {
  fbBuf[0] = gfx->getFramebuffer();
  if (!fbBuf[0]) {
    LOGE("DISPLAY init failed: canvas framebuffer unavailable; drawing disabled");
    return;
  }
  displayPipelineMode = DISPLAY_SYNC_SINGLE;
  fbBuf[1] = (uint16_t *)heap_caps_aligned_alloc(16, LCD_WIDTH * LCD_HEIGHT * 2, MALLOC_CAP_SPIRAM);
  if (!fbBuf[1]) {
    resourceLogAllocFailure("display-backbuffer", (size_t)LCD_WIDTH * LCD_HEIGHT * 2, MALLOC_CAP_SPIRAM);
    LOGW("DISPLAY using synchronous single-buffer mode");
    return;
  }
  memcpy(fbBuf[1], fbBuf[0], LCD_WIDTH * LCD_HEIGHT * 2);
  if (fastFlushOn && !fastFlushInit()) LOGW("DISPLAY fast DMA unavailable; using panel fallback");
  flushReq = xSemaphoreCreateBinary();
  flushDone = xSemaphoreCreateBinary();
  if (!flushReq || !flushDone) {
    LOGE("DISPLAY async init failed: semaphore allocation");
    if (flushReq) { vSemaphoreDelete(flushReq); flushReq = nullptr; }
    if (flushDone) { vSemaphoreDelete(flushDone); flushDone = nullptr; }
    fastFlushRelease();
    free(fbBuf[1]); fbBuf[1] = nullptr;
    LOGW("DISPLAY using synchronous single-buffer mode");
    return;
  }
  xSemaphoreGive(flushDone);
  if (xTaskCreatePinnedToCore(flushTask, "flush", 4096, nullptr, 2, nullptr, 0) != pdPASS) {
    LOGE("DISPLAY async init failed: flush task creation");
    vSemaphoreDelete(flushReq); flushReq = nullptr;
    vSemaphoreDelete(flushDone); flushDone = nullptr;
    fastFlushRelease();
    free(fbBuf[1]); fbBuf[1] = nullptr;
    LOGW("DISPLAY using synchronous single-buffer mode");
    return;
  }
  displayPipelineMode = DISPLAY_ASYNC_DOUBLE;
}
