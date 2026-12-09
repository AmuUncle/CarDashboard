#pragma once
// PLAN-054 / T-076：iOS ANCS（Apple Notification Center Service）客户端。
// 与 AppleMediaClient 同构：同一条已加密的 Peripheral 连接上做 GATT Client，
// 用 NimBLE 原生 ble_gattc_* 发现服务/订阅 CCCD/写 Control Point。不扫描、不建第二条连接。
// 所有 BLE 回调只往队列塞 POD Event；字符串与 UI 操作全部留在主循环 tick/take 里。
#include <algorithm>
#include <host/ble_gatt.h>
#include <host/ble_att.h>
#include <host/ble_uuid.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>

class AppleAncsClient {
public:
  static constexpr size_t LIMIT = 384;       // 单条属性流上限（Title/Subtitle/Message 各 ≤160）
  static constexpr int NOTICE_SLOTS = 8;     // 主循环待取通知环形队列
  static constexpr int PENDING_SLOTS = 8;    // 待请求属性 UID 队列

  // 通知产物（纯 POD，回调里不碰）
  struct Notice {
    uint8_t category = 0;                    // ANCS CategoryID：1=来电 2=未接 4=社交 5=短信 ...
    uint8_t eventId = 0;                     // 0=Added 1=Modified 2=Removed
    uint32_t uid = 0;
    char app[32] = {0};                      // 已映射的中文来源名或 bundle id
    char title[96] = {0};                    // 来电号码 / 通知标题
    char message[160] = {0};                 // 摘要
    uint32_t at = 0;                         // millis
    bool valid() const { return category != 0; }
  };

  bool available = false;                    // 服务发现完成、CCCD 已订阅
  volatile uint32_t generation = 0;          // reset 时自增，丢弃旧回调
  volatile bool enabled = false;

  void begin() {
    events = xQueueCreate(8, sizeof(Event));
    owner() = this;
    BLEDevice::registerGapHandler(gap);       // 槽 1；AMS 占槽 0（setCustomGapHandler）
  }

  // enabled 由调用方给（bleConnected && bleAuthed，不依赖音乐模式）
  void tick(bool on, uint16_t handle, uint32_t session, uint32_t now) {
    enabled = on;
    if (!on || handle == 0xffff) {
      if (connected) { connected = false; reset(now); }
      return;
    }
    if (!connected || conn != handle || linkSession != session) {
      connected = true; conn = handle; linkSession = session; reset(now); retryAt = now + 800;
    }
    Event e;
    while (events && xQueueReceive(events, &e, 0) == pdTRUE) {
      if (e.generation != generation || e.conn != conn) continue;
      if (e.kind == Notify) {
        if (e.handle == serviceChanged && e.size == 4) { reset(now); retryAt = now + 500; continue; }
        if (e.handle == notificationSource && e.size >= 8) { onNotification(e.data, now); continue; }
        if (e.handle == dataSource && e.size >= 4) { onAttributes(e.data, e.size, now); continue; }
        continue;
      }
      if (e.kind == Service) { if (e.tag == 1) { first = e.handle; last = e.other; } }
      else if (e.kind == Characteristic) {
        if (e.tag == 1) notificationSource = e.handle;
        else if (e.tag == 2) controlPoint = e.handle;
        else if (e.tag == 3) dataSource = e.handle;
        else if (e.tag == 4) serviceChanged = e.handle;
      }
      else if (e.kind == Descriptor) {
        if (e.other == notificationSource) nsCCCD = e.handle;
        else if (e.other == dataSource) dsCCCD = e.handle;
        else if (e.other == serviceChanged) changedCCCD = e.handle;
      }
      else if (e.kind == Done) {
        if (!busy) continue;
        busy = false;
        if (e.status && e.status != BLE_HS_EDONE) {
          // Service Changed CCCD 订阅失败合法（iOS 版本差异），继续；其它失败退回重试
          if (step == ChangedSub) step = NSSub;
          else if (step == NSSub) step = DSSub;
          else if (step == DSSub) { step = Ready; available = true; }
          else if (step == Command) step = Ready;   // CP 写失败：丢弃这次请求
          else { reset(now); retryAt = now + 20000; }
          continue;
        }
        advance(now);
      }
    }
    if (dropped) { dropped = false; reset(now); retryAt = now + 20000; }
    if (busy && now - startedAt > 20000) { reset(now); retryAt = now + 20000; }
    if (busy || (int32_t)(now - retryAt) < 0) return;
    start(now);
  }

  // 主循环取走一条通知（FIFO，空返回 false）
  bool take(Notice &out) {
    if (noticeTail == noticeHead) return false;
    out = notices[noticeTail % NOTICE_SLOTS];
    ++noticeTail;
    return true;
  }

