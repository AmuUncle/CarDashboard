#pragma once
#include <stdint.h>

// AXP2101 PWRON 按键中断：0x49 bit3=ShortPress(短按松开)、bit2=LongPress(按住达 IRQLEVEL)。
// PLAN-076/T-099：把 IRQLEVEL(0x27 bit5:4) 配成 2.5s，让长按达 2.5s 产生 LongPress IRQ 弹系统菜单；
// OFFLEVEL(bit3:2,默认 6s 关机) 与 ONLEVEL(bit1:0) 不动——弹菜单后松手远早于 6s，不会 PMIC 断电。
struct AxpPowerKey {
  bool ready=false;
  template<class Read,class Write> bool begin(Read read,Write write) {
    ready=false;
    if(read(0x03)!=0x4a)return false;
    const int enabled=read(0x41),status=read(0x49);
    if(enabled<0||status<0)return false;
    if((status&0x0c)&&!write(0x49,status&0x0c))return false;
    if(!write(0x41,enabled|0x0c))return false;              // 使能 0x49 bit2(Long)+bit3(Short)
    // PLAN-076：读-改-写 0x27，只把 bit5:4(IRQLEVEL) 设为 0b11=2.5s；其它位保留。
    const int level=read(0x27);
    if(level<0)return false;
    if((level&0x30)!=0x30 && !write(0x27,(level&~0x30)|0x30))return false;
    ready=true;return true;
  }
  // 返回 0=无事件 1=短按(ShortPress) 2=长按(LongPress，已达 IRQLEVEL 2.5s)
  template<class Read,class Write> int poll(Read read,Write write) {
    if(!ready)return 0;
    const int status=read(0x49);
    if(status<0||!(status&0x0c))return 0;
    if(!write(0x49,status&0x0c))return 0;                   // 清 bit2+bit3 中断标志
    if(status&0x04)return 2;                                // LongPress 优先（弹菜单关键事件）
    if(status&0x08)return 1;
    return 0;
  }
};
