// 极简导航 HUD（PLAN-025 样式 1）：独立的绘制实现，由 navigate.c 的样式变量分发调用。
// 所有数据仍来自 fig_guidance 与 fig_cruise 两块 RAM 快照；本文件不拥有屏幕、应用入口与按键，
// 也不做网络请求、动态分配或阻塞等待。
#pragma once
#include "figos.h"

/// 重置圆环/进度插值状态（打开页面或从 console 切换样式时调用）。
void nav_minimal_reset(void);
/// 每帧推进圆环插值（由 navigate.c 的 MAIN.step 分发）。
void nav_minimal_step(float dt);
/// 静止层：背景、外圈、箭头、动作/路名、车道、横幅、GPS、图标与分隔线。
void nav_minimal_draw(const fig_xf_t *f, float a);
/// 动态层：七段车速、主距离、三栏数值，各带独立脏矩形。
void nav_minimal_draw_moving(const fig_xf_t *f, float a);
/// 动态层脏矩形列表（参考坐标 466×466）。
int nav_minimal_moving_boxes(int b[][4], int max);