  // 连接 epoch 变化时由主循环调用（tick 的 session 参数也会自动 reset）
  void invalidate(uint32_t now) { if (connected) { connected = false; reset(now); } }

private:
  enum Kind : uint8_t { Service, Characteristic, Descriptor, Notify, Done };
  enum Step : uint8_t { Idle, Services, Chars, DescsNS, DescsDS, ChangedSub, NSSub, DSSub, Ready, Command };
  struct Context { AppleAncsClient *self; uint32_t generation; uint16_t conn; };
  struct Event {
    uint32_t generation; uint16_t conn, handle, other, status, size;
    uint8_t kind, tag; bool overflow; uint8_t data[LIMIT];
  };
  struct Pending { uint32_t uid; uint8_t category, eventId; };

  QueueHandle_t events = nullptr;
  volatile bool dropped = false, connected = false; bool busy = false;
  volatile uint16_t conn = 0xffff;
  uint16_t first = 0, last = 0;
  uint16_t notificationSource = 0, controlPoint = 0, dataSource = 0, serviceChanged = 0;
  uint16_t nsCCCD = 0, dsCCCD = 0, changedCCCD = 0;
  uint32_t linkSession = 0, startedAt = 0, retryAt = 0;
  Step step = Idle;

  Pending pending[PENDING_SLOTS]; uint8_t pendHead = 0, pendTail = 0;
  Notice notices[NOTICE_SLOTS]; uint8_t noticeHead = 0, noticeTail = 0;
  uint32_t reqUid = 0; uint8_t reqCategory = 0, reqEventId = 0;

  static AppleAncsClient *&owner() { static AppleAncsClient *p = nullptr; return p; }
  static bool uuid(const ble_uuid_any_t &u, const char *text) {
    ble_uuid_any_t expected; ble_uuid_from_str(&expected, text);
    return ble_uuid_cmp(&u.u, &expected.u) == 0;
  }
  static Event event(Context *c, Kind kind) {
    Event e{}; e.generation = c->generation; e.conn = c->conn; e.kind = kind; return e;
  }
  void push(const Event &e) { if (events && xQueueSend(events, &e, 0) != pdTRUE) dropped = true; }
  static void done(Context *c, int status) {
    AppleAncsClient *self = c->self;
    Event e{}; e.generation = c->generation; e.conn = c->conn; e.kind = Done; e.status = status;
    self->push(e); delete c;
  }

  static int services(uint16_t, const ble_gatt_error *error, const ble_gatt_svc *s, void *arg) {
    Context *c = static_cast<Context *>(arg);
    if (error->status || !s) { done(c, error->status); return 0; }
    Event e = event(c, Service); e.handle = s->start_handle; e.other = s->end_handle;
    if (uuid(s->uuid, "7905F431-B5CE-4E99-A40F-4B1E122D00D0")) e.tag = 1;
    if (e.tag) c->self->push(e);
    return 0;
  }
  static int chars(uint16_t, const ble_gatt_error *error, const ble_gatt_chr *ch, void *arg) {
    Context *c = static_cast<Context *>(arg);
    if (error->status || !ch) { done(c, error->status); return 0; }
    Event e = event(c, Characteristic); e.handle = ch->val_handle; e.other = ch->def_handle;
    if (uuid(ch->uuid, "9FBF120D-6301-42D9-8C58-25E699A21DBD") && (ch->properties & BLE_GATT_CHR_PROP_NOTIFY)) e.tag = 1;
    else if (uuid(ch->uuid, "69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9") && (ch->properties & BLE_GATT_CHR_PROP_WRITE)) e.tag = 2;
    else if (uuid(ch->uuid, "22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB") && (ch->properties & BLE_GATT_CHR_PROP_NOTIFY)) e.tag = 3;
    if (e.tag) c->self->push(e);
    return 0;
  }
  static int descs(uint16_t, const ble_gatt_error *error, uint16_t ch, const ble_gatt_dsc *d, void *arg) {
    Context *c = static_cast<Context *>(arg);
    if (error->status || !d) { done(c, error->status); return 0; }
    if (ble_uuid_u16(&d->uuid.u) == 0x2902) {
      Event e = event(c, Descriptor); e.handle = d->handle; e.other = ch; c->self->push(e);
    }
    return 0;
  }
  static int written(uint16_t, const ble_gatt_error *error, ble_gatt_attr *, void *arg) {
    done(static_cast<Context *>(arg), error->status); return 0;
  }
  static int gap(ble_gap_event *ev, void *) {
    AppleAncsClient *self = owner();
    if (!self || !self->connected || ev->type != BLE_GAP_EVENT_NOTIFY_RX ||
        ev->notify_rx.conn_handle != self->conn) return 0;
    uint16_t h = ev->notify_rx.attr_handle;
    if (h != self->notificationSource && h != self->dataSource && h != self->serviceChanged) return 0;
    // 回调里只做 POD 拷贝，不碰 String / UI
    Event e{}; e.generation = self->generation; e.conn = self->conn; e.handle = h; e.kind = Notify;
    size_t n = OS_MBUF_PKTLEN(ev->notify_rx.om); e.size = std::min<size_t>(n, LIMIT); e.overflow = n > LIMIT;
    os_mbuf_copydata(ev->notify_rx.om, 0, e.size, e.data); self->push(e);
    return 0;
  }

