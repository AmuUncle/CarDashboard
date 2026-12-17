#pragma once

// Screen positions: music(-1,0), navigation(0,0), weather(1,0),
// rain(1,-1), alerts(1,1), G meter(0,1). sign is the corrected finger movement.
//
// G_INSTRUMENT_PAGE_ENABLED: 主页上滑的 G 值仪表页总开关（默认屏蔽）。
//   0 = 主页上下滑不再进入 G 页，也不画右侧纵向引导点；页面代码全部保留。
//   1 = 恢复 G 页入口与引导点，行为与此前完全一致。
// 注意：本开关只摘掉页面入口/提示。G 仪表的 IMU 采样、BLE G 记录协议（#GS/#GC/#GQ）
// 与 App 端「G 仪表与记录」功能不受影响，仍可正常录制；如需连后台采样一起关闭，
// 另行处理 gInstrumentTick / 能力广播 CAP,IMU|GLOG|GMOT。
#ifndef G_INSTRUMENT_PAGE_ENABLED
#define G_INSTRUMENT_PAGE_ENABLED 0
#endif
namespace FixedPageLayout {
struct Target { int page; int detail; bool allowed; };
inline Target move(int page, int detail, bool horizontal, int sign) {
  Target none{page, detail, false};
  if (sign != -1 && sign != 1) return none;
  if (horizontal) {
#if MUSIC_CONTROL_ENABLED
    if (page == 2 && sign < 0) return {0, 0, true};
    if (page == 0) return sign < 0 ? Target{1, 0, true} : Target{2, 0, true};
#else
    // 音乐页屏蔽：主页右滑(sign>0)不再进入音乐页，天气方向(sign<0)保留。
    if (page == 0 && sign < 0) return {1, 0, true};
#endif
    if (page == 1 && detail == 0 && sign > 0) return {0, 0, true};
    // 子应用：右滑(sign>0)退出回应用中心。应用中心 page4 的返回已改为下滑（见垂直分支）。
    // page5 资源监控 / page6 行车电脑 / page7 驾驶动态 / page8 答案之书 / page9 万年历，统一右滑回应用中心（导航铁律）。
    if ((page == 5 || page == 6 || page == 7 || page == 8 || page == 9) && sign > 0) return {4, 0, true};
    return none;
  }
#if G_INSTRUMENT_PAGE_ENABLED
  // 主页与 G 仪表构成双向切换；上下两个方向都在这两页之间切换。
  // G 页与应用中心共用主页垂直手势：G 页开启时优先，应用中心不占入口。
  if (page == 0) return {3, 0, true};
  if (page == 3) return {0, 0, true};
#else
  // G 页屏蔽：主页上滑(sign<0)进应用中心。
  if (page == 0 && sign < 0) return {4, 0, true};
#endif
  // 应用中心下滑(sign>0)回主页（用户定稿：只留下滑，右滑出口已移除；与 G 页开关无关）。
  if (page == 4 && sign > 0) return {0, 0, true};
  // 其余页面（天气页 detail 上下切换）不受影响。
  if (page != 1) return none;
  if (detail == 0) return {1, sign > 0 ? 1 : 2, true};
  if (detail == 1 && sign < 0) return {1, 0, true};
  if (detail == 2 && sign > 0) return {1, 0, true};
  return none;
}
inline int weatherRow(int detail) { return detail == 1 ? 0 : detail == 2 ? 2 : 1; }

// 页面提示点的共享实现：底部三个横向点表示左右页（音乐/首页/天气），
// 右侧两个纵向点表示上下页（主页/G 仪表）。
// G 仪表只有上下切换，因此不画底部横向点。
// 依赖包含方先提供 aaDisc / C_WHITE / CX（首页与本地 G 仪表页、回归测试均满足）。
constexpr int DOT_DIM = 0x4208;
inline void drawPageDots(int page, int detail, bool inNav) {
  if (page == 0 && inNav) return;
  if (page != 3) {
#if MUSIC_CONTROL_ENABLED
    const int pageOrder[] = {2, 0, 1};
    for (int i = 0; i < 3; i++) {
      aaDisc(CX + (i - 1) * 20, 444, 4, page == pageOrder[i] ? C_WHITE : DOT_DIM);
    }
#else
    // 音乐页屏蔽：底部只留主页/天气两个引导点，居中显示。
    const int pageOrder[] = {0, 1};
    for (int i = 0; i < 2; i++) {
      aaDisc(CX + (i * 2 - 1) * 10, 444, 4, page == pageOrder[i] ? C_WHITE : DOT_DIM);
    }
#endif
  }
#if G_INSTRUMENT_PAGE_ENABLED
  if (page == 0 || page == 3) {
    const int sel = page == 0 ? 0 : 1;
    for (int i = 0; i < 2; i++) aaDisc(438, CX + (i * 2 - 1) * 5, 3, i == sel ? C_WHITE : DOT_DIM);
  }
#endif
  if (page == 1) for (int i = 0; i < 3; i++) {
    aaDisc(438, CX + (i - 1) * 18, 3, i == weatherRow(detail) ? C_WHITE : DOT_DIM);
  }
}
}
