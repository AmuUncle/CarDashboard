// 导航应用：MotoNav 的逐向指引 HUD 在 figOS 上的实现（PLAN-025；当前为阶段 B 的大箭头页，不画地图）。
// 只读取 BLE 推送过来的两块纯 RAM 快照：fig_guidance（转向动作与全程行程）与 fig_cruise
//（#CN 已携带的共用道路名，以及车速/电子眼数据）。不发起网络请求、不动态分配内存。
// 有实时转向或到达事件时由系统/BLE 打开或关闭本页，因此通常不经启动器进入。
#pragma once
#include "figos.h"

extern const fig_app_t NAVIGATE_APP;  // 导航应用本体（屏幕与绘制逻辑见 navigate.c）

/// 启动器图标位图，由 tools/gen-res-icons.py 从 res/icons/navigate.png 生成。
extern const fig_app_icon_t NAVIGATE_ICON;
