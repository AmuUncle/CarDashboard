#pragma once
#include "../../TouchLockBadge.h"
uint32_t controlFeedbackUntil=0;
// Only the main loop touches panel/state; BLE callbacks continue queueing while asleep.
void controlCancelGestures() {
  dragAbort(); sliding=false; dragging=false;
  touchDown=false;touchHold=0;touchHoldAt=0;touchEat=false;
  cruiseExitConfirm=false;                                // PLAN-070/T-093：来电/唤醒/休眠/触屏锁打断，确认弹层直接消失
  sysMenuOn=false;sysMenuConfirm=0;sysMenuSwallowUntil=0;  // PLAN-076/T-099：系统菜单同样被打断即消失
  musicPressed=-1;musicDirty=true;
  if(pendingEvt.startsWith("T,"))pendingEvt="";
  deviceControls.consumeTouch(millis());
}
void controlWake() {
  deviceControls.wake();controlWakeFrame=true;
  idlePowerOffReset(&idlePowerOffTimer,millis());
  navDirty=true;wxDirty=true;musicDirty=true;
  controlCancelGestures();
  // Keep the panel black until the current page has been composed and flushed.
  if(flushDone)xSemaphoreTake(flushDone,portMAX_DELAY);
  panel->displayOn();panel->setBrightness(0);controlBrightness=0;
  if(flushDone)xSemaphoreGive(flushDone);
}
bool controlTouchGate(bool down,uint32_t now) {
  const int action=deviceControls.touchGate(down,now);
  if(action==2)controlWake();
  if(action)return false;
  if(down)idlePowerOffReset(&idlePowerOffTimer,now);
  return true;
}

void controlBootTick() {
  if(controlFeedbackUntil && int32_t(controlFeedbackUntil-millis())<=0) {controlFeedbackUntil=0;controlWakeFrame=true;}
  // PLAN-070/T-093：巡航页短按 BOOT 改为弹出退出确认框，跳过夜景翻转；其余页面短按仍是夜景切换。
  const bool onCruise = cruiseOn && page == 0 && !deviceControls.asleep && !deviceControls.locked;
  const uint32_t bootNow = millis();
  const int event=deviceControls.bootPoll(digitalRead(0)==LOW,bootNow,/*allowTunnel=*/!onCruise);
  if(event)idlePowerOffReset(&idlePowerOffTimer,bootNow);
  if(event==1 && onCruise){                      // 短按：toggle 确认弹层；再按一次即取消
    cruiseExitConfirm = !cruiseExitConfirm;
    if(cruiseExitConfirm)cruiseExitConfirmAt = bootNow;   // 每次打开重新计时 10s
    controlWakeFrame = true;
  }
  if(event==1 && page==8 && !deviceControls.asleep){      // 答案之书：BOOT 短按翻页（轻触之外的第二触发）
    AnswerBook::activate();
    controlWakeFrame = true;
  }
  if(event==1 && page==9 && !deviceControls.asleep){      // 万年历：BOOT 短按回今天
    Calendar::goToday();
    controlWakeFrame = true;
  }
  if(event==2){controlCancelGestures();controlWakeFrame=true;controlFeedbackUntil=millis()+1000;}  // 长按锁屏，含清弹层
  if(event==3){controlWake();}
}
void controlSleep() {
  dialDogRelease();
  controlCancelGestures();
  if(flushDone)xSemaphoreTake(flushDone,portMAX_DELAY);
  deviceControls.asleep=true;deviceControls.dirty=true;
  panel->setBrightness(0);panel->displayOff();controlBrightness=0;
  if(flushDone)xSemaphoreGive(flushDone);
  needFlush=false;
}

