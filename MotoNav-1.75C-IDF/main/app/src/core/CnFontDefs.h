#pragma once
// CnFontDefs.h — 中文点阵字体的纯数据结构（PLAN-013）
// 只放结构定义，不含任何绘制函数/全局变量：独立编译单元 cn_assets.cpp 只需要它，
// 而 CnText.h 的绘制函数依赖 DeviceContext.h 的 gfx（只能在单编译单元 include 链中使用）。
// 字段与 tools/cn_assets.py 生成产物一一对应，勿改（改了要重跑生成脚本）。
#include <stdint.h>

// 单个字形：字符渲染后的裁边位图。字母、汉字、图标统一用这一套 4bit 掩码。
struct CnMask {
  int16_t w, h;          // 位图宽高（已裁掉四周空白）
  int16_t ox, oy, adv;   // ox/oy：笔尖到位图左上的偏移（oy 相对行顶）；adv：步进宽度
  const uint8_t *bits;   // 掩码：每行 (w+1)/2 字节，左像素在高 4bit，值 0..15 = 抗锯齿强度
  const uint8_t *ext;    // 每行 2 字节：首/末非空列下标（绘制跳过空白段）；首>末 表示整行空
};

// 一个字体资源：字号/行高/基线 + 升序码点表 + 字模数组（cn_assets.cpp 里定义）
struct CnFont {
  int16_t size, line, ascent;  // 字号px、行高px、行顶到基线的距离px
  uint16_t count;              // 字模个数
  const uint32_t *codes;       // 码点表，升序 —— 二分查找的前提
  const CnMask *glyphs;        // 与 codes 一一对应的字模
};
