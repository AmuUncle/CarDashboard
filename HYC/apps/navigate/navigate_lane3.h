// 导航 HUD 样式 2「透视车道页」（PLAN-034）：独立的绘制实现，由 navigate.c 的样式变量分发调用。
// 所有数据仍来自 fig_guidance 与 fig_cruise 两块 RAM 快照；本文件不拥有屏幕、应用入口与按键，
// 也不做网络请求、动态分配或阻塞等待。
#pragma once
#include "figos.h"

/// 重置圆环/进度插值状态（打开页面或从 console 切换样式时调用）。
void nav_lane3_reset(void);
/// 每帧按导航包版本推进圆环状态（由 navigate.c 的 MAIN.step 分发）。
void nav_lane3_step(float dt);
/// 静止层：背景、外圈、顶部大转向箭头、中部透视车道带。
void nav_lane3_draw(const fig_xf_t *f, float a);
/// 动态层：顶部距离、左上角 #G 红绿灯角标、右上限速、底部全程进度条。
void nav_lane3_draw_moving(const fig_xf_t *f, float a);
/// 动态层脏矩形列表（参考坐标 466×466）。
int nav_lane3_moving_boxes(int b[][4], int max);