#include "../../AxpPowerKey.h"
AxpPowerKey controlPowerKey;
bool controlPmuWrite(uint8_t reg,uint8_t value) {
  Wire.beginTransmission(PMU_ADDR);Wire.write(reg);Wire.write(value);
  return Wire.endTransmission()==0;
}
void controlPowerKeyBegin() {
  LOGI("PWR short-press %s",controlPowerKey.begin(pmuRead,controlPmuWrite)?"ready":"unavailable");
}
void controlPowerKeyTick() {
  static uint32_t lastPoll=0;
  const uint32_t now=millis();
  if(uint32_t(now-lastPoll)<40)return;
  lastPoll=now;
  const int pwrEvt=controlPowerKey.poll(pmuRead,controlPmuWrite);
  if(pwrEvt==2){                                       // PLAN-076/T-099 长按达 IRQLEVEL(2.5s)：toggle 系统菜单
    if(deviceControls.asleep)controlWake();            // 熄屏态先点亮（controlWake 内部会清菜单，故菜单在其后设置）
    sysMenuOn=!sysMenuOn;
    if(sysMenuOn){
      sysMenuConfirm=0;sysMenuAt=now;
      // PLAN-076/T-099 变更：锁定态弹菜单时自动解锁。touchGate 在 locked 时吞掉全部触摸，
      // 而菜单按钮命中 sysMenuTap 在该门控之后——不解锁则按钮永远点不到。
      // 用户决策：保持解锁，取消/超时菜单均不恢复；需重新锁定仍走 BOOT 长按 1.2s。
      if(deviceControls.locked){deviceControls.locked=false;deviceControls.physicalChange();}
    }
    sysMenuSwallowUntil=now+800;                      // 吞掉松手可能尾随的 ShortPress，避免弹菜单瞬间又熄屏
    controlWakeFrame=true;
    idlePowerOffReset(&idlePowerOffTimer,now);
    LOGI("PWR long-press: system menu %s",sysMenuOn?"on":"off");
    return;
  }
  if(pwrEvt!=1)return;                                 // 无事件
  if(sysMenuOn){sysMenuSwallowUntil=now+400;return;}   // 菜单期间短按忽略（不熄屏/不换页）
  if(now<sysMenuSwallowUntil)return;                   // 长按松手的尾随短按：吞掉
  deviceControls.powerShortPress();
  idlePowerOffReset(&idlePowerOffTimer,now);
  if(deviceControls.asleep)controlSleep();else controlWake();
  LOGI("PWR short-press: screen %s",deviceControls.asleep?"off":"on");
}
void controlApplyTheme() {
  const bool night=deviceControls.night();
  if(nightOn!=night){cancelPendingRaster();nightOn=night;navDirty=true;}
}
void controlFadeTick() {
  if(deviceControls.asleep || controlWakeFrame || millis()-controlFadeAt<100)return;
  int target=deviceControls.targetBrightness();
  // Navigation and cruise are long-running screens; cap bright themes gently while
  // preserving a lower user/tunnel dim setting.
  if((inNav || cruiseOn) && target>160)target=160;
  const int next=DeviceControls::fadeStep(controlBrightness,target);
  if(next==controlBrightness)return;
  if(flushDone)xSemaphoreTake(flushDone,portMAX_DELAY);
  panel->setBrightness(next);controlBrightness=next;controlFadeAt=millis();
  if(flushDone)xSemaphoreGive(flushDone);
}
void controlPowerStatus() {
  pendingPowerStatus=String("PS,")+deviceControls.usbSeconds+","+deviceControls.batterySeconds;
}
bool controlCommand(const String &m) {
  if(m=="#CTL" || m=="#CTL?"){deviceControls.dirty=true;return true;}
  if(m.startsWith("#TM,")) {
    deviceControls.receiveTheme(m.c_str());controlApplyTheme();return true;
  }
  if(m=="#PS" || m=="#PS?"){controlPowerStatus();return true;}
  if(m.startsWith("#PS,")) {
    unsigned usb=0,battery=0;
    if(DeviceControls::parsePower(m.c_str(),usb,battery)) {
      if(usb!=deviceControls.usbSeconds || battery!=deviceControls.batterySeconds) {
        Preferences pr;
        if(pr.begin("motonav",false)) {
          // One packed value avoids a partially saved settings pair.
          if(pr.putUInt("powersave",(usb<<16)|battery)==sizeof(uint32_t)) {
            deviceControls.setPower(usb,battery);
            idlePowerOffReset(&idlePowerOffTimer,millis());
          }
          pr.end();
        }
      }
    }
    controlPowerStatus();return true;
  }
  return false;
}
void controlSessionTick() {
  static uint32_t epoch=0;
  if(epoch!=mediaConnectionEpoch) {
    epoch=mediaConnectionEpoch;deviceControls.themeSession=false;deviceControls.dirty=true;
  }
}
void controlSendStatus() {
  if(!txChar || !bleConnected || !bleAuthed)return;
  if(deviceControls.dirty) {
    char status[24];snprintf(status,sizeof(status),"CTL,%04X,%d,%d,%d,%d",
      deviceControls.revision,deviceControls.tunnel,deviceControls.locked,deviceControls.asleep,deviceControls.pending);
    txChar->setValue((uint8_t*)status,strlen(status));txChar->notify();deviceControls.dirty=false;
  }
  if(pendingPowerStatus.length()) {
    txChar->setValue((uint8_t*)pendingPowerStatus.c_str(),pendingPowerStatus.length());txChar->notify();pendingPowerStatus="";
  }
}

void controlDrawLock() {
  const bool feedback=controlFeedbackUntil && int32_t(controlFeedbackUntil-millis())>0;
  if(!needFlush && !feedback)return;
  // 锁定徽标：锁定时每帧叠画（页面每帧全清重绘会把徽标冲掉，必须跟着重画）；
  // 解锁时只在"锁定→解锁"切换的那一帧擦一次残留，之后什么都不画——
  // 旧的"每帧无条件擦除矩形"会在所有表盘顶部每帧挖出一个 19x22 的黑块。
  static bool badgeOnScreen=false;
  if(deviceControls.locked) {
    TouchLockBadge::draw(CX);
    badgeOnScreen=true;
  } else if(badgeOnScreen) {
    TouchLockBadge::erase(CX);
    badgeOnScreen=false;
  }
  needFlush=true;
  if(feedback) {
    gfx->fillRoundRect(CX-100,46,200,28,6,C_BLACK);
    printCentered(deviceControls.locked?"TOUCH LOCKED":"TOUCH UNLOCKED",CX,52,2,C_YELLOW);
    needFlush=true;
  }
}
