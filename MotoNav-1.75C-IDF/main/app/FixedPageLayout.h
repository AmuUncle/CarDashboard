#pragma once

// Screen positions: music(-1,0), navigation(0,0), weather(1,0),
// rain(1,-1), alerts(1,1), G meter(0,1). sign is the corrected finger movement.
namespace FixedPageLayout {
struct Target { int page; int detail; bool allowed; };
inline Target move(int page, int detail, bool horizontal, int sign) {
  Target none{page, detail, false};
  if (sign != -1 && sign != 1) return none;
  if (horizontal) {
    if (page == 2 && sign < 0) return {0, 0, true};
    if (page == 0) return sign < 0 ? Target{1, 0, true} : Target{2, 0, true};
    if (page == 1 && detail == 0 && sign > 0) return {0, 0, true};
    return none;
  }
  // 主页 / G 仪表 / 字体展示 / 绘制测试1 / 绘制测试2 / 拟真时钟 构成竖向循环：
  // sign<0（下滑）方向 0 → 3 → 4 → 5 → 6 → 7 → 0；sign>0 反向闭合。
  // （PLAN-018 T-016 扩展，原为 0→3→4→5→6→0 五页环）
  if (page == 0) return sign < 0 ? Target{3, 0, true} : Target{7, 0, true};
  if (page == 3) return sign < 0 ? Target{4, 0, true} : Target{0, 0, true};
  if (page == 4) return sign < 0 ? Target{5, 0, true} : Target{3, 0, true};
  if (page == 5) return sign < 0 ? Target{6, 0, true} : Target{4, 0, true};
  if (page == 6) return sign < 0 ? Target{7, 0, true} : Target{5, 0, true};
  if (page == 7) return sign < 0 ? Target{0, 0, true} : Target{6, 0, true};
  if (page != 1) return none;
  if (detail == 0) return {1, sign > 0 ? 1 : 2, true};
  if (detail == 1 && sign < 0) return {1, 0, true};
  if (detail == 2 && sign > 0) return {1, 0, true};
  return none;
}
inline int weatherRow(int detail) { return detail == 1 ? 0 : detail == 2 ? 2 : 1; }

// 页面提示点的共享实现：底部三个横向点表示左右页（音乐/首页/天气），
// 右侧六个纵向点表示上下页（主页/G 仪表/字体/绘制测试1/绘制测试2/拟真时钟）。
// 竖向页(3/4/5/6/7)只有上下切换，因此不画底部横向点。
// 依赖包含方先提供 aaDisc / C_WHITE / CX（首页与本地 G 仪表页、回归测试均满足）。
constexpr int DOT_DIM = 0x4208;
inline void drawPageDots(int page, int detail, bool inNav) {
  if (page == 0 && inNav) return;
  if (page != 3 && page != 4 && page != 5 && page != 6 && page != 7) {
    const int pageOrder[] = {2, 0, 1};
    for (int i = 0; i < 3; i++) {
      aaDisc(CX + (i - 1) * 20, 444, 4, page == pageOrder[i] ? C_WHITE : DOT_DIM);
    }
  }
  if (page == 0 || page == 3 || page == 4 || page == 5 || page == 6 || page == 7) {
    const int sel = page == 0 ? 0 : page == 3 ? 1 : page == 4 ? 2
                  : page == 5 ? 3 : page == 6 ? 4 : 5;
    for (int i = 0; i < 6; i++) aaDisc(438, CX + (i - 2.5f) * 10, 3, i == sel ? C_WHITE : DOT_DIM);
  }
  if (page == 1) for (int i = 0; i < 3; i++) {
    aaDisc(438, CX + (i - 1) * 18, 3, i == weatherRow(detail) ? C_WHITE : DOT_DIM);
  }
}
}
