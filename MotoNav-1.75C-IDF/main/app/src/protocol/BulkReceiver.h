#pragma once
// 地图和路线大块数据分包接收。由 MotoNav.ino 按依赖顺序包含，仅编译一次。
// 'M' 类型 编号 总片数(2) 片序号(2) 总字节(4) 偏移(4) + 数据
void handleBulk(const uint8_t *d, int n) {
  if (n < 15) return;
  int type = d[1], id = d[2];
  int parts = d[3] | (d[4] << 8), seq = d[5] | (d[6] << 8);
  uint32_t total = (uint32_t)rd32(d + 7), off = (uint32_t)rd32(d + 11);
  // PLAN-048 / T-068：type=5 = 用户上传巡航背景（bulks[5]）；type=0 留给 iOS 时钟命令队列，不用。
  if (type < 1 || type > 5) return;
  const uint32_t maxBytes = type == 1 ? MAP_MAX : type == 2 ? ROUTE_MAX :
                            type == 3 ? RASTER_MAX_BYTES :
                            type == 4 ? GHOST_MAX : UserBackground::IMG_BYTES;
  if (total == 0 || total > maxBytes || parts == 0 || parts > 4096 || seq >= parts) return;
  if (!mapResourcesReady) {
    if (!mapInit()) {
      pendingAck = "N," + String(type) + "," + String(id);
      return;
    }
  }
  Bulk &b = bulks[type];
  if (type == 5 && !b.buf) {   // 用户背景接收缓冲未就绪（PSRAM 不足）：明确报错，别让 iOS 静默重试
    pendingBgAck = "BGERR,alloc";
    pendingAck = "N,5," + String(id);
    return;
  }
  if (!b.buf || total == 0 || total > b.cap || parts == 0 || parts > 4096 || seq >= parts) return;
  if (id != b.id || total != b.total || parts != b.parts) {     // 新的一份：从头开始收
    if(type==3)cancelPendingRaster();
    b.id = id; b.total = total; b.parts = parts; b.got = 0; b.done = false;
    memset(b.mask, 0, sizeof(b.mask));
  }
  if (b.done) { pendingAck = "K," + String(type) + "," + String(id); return; }   // 重复的：再确认一次
  if(type==3 && pendingRasterWork.active)return; // A duplicate tail must not acknowledge unfinished work.
  uint32_t len = n - 15;
  if (off >= total) return;
  if (off + len > total) len = total - off;
  if (!(b.mask[seq >> 3] & (1 << (seq & 7)))) {
    memcpy(b.buf + off, d + 15, len);
    b.mask[seq >> 3] |= (1 << (seq & 7));
    b.got++;
  }
  if (b.got >= b.parts) {
    b.done = true;
    if (type == 1) {
      if (!validateMapPayload(b.buf, total)) {
        b.done = false; b.got = 0; memset(b.mask, 0, sizeof(b.mask));
        pendingAck = "N," + String(type) + "," + String(id);
        return;
      }
      uint8_t *t = mapShow; mapShow = b.buf; b.buf = t;   // 交换：新图显示，旧缓冲留着收下一块
      parseMap(mapShow, total);
      resourceMarkStage(RESOURCE_STAGE_MAP, "map-loaded");
    } else if (type == 2) {
      if (!validateRoutePayload(b.buf, total)) {
        b.done = false; b.got = 0; memset(b.mask, 0, sizeof(b.mask));
        pendingAck = "N," + String(type) + "," + String(id);
        return;
      }
      parseRoute(b.buf, total);
    } else if (type == 4) {
      if (!validateGhostPayload(b.buf, total)) {
        b.done = false; b.got = 0; memset(b.mask, 0, sizeof(b.mask));
        pendingAck = "N," + String(type) + "," + String(id);
        return;
      }
      parseGhost(b.buf, total);                        // v4.4 原路线
    } else if (type == 5) {
      // PLAN-048：完整收到用户背景 → 提交到 userbg 分区；成功自动切第 2 套并回 BG,2,3。
      const char *err = nullptr;
      if (!UserBackground::commit(b.buf, total, &err)) {
        b.done = false; b.got = 0; memset(b.mask, 0, sizeof(b.mask));
        pendingBgAck = String("BGERR,") + String(err ? err : "write");
        pendingAck = "K," + String(type) + "," + String(id);   // 让 iOS bulk 队列正常结束；失败由 BGERR 告知
        return;
      }
      cruiseBgStyle = 2;
      {
        Preferences pr;
        if (pr.begin("motonav", false)) { pr.putInt("cruisebg", 2); pr.end(); }
      }
      pendingBgAck = "BG,2," + String(CruiseBgSets::COUNT);
    } else {
      b.done=false;
      if (!queueRasterWork(b.buf,total,id)) {
        // 没有成功解码就不回“已确认”，并允许相同编号完整重发。
        b.done=false; b.got=0; memset(b.mask,0,sizeof(b.mask));
        pendingAck = "N," + String(type) + "," + String(id);
        return;
      }
      if(pendingRasterWork.active)return;
      b.done=true;
    }
    pendingAck = "K," + String(type) + "," + String(id);
    navDirty = true;
  }
}
