#pragma once
#include "esp_heap_caps.h"      // heap_caps_get_largest_free_block（分配失败时用于定位缺口）
#include "../../RasterBuildingCarry.h"
#include "../../RasterSmoothing.h"
#if MOTONAV_RASTER_SMOOTHING
uint8_t *rasterTiles=nullptr,*rasterBackTiles=nullptr;
bool rasterTilesValid=false;
static void prepareRasterTiles() {
  if(!rasterBackTiles)rasterBackTiles=(uint8_t *)ps_malloc(RASTER_BUF_BYTES/128);
}
#endif
bool rasterBuildingCarryOn=false; // Explicit App opt-in; old clients keep prior behaviour.
bool rasterCarriesBuildings=false;
uint32_t rasterBuildingCarryEpoch=0;
// 位图地图及罪恶都市轮廓解码。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
// v2.5 解析图片地图：u16 坐标系, i32 左上角 x, i32 左上角 y, u16 宽, u16 高, u16 每像素毫米, 然后是压缩的颜色编号
static inline uint16_t blendF(uint16_t a, uint16_t b, uint32_t t);   // v6.1 后面定义
bool rasHasPal = false;                    // v6.1 卫星图自带调色板
uint16_t rasPal[16];

// 罪恶都市局部边界几何；其它风格仍读取原来的 4 位材质图。
uint16_t *rasterVice = nullptr;
// PLAN-023：两块栅格缓冲按实际地图尺寸分配，这两个变量记录各自的真实容量。
// 交换像素块时必须成对交换（installDecodedRaster），否则容量判断会错位。
size_t rasterAllocatedBytes = 0;   // rasterBuf 容量（0 = 尚未分配）
size_t rasterBackBytes = 0;        // rasterBackBuf 容量