  // NS 事件：8 字节 EventID / EventFlags / CategoryID / CategoryCount / UID(4 LE)
  void onNotification(const uint8_t *d, uint32_t now) {
    uint8_t eventId = d[0], category = d[2];
    uint32_t uid = (uint32_t)d[4] | ((uint32_t)d[5] << 8) | ((uint32_t)d[6] << 16) | ((uint32_t)d[7] << 24);
    if (eventId == 2) { // Removed：来电挂断，直接出一条无需属性的通知
      Notice n{}; n.category = category; n.eventId = eventId; n.uid = uid; n.at = now; emit(n); return;
    }
    if (eventId == 1 && category != 1) return;  // 非来电的 Modified 忽略，避免横幅重复刷
    if (pendHead - pendTail >= PENDING_SLOTS) return;  // 队列满：丢弃，防止无界堆积
    pending[pendHead % PENDING_SLOTS] = Pending{uid, category, eventId}; ++pendHead;
  }

  // DS 属性流：[UID(4 LE)] + ([attrID][len(2 LE)][value])*
  void onAttributes(const uint8_t *d, size_t n, uint32_t now) {
    uint32_t uid = (uint32_t)d[0] | ((uint32_t)d[1] << 8) | ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24);
    if (uid != reqUid) return;                   // 不是当前请求的回应，丢弃
    Notice out{}; out.category = reqCategory; out.eventId = reqEventId; out.uid = uid; out.at = now;
    size_t i = 4;
    while (i + 3 <= n) {
      uint8_t id = d[i++];
      size_t len = (size_t)d[i] | ((size_t)d[i + 1] << 8); i += 2;
      if (i + len > n) break;
      const char *v = reinterpret_cast<const char *>(d + i);
      if (id == 0) copy(out.app, sizeof(out.app), v, len);
      else if (id == 1) copy(out.title, sizeof(out.title), v, len);
      else if (id == 2 && !out.title[0]) copy(out.title, sizeof(out.title), v, len); // 号码兜底
      else if (id == 3) copy(out.message, sizeof(out.message), v, len);
      i += len;
    }
    if (!out.app[0]) copy(out.app, sizeof(out.app), "通知", strlen("通知"));
    mapAppName(out.app, sizeof(out.app));
    emit(out);
    reqUid = 0;
    step = Ready;
  }

  static void copy(char *dst, size_t cap, const char *src, size_t n) {
    if (cap == 0) return;
    size_t k = std::min(n, cap - 1);
    memcpy(dst, src, k); dst[k] = 0;
  }
  static void mapAppName(char *buf, size_t cap) {
    struct Pair { const char *key; const char *name; };
    static const Pair pairs[] = {
      {"tencent.xin", "微信"}, {"WeChat", "微信"}, {"wechat", "微信"},
      {"com.apple.mobilesms", "短信"}, {"mobilesms", "短信"},
      {"mobilephone", "电话"}, {"MobilePhone", "电话"},
      {"QQ", "QQ"}, {"netease", "邮件"}, {"Gmail", "邮件"},
    };
    for (const auto &p : pairs) {
      if (strstr(buf, p.key)) { copy(buf, cap, p.name, strlen(p.name)); return; }
    }
  }
  void emit(const Notice &n) {
    notices[noticeHead % NOTICE_SLOTS] = n;
    ++noticeHead;
    if (noticeHead - noticeTail > NOTICE_SLOTS) noticeTail = noticeHead - NOTICE_SLOTS;
  }

  void reset(uint32_t now) {
    ++generation; if (!generation) ++generation;
    busy = false; step = Idle; available = false;
    first = last = 0;
    notificationSource = controlPoint = dataSource = serviceChanged = 0;
    nsCCCD = dsCCCD = changedCCCD = 0;
    pendHead = pendTail = 0; reqUid = 0;
    retryAt = now;
  }
  void advance(uint32_t now) {
    switch (step) {
      case Services:  step = first ? Chars : Ready; break;
      case Chars:     step = DescsNS; break;
      case DescsNS:   step = DescsDS; break;
      case DescsDS:   step = changedCCCD ? ChangedSub : (nsCCCD ? NSSub : (dsCCCD ? DSSub : Ready)); break;
      case ChangedSub: step = NSSub; break;
      case NSSub:     step = DSSub; break;
      case DSSub:     step = Ready; available = true; break;
      case Command:   step = Ready; break;
      case Ready:
        if (pendHead == pendTail && !reqUid) {
          if (!available) { reset(now); retryAt = now + 20000; }  // ANCS 未发布：20s 后再试
          return;
        }
        break;
      default: break;
    }
    (void)now;
  }
  void start(uint32_t now) {
    if (!connected) return;
    if (step == Idle) { Context *c = mkCtx(); finishOp(ble_gattc_disc_all_svcs(conn, services, c), Services, now, c); return; }
    if (step == Services) {
      if (!first) { step = Ready; retryAt = now + 20000; return; }  // 没开"显示通知"：静默重试
      Context *c = mkCtx(); finishOp(ble_gattc_disc_all_chrs(conn, first, last, chars, c), Chars, now, c); return;
    }
    if (step == Chars) {
      if (!notificationSource || !controlPoint || !dataSource) { step = Ready; available = false; retryAt = now + 20000; return; }
      Context *c = mkCtx(); finishOp(ble_gattc_disc_all_dscs(conn, notificationSource, last, descs, c), DescsNS, now, c); return;
    }
    if (step == DescsNS) { Context *c = mkCtx(); finishOp(ble_gattc_disc_all_dscs(conn, dataSource, last, descs, c), DescsDS, now, c); return; }
    if (step == DescsDS) { subscribeNext(now); return; }
    if (step == ChangedSub) { Context *c = mkCtx(); finishOp(ble_gattc_write_flat(conn, nsCCCD, "\x01\x00", 2, written, c), NSSub, now, c); return; }
    if (step == NSSub) { Context *c = mkCtx(); finishOp(ble_gattc_write_flat(conn, dsCCCD, "\x01\x00", 2, written, c), DSSub, now, c); return; }
    if (step == DSSub) { step = Ready; available = true; return; }
    if (step == Ready) {
      if (!reqUid && pendHead != pendTail) {
        Pending p = pending[pendTail % PENDING_SLOTS]; ++pendTail;
        reqUid = p.uid; reqCategory = p.category; reqEventId = p.eventId;
      }
      if (!reqUid) return;
      uint8_t cmd[15];
      cmd[0] = 0;                                  // CommandIDGetNotificationAttributes
      for (int i = 0; i < 4; ++i) cmd[1 + i] = (reqUid >> (i * 8)) & 0xff;
      // 长度压到单包可容纳（iOS ATT MTU 常见 185）：Title 40 + Subtitle 40 + Message 64
      // 只做摘要展示，足够；避免 DS 分包后 UID 头丢失的解析复杂化。
      cmd[5] = 1; cmd[6] = 40;  cmd[7] = 0;         // Title, max 40
      cmd[8] = 2; cmd[9] = 40;  cmd[10] = 0;        // Subtitle（来电号码兜底）
      cmd[11] = 3; cmd[12] = 64;  cmd[13] = 0;      // Message, max 64
      cmd[14] = 0;                                  // AppIdentifier
      Context *c = mkCtx();
      finishOp(ble_gattc_write_flat(conn, controlPoint, cmd, sizeof(cmd), written, c), Command, now, c);
      return;
    }
  }
  void subscribeNext(uint32_t now) {
    if (changedCCCD) { Context *c = mkCtx(); finishOp(ble_gattc_write_flat(conn, changedCCCD, "\x02\x00", 2, written, c), ChangedSub, now, c); return; }
    if (nsCCCD) { Context *c = mkCtx(); finishOp(ble_gattc_write_flat(conn, nsCCCD, "\x01\x00", 2, written, c), NSSub, now, c); return; }
    if (dsCCCD) { Context *c = mkCtx(); finishOp(ble_gattc_write_flat(conn, dsCCCD, "\x01\x00", 2, written, c), DSSub, now, c); return; }
    step = Ready; available = true;
  }
  Context *mkCtx() { return new Context{this, generation, conn}; }
  void finishOp(int rc, Step next, uint32_t now, Context *c) {
    if (rc) { delete c; busy = false; reset(now); retryAt = now + 20000; return; }
    step = next; busy = true; startedAt = now;
  }
};
