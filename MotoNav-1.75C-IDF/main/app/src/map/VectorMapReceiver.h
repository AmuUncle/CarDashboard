#pragma once
// 位置预测、地图缓冲初始化及矢量地图解析。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
// v6.7 推算 t 时刻（再加 lead 秒）的位置和朝向：按当前车速和转弯速度沿弧线往前推（最多推 1.5 秒）
void predictPose(unsigned long t, float lead, float &x, float &y, float &h) {
  float tau = fminf((t - posAt) / 1000.0f + lead, 1.5f);
  if (tau < 0) tau = 0;
  float v = posKmh / 3.6f;
  float rate = (t - posAt) > 2500 ? 0 : hdgRate;        // 很久没新定位（停车等）：不再按转弯推
  float hEnd = posHdg + rate * tau;
  float hMid = (posHdg + hEnd) * 0.5f * PI / 180;      // 弧线用中间的朝向近似
  x = posX + sinf(hMid) * v * tau;
  y = posY + cosf(hMid) * v * tau;
  h = hEnd;
}
bool viewInit = false;
unsigned long lastMapDraw = 0;

// 画图用的临时数组（内部内存，速度快）
float *tmpX = nullptr, *tmpY = nullptr;

float *mapAllocWorkspace(size_t bytes, const char *name) {
  float *p = (float *)heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!p) {
    p = (float *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p) LOGW("RESOURCE %s placed in PSRAM fallback bytes=%u", name, (unsigned)bytes);
  }
  if (!p) {
    resourceLogAllocFailure(name, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    resourceLogAllocFailure(name, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }
  return p;
}

void mapReleaseResources() {
  for (int i = 1; i <= 5; ++i) {   // PLAN-048：含 bulks[5] 用户巡航背景接收缓冲
    free(bulks[i].buf); bulks[i].buf = nullptr; bulks[i].cap = 0;
    bulks[i].id = -1; bulks[i].total = 0; bulks[i].parts = 0; bulks[i].got = 0; bulks[i].done = false;
    memset(bulks[i].mask, 0, sizeof(bulks[i].mask));
  }
  free(ghostX); ghostX = nullptr; free(ghostY); ghostY = nullptr; free(gbBox); gbBox = nullptr;
  free(mapShow); mapShow = nullptr; free(featOff); featOff = nullptr; free(featNp); featNp = nullptr;
  free(featCls); featCls = nullptr; free(featBox); featBox = nullptr;
  free(routeX); routeX = nullptr; free(routeY); routeY = nullptr; free(rbBox); rbBox = nullptr;
  free(routeCum); routeCum = nullptr; free(routeCurv); routeCurv = nullptr;
  free(lightX); lightX = nullptr; free(lightY); lightY = nullptr; free(lightU); lightU = nullptr;
  free(tmpX); tmpX = nullptr; free(tmpY); tmpY = nullptr;
  mapResourcesReady = false; mapInitFailed = false; mapValid = false; mapFeatN = 0;
  routeN = 0; routeFrame = -1; lightN = 0; ghostN = 0; ghostFrame = -1;
  routeSegmentCache.clear();
}

bool mapInit() {
  if (mapResourcesReady) return true;
  // T-032: 失败不再永久锁死。上次分配失败后，每 2 秒才允许重试一次，
  // 避免同批地图分片连续触发 21 块分配风暴；失败路径已 mapReleaseResources()
  // 全释放，重试是干净的。只要后续仍有 bulk 包到达（重发或新一帧），
  // 内存回落后即可自愈，不会再永久卡在 MAP MEMORY LOW。
  if (mapInitFailed && (millis() - lastMapInitAttempt) < 2000) return false;
  lastMapInitAttempt = millis();
  mapCircleRows.init(CX,212.0f);
  routeSegmentCache.clear();
  bulks[1].cap = MAP_MAX;   bulks[1].buf = (uint8_t *)ps_malloc(MAP_MAX);
  bulks[2].cap = ROUTE_MAX; bulks[2].buf = (uint8_t *)ps_malloc(ROUTE_MAX);
  bulks[3].cap = RASTER_MAX_BYTES; bulks[3].buf = (uint8_t *)ps_malloc(RASTER_MAX_BYTES);
  bulks[4].cap = GHOST_MAX; bulks[4].buf = (uint8_t *)ps_malloc(GHOST_MAX);          // v4.4
  // PLAN-048：用户背景接收缓冲（434312B），只在上传时用到，与地图资源同批分配/释放。
  bulks[5].cap = UserBackground::IMG_BYTES;
  bulks[5].buf = (uint8_t *)ps_malloc(bulks[5].cap);
  ghostX = (int32_t *)ps_malloc(sizeof(int32_t) * GHOST_PTS);
  ghostY = (int32_t *)ps_malloc(sizeof(int32_t) * GHOST_PTS);
  gbBox  = (int32_t *)ps_malloc(sizeof(int32_t) * 4 * (GHOST_PTS / RB_STEP + 2));
  // PLAN-023：栅格缓冲改为惰性按实际地图尺寸分配（rasterEnsure），开机不再预占 840 KB。
  // 首块地图到达时由 parseRaster/queueRasterWork 分配，512×512 仅需 128 KB。
  for (int t = 1; t <= 5; t++) { bulks[t].id = -1; bulks[t].done = false; }
  mapShow = (uint8_t *)ps_malloc(MAP_MAX);
  featOff = (uint32_t *)ps_malloc(sizeof(uint32_t) * FEAT_MAX);
  featNp  = (uint16_t *)ps_malloc(sizeof(uint16_t) * FEAT_MAX);
  featCls = (uint8_t *)ps_malloc(FEAT_MAX);
  featBox = (int16_t *)ps_malloc(sizeof(int16_t) * 4 * FEAT_MAX);
  routeX = (int32_t *)ps_malloc(sizeof(int32_t) * ROUTE_PTS);
  routeY = (int32_t *)ps_malloc(sizeof(int32_t) * ROUTE_PTS);
  rbBox  = (int32_t *)ps_malloc(sizeof(int32_t) * 4 * (ROUTE_PTS / RB_STEP + 2));
  routeCum = (float *)ps_malloc(sizeof(float) * ROUTE_PTS);                         // v5.0
  routeCurv = (uint8_t *)ps_malloc(ROUTE_PTS);                                        // v6.1
  lightX = (int32_t *)ps_malloc(sizeof(int32_t) * LIGHT_MAX);
  lightY = (int32_t *)ps_malloc(sizeof(int32_t) * LIGHT_MAX);
  lightU = (float *)ps_malloc(sizeof(float) * LIGHT_MAX);
  tmpX = mapAllocWorkspace(sizeof(float) * POLY_PTS, "map-workspace-x");
  tmpY = mapAllocWorkspace(sizeof(float) * POLY_PTS, "map-workspace-y");
  const bool ok = bulks[1].buf && bulks[2].buf && bulks[3].buf && bulks[4].buf &&
      ghostX && ghostY && gbBox && mapShow && featOff && featNp && featCls && featBox &&
      routeX && routeY && rbBox && routeCum && routeCurv && lightX && lightY && lightU && tmpX && tmpY;
  if (!ok) {
    if (!bulks[1].buf) resourceLogAllocFailure("map-bulk", MAP_MAX, MALLOC_CAP_SPIRAM);
    if (!bulks[2].buf) resourceLogAllocFailure("route-bulk", ROUTE_MAX, MALLOC_CAP_SPIRAM);
    if (!bulks[3].buf) resourceLogAllocFailure("raster-bulk", RASTER_MAX_BYTES, MALLOC_CAP_SPIRAM);
    if (!bulks[4].buf) resourceLogAllocFailure("ghost-bulk", GHOST_MAX, MALLOC_CAP_SPIRAM);
    if (!mapShow) resourceLogAllocFailure("map-display", MAP_MAX, MALLOC_CAP_SPIRAM);
    if (!ghostX) resourceLogAllocFailure("ghost-x", sizeof(int32_t) * GHOST_PTS, MALLOC_CAP_SPIRAM);
    if (!ghostY) resourceLogAllocFailure("ghost-y", sizeof(int32_t) * GHOST_PTS, MALLOC_CAP_SPIRAM);
    if (!gbBox) resourceLogAllocFailure("ghost-bounds", sizeof(int32_t) * 4 * (GHOST_PTS / RB_STEP + 2), MALLOC_CAP_SPIRAM);
    if (!featOff) resourceLogAllocFailure("feature-offsets", sizeof(uint32_t) * FEAT_MAX, MALLOC_CAP_SPIRAM);
    if (!featNp) resourceLogAllocFailure("feature-points", sizeof(uint16_t) * FEAT_MAX, MALLOC_CAP_SPIRAM);
    if (!featCls) resourceLogAllocFailure("feature-classes", FEAT_MAX, MALLOC_CAP_SPIRAM);
    if (!featBox) resourceLogAllocFailure("feature-bounds", sizeof(int16_t) * 4 * FEAT_MAX, MALLOC_CAP_SPIRAM);
    if (!routeX || !routeY) resourceLogAllocFailure("route-coordinates", sizeof(int32_t) * ROUTE_PTS, MALLOC_CAP_SPIRAM);
    if (!rbBox) resourceLogAllocFailure("route-bounds", sizeof(int32_t) * 4 * (ROUTE_PTS / RB_STEP + 2), MALLOC_CAP_SPIRAM);
    if (!routeCum) resourceLogAllocFailure("route-distance", sizeof(float) * ROUTE_PTS, MALLOC_CAP_SPIRAM);
    if (!routeCurv) resourceLogAllocFailure("route-curvature", ROUTE_PTS, MALLOC_CAP_SPIRAM);
    if (!lightX || !lightY) resourceLogAllocFailure("light-coordinates", sizeof(int32_t) * LIGHT_MAX, MALLOC_CAP_SPIRAM);
    if (!lightU) resourceLogAllocFailure("light-route-index", sizeof(float) * LIGHT_MAX, MALLOC_CAP_SPIRAM);
    mapReleaseResources();
    mapInitFailed = true;
    return false;
  }
  mapResourcesReady = true;
  mapInitFailed = false;
  return true;
}

// 在提交地图前验证所有点数和字节范围，防止临时绘图数组越界。
bool validateMapPayload(const uint8_t *p, uint32_t len) {
  if (!mapResourcesReady || len < 12) return false;
  const uint16_t n = rdu16(p + 10);
  if (n == 0 || n > FEAT_MAX) return false;
  uint32_t pos = 12;
  for (uint16_t i = 0; i < n; ++i) {
    if (pos + 3 > len) return false;
    const uint16_t np = rdu16(p + pos + 1);
    pos += 3;
    if (np > POLY_PTS || pos + (uint32_t)np * 4 > len) return false;
    pos += (uint32_t)np * 4;
  }
  return true;
}

// 解析刚收齐的地图块，建立索引
void parseMap(const uint8_t *p, uint32_t len) {
  if (!validateMapPayload(p, len)) return;
  mapValid = false;
  if (len < 12) return;
  int frame = rdu16(p);
  int32_t ox = rd32(p + 2), oy = rd32(p + 6);
  int n = rdu16(p + 10);
  uint32_t pos = 12;
  int cnt = 0;
  for (int i = 0; i < n && cnt < FEAT_MAX; i++) {
    if (pos + 3 > len) break;
    uint8_t cls = p[pos];
    uint16_t np = rdu16(p + pos + 1);
    pos += 3;
    if (pos + (uint32_t)np * 4 > len) break;
    int16_t x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
    for (int k = 0; k < np; k++) {
      int16_t x = rd16(p + pos + 4 * k), y = rd16(p + pos + 4 * k + 2);
      if (x < x0) x0 = x;
      if (x > x1) x1 = x;
      if (y < y0) y0 = y;
      if (y > y1) y1 = y;
    }
    featCls[cnt] = cls; featNp[cnt] = np; featOff[cnt] = pos;
    featBox[4 * cnt] = x0; featBox[4 * cnt + 1] = y0; featBox[4 * cnt + 2] = x1; featBox[4 * cnt + 3] = y1;
    cnt++;
    pos += (uint32_t)np * 4;
  }
  mapFeatN = cnt; mapOx = ox; mapOy = oy; mapFrame = frame;
  mapValid = cnt > 0;
  vectorAt = millis();
}
