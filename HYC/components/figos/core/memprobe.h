// PLAN-020 临时内存归属打点（零侵入：只打印全局水位，不改任何分配逻辑）。
// 验收后全网搜索 MEMPROBE：删除本文件的所有引用行 + 本文件 + os.c 里的 memprobe() 定义。
#pragma once
#if !defined(HOST)
void memprobe(const char *tag);              // 实现在 sys/os.c，HYC 里 printf 可见
#define MEMPROBE(tag) memprobe(tag)
#else
#define MEMPROBE(tag) ((void)0)
#endif
