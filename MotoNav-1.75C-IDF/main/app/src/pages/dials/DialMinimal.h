#pragma once                                                                                                        // 头文件保护宏：防止本文件在同一编译单元中被 include 两次而引发重定义错误
// 款式 7：极简黑盘（参考用户图1）——黑底，12/3/6/9 白色数字，其余 8 个五分钟位
// 白色短条，白色细长 baton 针 + 橙色长秒针。独立绘制，不依赖 DialPocket 模板。
// 本文件绘制层次（自底向上）：盘面 → 刻度条 → 主数字 → 占位符/速度窗 → 时针 → 分针 → 秒针 → 中心毂
namespace DialMinimal {                                                                                             // 独立命名空间：所有标识符收在内部，不污染全局作用域、不与其他表盘文件冲突

// ============ 调色板常量区 ============
// 全部为 RGB565 格式（16 位色：R5 G6 B5），注释中的 #RRGGBB 是原始 24 位设计色。
// 注意：不能命名为 C_DIM / C_ORANGE / C_YELLOW 等 —— DeviceContext.h 已把它们 #define 成全局宏，重名会编译错。
const uint16_t PAL_DIAL   = 0x0000;   // 盘面 #000000 黑                                                             // 表盘底色：纯黑。AMOLED 屏黑色像素不发光，既省电又对比度最高
const uint16_t PAL_INK    = 0xFFFF;   // 数字/针 #FFFFFF 白                                                          // 主墨色：主数字、刻度条、时分针、中心毂外圈统一用纯白
const uint16_t PAL_ACCENT = 0xFD20;   // 秒针 #FF7A00 橙                                                             // 强调色：秒针杆 + 中心毂内芯。#FF7A00 → R255>>3=31, G122>>2=30, B0>>3=0 → 31<<11|30<<5|0 = 0xFD20
const uint16_t PAL_DIM    = 0x6B4D;   // 单位字 #556 灰                                                              // 次要色：速度窗 "km/h" 单位、时间未校准占位符。#565B6B → 0x6B4D

// ============ 居中文字工具 ============
/**
 * 以 (cx, cy) 为**视觉中心**画一行文字（GFX 自带 6×8 位图字体，整数倍放大，无抗锯齿）。
 * @param txt   要打印的 C 字符串（调用方保证生命周期到 print 结束，字面量或栈缓冲均可）
 * @param cx    文字视觉中心的横坐标（像素）
 * @param cy    文字视觉中心的纵坐标（像素）
 * @param size  字体放大倍数（≥1 整数）：每字符实际占 6*size 宽、8*size 高像素
 * @param c     文字颜色（RGB565）
 * 实现要点：直走 Print::print(const char*) 重载，绝不构造 Arduino String —— 本表盘每帧
 * 要画多个标签，60fps 下每帧一次 String 堆分配会长期造成堆碎片。
 */
inline void label(const char *txt, float cx, float cy, int size, uint16_t c) {                                      // inline：头文件内定义，由编译器决定是否内联；ODR 安全（namespace + inline）
  const int w = (int)strlen(txt) * 6 * size;                                                                        // 计算整行文字宽度 = 字符数 × 单字符宽 6px × 放大倍数，用于反推光标左起点
  gfx->setTextSize(size);                                                                                           // 设置字体放大倍数（必须是整数，GFX 内部位图字体不支持浮点缩放）
  gfx->setTextColor(c);                                                                                             // 只设前景色不设背景色 → 文字底透明，不会遮挡底下已画好的盘面/刻度
  gfx->setCursor((int)cx - w / 2, (int)(cy - 4.f * size));                                                          // 光标=视觉中心换算：x 左移半宽实现水平居中；y 上移半高（字高 8px→4*size）实现垂直居中
  gfx->print(txt);                                                                                                  // 逐字符写 framebuffer，无 String 中间对象
}

// ============ 主绘制函数（每帧调用） ============
/**
 * 极简黑盘整帧绘制。架构为**每帧全清重绘**（60fps）：整屏 fillScreen 后从底层到顶层
 * 重画所有元素。严禁"先擦后画"的局部擦除矩形（项目历史黑块 bug 的根源）。
 * @param valid   时间是否已校准（BLE #TIME 同步完成）。false 时屏幕中心画灰色 "--:--" 占位
 * @param hour    当前小时（0~23，取 %12 用于 12 小时制指针角度）
 * @param minute  当前分钟（0~59）
 * @param second  当前秒（0~60，含小数部分，用于秒针平滑扫动而非每秒跳格）
 */
inline void draw(bool valid, int hour, int minute, float second) {                                                  // 参数顺序与 DialPocket/DialRoman 等既有表盘签名保持一致，HomePage switch 无差别调用
  const float R = (float)CX;                                                                                        // 屏幕半径 = 233px（CX=CY=233 为屏幕圆心）；指针长度、内缩量均以 R 为基准
  gfx->fillScreen(PAL_DIAL);                                                                                        // 【第 0 层】整屏填黑 = 全清。AMOLED 上纯黑不发光，这行同时是清屏和画底

  // ---- 【第 1 层】五分钟位刻度条 ----
  for (int i = 0; i < 60; i += 5) {                                                                                 // 分钟格每格 6°，每 5 格取一档 → i=0,5,10...55 共 12 个五分钟位，对应角度 i*6°
    const float deg = i * 6.f;                                                                                      // 该刻度条的角度：约定 0°=12 点方向、顺时针增长（与 DialCommon::point 一致）
    if (deg == 0.f || deg == 90.f || deg == 180.f || deg == 270.f) continue;                                        // 跳过 12/3/6/9 四个方位（i*6=0/90/180/270 为精确浮点值，== 判断安全）——这四格由主数字占据，避免条压字
    float x0, y0, x1, y1;                                                                                           // 刻度条两端点：x0,y0=内端（靠盘心），x1,y1=外端（靠屏幕边缘），由 point() 换算极坐标输出
    DialCommon::point(deg, 206.f, x0, y0);                                                                          // 内端：半径 206px —— 方向 deg 上距屏幕圆心 206 的点（draw 画主盘，绕屏幕圆心是正确的）
    DialCommon::point(deg, 224.f, x1, y1);                                                                          // 外端：半径 224px —— 贴近屏幕边缘但留 9px 余量，防圆屏四周边角裁切
    thickLine(x0, y0, x1, y1, 4.f, PAL_INK);                                                                        // 画宽 4px 的白色短条（VectorDrawing 的矢量粗线，沿线段填充四边形，无抗锯齿）
  }

  // ---- 【第 2 层】四个主数字 ----
  static const char *const MAJ[4] = {"12", "3", "6", "9"};                                                          // 四个主要方位的显示文字；static const 存 Flash 不占栈，且每次调用不会重新构造
  const float majDeg[4] = {0.f, 90.f, 180.f, 270.f};                                                                // 与 MAJ 一一对应的角度：12 点=0°、3 点=90°、6 点=180°、9 点=270°
  for (int k = 0; k < 4; ++k) {                                                                                     // 逐个绘制四个主数字
    float x, y; DialCommon::point(majDeg[k], R - 42.f, x, y);                                                       // 数字中心：该方位半径 233-42=191px（向盘心内缩 42px，给第 1 层刻度条留出重叠空间）；x,y 为输出
    label(MAJ[k], x, y, 3, PAL_INK);                                                                                // 字号 3：每字符 18×24px（"12" 两位共 36px 宽），白色，以 (x,y) 为视觉中心
  }

  // ---- 【第 2.5 层】时间未校准占位符 ----
  if (!valid) label("--:--", CX, CY, 2, PAL_DIM);                                                                   // valid=false 时在屏幕正中画灰色 "--:--"（字号 2 每字符 12×16px）；本盘无分钟数字区，占位放盘心最醒目

  // ---- 【第 2.6 层】速度小窗（App 经 BLE 推送 #v，v7.13 GPS 遥测链路） ----
  if (speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000) {                                                     // 显示条件①：speedKmh 非 -1（-1=App 报告定位无效）；条件②：距今 <5000ms —— 超时语义与 DialSpeed 完全一致（App 3s 心跳兜底）
    char b[6]; snprintf(b, sizeof(b), "%d", speedKmh);                                                              // 速度整数转文本：6 字节栈缓冲（容纳 "999" + '\0' 绰绰有余），不用 String 避免每帧堆分配
    const int numW = (int)strlen(b) * 12, unitW = 24;                                                               // numW=数字宽（字符数×6px×字号2）；unitW="km/h" 宽（4 字符×6px×字号1=24px）
    const float x = CX - (numW + 4 + unitW) * .5f;                                                                  // 组合总宽 = 数字 + 4px 间隔 + 单位；x 为整组左起点，使整组在屏幕水平居中
    label(b, x + numW * .5f, CY + 80.f, 2, PAL_INK);                                                                // 速度数字：字号 2 白色，中心 y = 盘心下方 80px（避开 6 点数字与中心毂）
    label("km/h", x + numW + 4 + unitW * .5f, CY + 84.f, 1, PAL_DIM);                                               // 单位：字号 1 灰色，中心 y 再下移 4px 补偿字号差（2 的半高 8px vs 1 的半高 4px）
  }

  // ---- 【第 3 层】时针（白色 baton 风锥形针，抗锯齿） ----
  DialClassic::hand((hour % 12 + minute / 60.f) * 30.f, 145.f, 10.f, 6.f, PAL_INK);                                 // 参数：角度=(时%12 + 分/60)×30° —— 分数项让时针随分钟连续爬行而非每小时跳格；长 145px（0.62R）；根宽 10px、尖宽 6px 的锥形；白色。hand 内部自带 18px 反向尾杆
  // ---- 【第 3 层】分针 ----
  DialClassic::hand((minute + second / 60.f) * 6.f, 205.f, 8.f, 4.f, PAL_INK);                                      // 参数：角度=(分 + 秒/60)×6° —— 秒数项让分针平滑爬行；长 205px（0.88R）；根宽 8px、尖宽 4px；白色
  // ---- 【第 4 层】橙色秒针（aaNeedle 直线段，带尾杆，压在时分针之上） ----
  float dx, dy; DialCommon::point(second * 6.f, 1.f, dx, dy); dx -= CX; dy -= CY;                                   // 求秒针方向的**单位向量**：先取秒角度上距圆心 1px 的点 (dx,dy)，再减圆心坐标得到纯方向增量
  DialClassic::aaNeedle(CX - dx * 46.f, CY - dy * 46.f,                                                             // 尾端点：反方向伸出 46px —— 针尾配重，视觉上更像真实机械秒针
                        CX + dx * (R * 0.92f), CY + dy * (R * 0.92f), 3.f, PAL_ACCENT);                             // 尖端点：正方向 0.92R≈214px（留 8% 边距防边缘裁切）；线宽 3px；橙色（本款唯一强调色）
  // ---- 【第 5 层】中心毂（压住三根针根部） ----
  aaDisc(CX, CY, 9, PAL_INK);                                                                                       // 外圈：半径 9px 白色抗锯齿实心圆（ProgressRings 的逐像素覆盖率混合圆）
  aaDisc(CX, CY, 4, PAL_ACCENT);                                                                                    // 内芯：半径 4px 橙色圆，与秒针同色形成呼应；双层毂是本款的收尾视觉
}

// ============ 设置页缩略图 ============
/**
 * 在表盘设置页画本款的迷你缩略图（画在列表行的任意位置）。
 * @param cx  缩略图圆心横坐标（设置页传入，**不是**屏幕中心 CX！）
 * @param cy  缩略图圆心纵坐标
 * @param r   缩略图半径（当前版式 MINI_R=16px）
 * 坐标系陷阱：不能用 DialCommon::point —— 它固定绕**屏幕圆心**换算极坐标，而缩略图
 * 圆心是参数 (cx,cy)；误用会导致刻度画到屏幕别处。本函数用局部三角函数以 (cx,cy) 计算。
 */
inline void mini(int cx, int cy, float r) {                                                                         // 签名与 DialClassic::mini 等保持一致，DialSettings::drawMini 按 id 分发调用
  gfx->fillCircle(cx, cy, r, PAL_DIAL);                                                                             // 缩略盘面：以 (cx,cy) 为圆心的黑色实心圆
  gfx->drawCircle(cx, cy, r, 0x4228);                                                                               // 轮廓圈：深灰描边（0x4228），让黑盘在设置页黑底上仍有边界可辨
  for (int k = 0; k < 4; ++k) {              // 四个主刻度点（mini 圆心，非屏幕圆心）
    const float a = (k * 90.f - 90.f) * 3.14159265f / 180.f;                                                        // 弧度角：-90° 偏移使 k=0 对准正上方，k 依次覆盖 0°/90°/180°/270° 方位；度→弧度系数 π/180
    const float ux = cosf(a), uy = sinf(a);                                                                         // 该方位的二维单位方向向量（相对 mini 圆心），后续两端点乘不同半径复用
    gfx->drawLine(cx + ux * r * .62f, cy + uy * r * .62f,                                                           // 刻度线内端：圆心 + 方向 × 0.62r
                  cx + ux * r * .88f, cy + uy * r * .88f, PAL_INK);                                                 // 刻度线外端：圆心 + 方向 × 0.88r；白色短线模拟主盘的数字方位
  }
  gfx->drawLine(cx, cy, cx + r * .30f, cy - r * .38f, PAL_INK);                                                     // 时针示意：从圆心到 (0.30r, -0.38r) —— 指向右上（约 10 点方向），白色
  gfx->drawLine(cx, cy, cx - r * .12f, cy - r * .55f, PAL_INK);                                                     // 分针示意：从圆心到 (-0.12r, -0.55r) —— 指向上方略偏左（近似 12 点），更长更直
  gfx->drawLine(cx, cy, cx + r * .5f, cy + r * .10f, PAL_ACCENT);                                                   // 秒针示意：从圆心到 (0.5r, 0.10r) —— 水平指向右侧，橙色，传递本款颜色签名
  aaDisc(cx, cy, 2, PAL_INK);                                                                                       // 中心点：2px 白色小圆，对应主盘的中心毂
}
}                                                                                                                   // namespace DialMinimal 作用域结束：PAL_*、label、draw、mini 均以 DialMinimal:: 前缀访问