// 按实际地图尺寸准备两块栅格缓冲。容量只增不减：地图缩放导致的尺寸抖动
// 不会反复 free/malloc，稳态后不再重分配。need 来自 header 的 bytes 字段，
// 协议上限仍由 rasterCheck 的 capacity 参数（RASTER_BUF_BYTES）把关。
// 上限场景（1300×1300）行为与旧代码完全一致；常见 512~768 见方省 1 MB 以上。
// withBack=false 时只保证前图缓冲（legacy / VCE 路径直接写 rasterBuf，不占双份）。
// 关键：普通路径只扩容**后备块**，前图继续显示旧图，等解码完成后由 installDecodedRaster
// 交换才换新块——否则尺寸一变就把正在显示的画面丢掉，解码那几百毫秒会花屏。
bool rasterEnsure(size_t need, bool withBack = true) {
  if (need == 0) return false;
  const size_t cap = (need + 511) & ~(size_t)511;      // 512 对齐，留少量余量
  uint8_t *nb = nullptr, *nf = nullptr;                // 本次新分配的块；任何一步失败都回滚
  bool grew = false;

  // 双缓冲必须「两块都拿到」才算成功。旧实现是拿到一块就写进全局变量，第二块失败时
  // 那块 720 KB 会白占着不放（实测 free 从 1.47 MB 掉到 745 KB 且不再回升），
  // 而且下次重试时因为容量已够不会再申请，形成永久的半残状态。
  if (withBack && (!rasterBackBuf || rasterBackBytes < need)) {
    nb = (uint8_t *)ps_malloc(cap);
    if (!nb) {
      LOGE("RASTER alloc back fail need=%u free=%u largest=%u", (unsigned)need,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
      return false;
    }
  }
  const bool needFront = withBack ? (rasterBuf == nullptr)
                                  : (rasterBuf == nullptr || rasterAllocatedBytes < need);
  if (needFront) {
    nf = (uint8_t *)ps_malloc(cap);
    if (!nf) {
      LOGE("RASTER alloc front fail need=%u free=%u largest=%u", (unsigned)need,
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
      if (nb) free(nb);                                // 回滚，绝不留下半残占用
      return false;
    }
  }
  // 全部申请成功后一次性替换，旧图在分配期间始终有效。
  if (nb) { free(rasterBackBuf); rasterBackBuf = nb; rasterBackBytes = cap; grew = true; }
  if (nf) { free(rasterBuf); rasterBuf = nf; rasterAllocatedBytes = cap; grew = true; }
  if (grew) {   // 只在真正扩容时打一次，避免每秒刷屏
    LOGD("RASTER alloc need=%u cap=%u front=%u back=%u free=%u",
         (unsigned)need, (unsigned)cap, (unsigned)rasterAllocatedBytes, (unsigned)rasterBackBytes,
         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  }
  return true;
}

bool rasterViceValid = false;
tinfl_decompressor *viceInflater = nullptr;
uint16_t viceEdgePal[7][257];
uint16_t vicePalKey[4] = {0xffff, 0xffff, 0xffff, 0xffff};
// 覆盖率按像素方形与半平面的相交面积计算。利用镜像对称，只需保存九个角度的表。
int8_t viceNX[64], viceNY[64];
int32_t viceOffsets[2][32];
uint16_t viceCoverage[9][257];
bool rasterViceFine = false;
uint8_t viceBaseShift = 13;
uint8_t rasterViceVersion = 0;
const uint16_t *vicePatchData = nullptr;
uint16_t vicePatchCount = 0;

// 导航清除/断连时释放会话级栅格缓存；固定地图索引缓冲另由 mapReleaseResources 管理。
void rasterReleaseBuffers() {
  free(rasterBuf); rasterBuf = nullptr; rasterAllocatedBytes = 0;
  free(rasterBackBuf); rasterBackBuf = nullptr; rasterBackBytes = 0;
#if MOTONAV_RASTER_SMOOTHING
  free(rasterTiles); rasterTiles = nullptr;
  free(rasterBackTiles); rasterBackTiles = nullptr;
  rasterTilesValid = false;
#endif
  rasterValid = false; rasterBackValid = false; rasterVice = nullptr; rasterViceValid = false;
  vicePatchData = nullptr; vicePatchCount = 0;
  rasterFrame = -1; rasBW = 0; rasX0 = rasY0 = 0; rasW = 0; rasH = 0; rasterAt = 0;
  rasterCarriesBuildings = false; rasterBackHeader = {};
}

void initViceSampling() {
  static bool ready = false;
  if (ready) return;
  for (int i = 0; i < 64; i++) {
    float a = i * (2.0f * PI / 64.0f);
    viceNX[i] = (int8_t)lroundf(cosf(a) * 127);
    viceNY[i] = (int8_t)lroundf(sinf(a) * 127);
  }
  const float offsets[16] = {0.0f, 0.0625f, 0.125f, 0.1875f,
    0.25f, 0.3125f, 0.375f, 0.4375f, 0.5f, 0.5625f,
    0.625f, 0.6875f, 0.8125f, 1.0f, 1.25f, 1.625f};
  for (int i = 0; i < 32; i++) {
    viceOffsets[0][i] = (i < 16 ? i : i - 32) * 4064;
    viceOffsets[1][i] = (int32_t)lroundf(offsets[i & 15] * (i & 16 ? -32512.0f : 32512.0f));
  }
  for (int angle = 0; angle <= 8; angle++) {
    float a = angle * (PI / 32.0f);
    float major = cosf(a), minor = sinf(a);
    for (int i = 0; i <= 256; i++) {
      float distance = (i - 128) * (1.5f / 256.0f);
      float t = distance + (major + minor) * 0.5f;
      float coverage;
      if (t <= 0) coverage = 0;
      else if (t >= major + minor) coverage = 1;
      else if (minor < 0.00001f) coverage = t / major;
      else if (t < minor) coverage = t * t / (2 * major * minor);
      else if (t <= major) coverage = (t - minor * 0.5f) / major;
      else { float tail = major + minor - t; coverage = 1 - tail * tail / (2 * major * minor); }
      viceCoverage[angle][i] = (uint16_t)max(0, min(256, (int)lroundf(coverage * 256.0f)));
    }
  }
  ready = true;
}

static inline uint8_t viceCoverageAngle(float nx, float ny) {
  int angle = (int)lroundf(atan2f(fabsf(ny), fabsf(nx)) * (32.0f / PI));
  if (angle > 8) angle = 16 - angle;
  return (uint8_t)max(0, min(8, angle));
}


void parseViceGeometry(const uint8_t *p, uint32_t len, uint32_t pos, int bw, int bh) {
  rasterViceValid = false;
  vicePatchCount = 0; vicePatchData = nullptr;
  if (pos <= len && len - pos >= 8 && p[pos] == 'V' && p[pos + 1] == 'C' && p[pos + 2] == 'E' &&
      p[pos + 3] >= 1 && p[pos + 3] <= 3) {
    uint8_t version = p[pos + 3];
    uint32_t packed = (uint32_t)rd32(p + pos + 4);
    uint32_t header = version == 3 ? 12 : 8;
    if (len - pos < header) return;
    uint16_t patchCount = version == 3 ? rdu16(p + pos + 8) : 0;
    if (patchCount > 2047 || (version == 3 && rdu16(p + pos + 10) != 0)) return;
    size_t cellsBytes = (size_t)bw * bh * 512;
    size_t needed = cellsBytes + (size_t)patchCount * 8;
    if (packed == len - pos - header && needed <= RASTER_BUF_BYTES * 4 + 2047 * 8) {
      if (!rasterEnsure(needed, false)) { rasterViceValid = false; return; }
      rasterVice = (uint16_t *)rasterBuf;
      if (!viceInflater) viceInflater = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
      if (rasterVice && viceInflater) {
        tinfl_init(viceInflater);
        size_t inBytes = packed, outBytes = needed;
        tinfl_status result = tinfl_decompress(viceInflater, p + pos + header, &inBytes,
            (uint8_t *)rasterVice, (uint8_t *)rasterVice, &outBytes,
            TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        rasterViceValid = result == TINFL_STATUS_DONE && inBytes == packed && outBytes == needed;
        const uint16_t *vertices = (const uint16_t *)(rasterBuf + cellsBytes);
        if (rasterViceValid) {
          for (uint32_t i = 0; i < (uint32_t)patchCount * 4; i++) {
            uint16_t v = vertices[i];
            if ((v & 15) + ((v >> 4) & 15) + ((v >> 8) & 15) + (v >> 12) != 15) {
              rasterViceValid = false; break;
            }
          }
        }
        if (rasterViceValid) {
          rasterViceVersion = version;
          rasterViceFine = version >= 2;
          viceBaseShift = rasterViceFine ? 14 : 13;
          vicePatchCount = patchCount; vicePatchData = patchCount ? vertices : nullptr;
        }
      }
    }
  }
  if (!rasterViceValid) rasterVice = nullptr;
}

void prepareVicePalette(const uint16_t *pal) {
  static bool initialized = false;
  initViceSampling();
  bool changed = !initialized;
  for (int i = 0; i < 4; i++) if (vicePalKey[i] != pal[i]) changed = true;
  if (!changed) return;
  const uint8_t pairA[7] = {0, 0, 0, 0, 1, 1, 2};
  const uint8_t pairB[7] = {0, 1, 2, 3, 2, 3, 3};
  for (int p = 1; p <= 6; p++) for (int a = 0; a <= 256; a++)
    viceEdgePal[p][a] = blendF(pal[pairA[p]], pal[pairB[p]], a);
  memcpy(vicePalKey, pal, sizeof(vicePalKey));
  initialized = true;
}

void parseRasterLegacy(const uint8_t *p, uint32_t len) {
  rasterValid = false;
#if MOTONAV_RASTER_SMOOTHING
  rasterTilesValid=false;
#endif
  rasterViceValid = false;
  if (len < 16) return;
  int frame = rdu16(p);
  int32_t x0 = rd32(p + 2), y0 = rd32(p + 6);
  int w = rdu16(p + 10), h = rdu16(p + 12), mm = rdu16(p + 14);
  bool hasPal = (mm & 0x8000) != 0;
  mm &= 0x7FFF;
  uint16_t palNew[16];
  if (hasPal) {
    if (len < 48) return;
    for (int i = 0; i < 16; i++) palNew[i] = rdu16(p + 16 + 2 * i);
  }
  uint32_t n = (uint32_t)w * h;
  if (w == 0 || h == 0 || n > RASTER_MAX_PX || mm == 0) return;
  int bw = (w + 15) >> 4, bh = (h + 15) >> 4;
  size_t legacyBytes = (size_t)bw * bh * 128;
  if (legacyBytes > RASTER_BUF_BYTES) return;
  uint32_t dataStart = hasPal ? 48 : 16;
  // 先检查普通图的游程长度，找到扩展的位置；不另存一份解压后的普通图。
  uint32_t pos = dataStart, i = 0;
  while (pos < len && i < n) {
    uint8_t b = p[pos++], r = b >> 4;
    uint32_t run = r + 1;
    if (r == 15) { if (pos >= len) return; run = 16 + p[pos++]; }
    if (run > n - i) return;
    i += run;
  }
  if (i != n) return;
  if (!hasPal) parseViceGeometry(p, len, pos, bw, bh);
  if (!rasterViceValid) {
    // 不带扩展的地图、卫星图或扩展解码失败，回到原来的 4 位格式。
    if (!rasterEnsure(legacyBytes, false)) return;
    rasterVice = nullptr;
    memset(rasterBuf, 0, legacyBytes);
    pos = dataStart; i = 0;
    int x = 0, y = 0;
    while (i < n) {
      uint8_t b = p[pos++], c = b & 15, r = b >> 4;
      uint32_t run = r + 1;
      if (r == 15) run = 16 + p[pos++];
      if (c) {
        for (uint32_t k = 0; k < run; k++) {
          uint32_t a = ((uint32_t)((y >> 4) * bw + (x >> 4)) << 8) | ((y & 15) << 4) | (x & 15);
          rasterBuf[a >> 1] |= (a & 1) ? (c << 4) : c;
          if (++x == w) { x = 0; y++; }
        }
      } else {
        x += run;
        while (x >= w) { x -= w; y++; }
      }
      i += run;
    }
  }
  rasBW = bw;
  rasX0 = x0; rasY0 = y0; rasW = w; rasH = h; rasMpp = mm / 1000.0f; rasterFrame = frame;
  rasHasPal = hasPal;
  if (hasPal) memcpy(rasPal, palNew, sizeof(rasPal));
  rasterValid = true;
  rasterAt = millis();
}

static inline RasterHeader currentRasterHeader() {
  RasterHeader old = {};
  old.frame=rasterFrame; old.x0=rasX0; old.y0=rasY0; old.width=rasW; old.height=rasH;
  old.mm=(uint16_t)lroundf(rasMpp*1000); old.blocksWide=rasBW;
  old.palette=rasHasPal;old.buildings=rasterCarriesBuildings;
  old.bytes=(size_t)old.blocksWide*((old.height+15)/16)*128;
  return old;
}
static inline bool canKeepRaster(const RasterHeader &old,const RasterHeader &next) {
  return rasterValid && !rasterViceValid && !rasHasPal && !next.palette &&
      rasterFrame==next.frame && old.mm==next.mm && rasterAllocatedBytes>=old.bytes;   // 旧图实际占用，非固定宏
}
static inline void installDecodedRaster(const uint8_t *p,const RasterHeader &next,const RasterHeader &old,bool keep,bool tilesReady=false) {
#if MOTONAV_RASTER_SMOOTHING
  uint8_t *oldTiles=rasterTiles;rasterTiles=rasterBackTiles;rasterBackTiles=oldTiles;
  rasterTilesValid=tilesReady && !next.palette;
#else
  (void)tilesReady;
#endif
  uint8_t *oldPixels=rasterBuf;
  rasterBuf=rasterBackBuf;
  rasterBackBuf=oldPixels;
  // 容量变量必须跟着像素块一起换，否则下次 rasterEnsure 会用错容量判断而越界。
  size_t oldCapBytes=rasterAllocatedBytes;
  rasterAllocatedBytes=rasterBackBytes;
  rasterBackBytes=oldCapBytes;
  rasterBackHeader=old; rasterBackValid=keep;
  rasterVice=nullptr; rasterViceValid=false; vicePatchData=nullptr; vicePatchCount=0;
  rasBW=next.blocksWide; rasX0=next.x0; rasY0=next.y0; rasW=next.width; rasH=next.height;
  rasMpp=next.mm/1000.0f; rasterFrame=next.frame; rasHasPal=next.palette;
  if (next.palette) for (int i=0;i<16;i++) rasPal[i]=rasterU16(p+16+2*i);
  rasterValid=true; rasterAt=millis();
  rasterCarriesBuildings=next.buildings;
}
// 普通地图先在备用缓冲解码，成功后交换；上一块保留，用来补齐新块的覆盖边缘。
bool parseRaster(const uint8_t *p, uint32_t len) {
  RasterHeader next;
  if (!rasterCheck(p,len,next,RASTER_MAX_PX,RASTER_BUF_BYTES)) return false;
  if (next.dataEnd != len) {
    // 保留既有轮廓扩展的兼容路径；新 App 只发送无扩展的普通底图。
    if (len-next.dataEnd<8 || p[next.dataEnd]!='V' || p[next.dataEnd+1]!='C' || p[next.dataEnd+2]!='E') return false;
    rasterBackValid=false;
    parseRasterLegacy(p,len);
    return rasterValid;
  }
  if (!rasterEnsure(next.bytes)) return false;
  RasterHeader old=currentRasterHeader();
  const bool keep=canKeepRaster(old,next);
  rasterBackValid=false;
  rasterDecode(p,next,rasterBackBuf);
  if(keep && rasterBuildingCarryOn && (themeIdx>=1 && themeIdx<=3)) rasterCarryRoofs(rasterBuf,old,rasterBackBuf,next);
#if MOTONAV_RASTER_SMOOTHING
  bool tilesReady=false;
  if(!next.palette && themeIdx>=1 && themeIdx<=3) {
    prepareRasterTiles();
    if(rasterBackTiles){size_t scan=0;while(!rasterTileScan(rasterBackBuf,next,rasterBackTiles,scan)){}tilesReady=true;}
  }
  installDecodedRaster(p,next,old,keep,tilesReady);
#else
  installDecodedRaster(p,next,old,keep);
#endif
  return true;
}

void setRasterBuildingCarry(bool on) {
  if(on!=rasterBuildingCarryOn)cancelPendingRaster();
  rasterBuildingCarryEpoch=mediaConnectionEpoch;
  rasterBuildingCarryOn=on;
  if(on) return;
  if(rasterValid && !rasHasPal && !rasterViceValid) {
    RasterHeader h={};h.bytes=(size_t)rasBW*((rasH+15)/16)*128;
    if(h.bytes<=rasterAllocatedBytes) rasterClearRoofs(rasterBuf,h);
    rasterCarriesBuildings=false;
  }
  if(rasterBackValid) rasterClearRoofs(rasterBackBuf,rasterBackHeader);
#if MOTONAV_RASTER_SMOOTHING
  // Clearing roofs changes material purity; nearest remains safe until the next map.
  rasterTilesValid=false;
#endif
  navDirty=true;
}
