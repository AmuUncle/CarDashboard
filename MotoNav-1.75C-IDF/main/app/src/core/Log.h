#pragma once
// 全局日志模块：error/warn/info/debug 四级，默认只显示 warn 及以上。
// 由 MotoNav.ino 早期包含（在所有用 LOGx 的头之前），仅编译一次。
// 级别经串口 $LOG,n 修改并存 NVS（loglevel 键），重启有效。
#include <stdarg.h>
#include <stdio.h>

enum LogLv : uint8_t { LOG_ERROR = 0, LOG_WARN = 1, LOG_INFO = 2, LOG_DEBUG = 3 };
uint8_t logLevel = LOG_WARN;                       // 默认 warn 及以上可见

void logPrintf(uint8_t lv, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void logPrintf(uint8_t lv, const char *tag, const char *fmt, ...) {
  if (lv > logLevel) return;
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.printf("[%s][%lu] %s\n", tag, (unsigned long)millis(), buf);
}

#define LOGE(...) logPrintf(LOG_ERROR, "E", __VA_ARGS__)
#define LOGW(...) logPrintf(LOG_WARN,  "W", __VA_ARGS__)
#define LOGI(...) logPrintf(LOG_INFO,  "I", __VA_ARGS__)
#define LOGD(...) logPrintf(LOG_DEBUG, "D", __VA_ARGS__)

// NVS 读写（setup 的 Preferences 块与 $LOG 命令共用；本项目 Preferences 只有
// putInt/getInt 系列，故用 int 存储；越界回落默认）
inline void logLevelSave(uint8_t lv) {
  if (lv > LOG_DEBUG) lv = LOG_WARN;
  Preferences pr;
  if (pr.begin("motonav", false)) { pr.putInt("loglevel", (int)lv); pr.end(); }
}
inline void logLevelLoad(Preferences &pr) {
  int lv = pr.getInt("loglevel", LOG_WARN);
  logLevel = (lv >= LOG_ERROR && lv <= LOG_DEBUG) ? (uint8_t)lv : LOG_WARN;
}
