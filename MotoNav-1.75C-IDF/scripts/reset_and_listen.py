import serial, time

p = serial.Serial('COM3', 115200, timeout=0.2, write_timeout=1)
print('opened', flush=True)

# esptool USBJTAGSerialReset 精确时序
def usbjtag_reset():
    p.setRTS(False); p.setDTR(False); time.sleep(0.1)
    p.setDTR(True);  p.setRTS(False); time.sleep(0.1)
    p.setRTS(True);  p.setDTR(False); p.setRTS(True); time.sleep(0.1)
    p.setDTR(False); p.setRTS(False); time.sleep(0.1)

print('--- USB-JTAG reset ---', flush=True)
usbjtag_reset()
buf = b''; t = time.time()
while time.time() - t < 8:
    d = p.read(4096)
    if d:
        buf += d
print('after usbjtag reset: %d bytes' % len(buf), flush=True)
print(repr(buf[:1000]), flush=True)

print('--- HardReset (EN toggle) ---', flush=True)
p.setRTS(True); time.sleep(0.3); p.setRTS(False)
buf2 = b''; t = time.time()
while time.time() - t < 8:
    d = p.read(4096)
    if d:
        buf2 += d
print('after hard reset: %d bytes' % len(buf2), flush=True)
print(repr(buf2[:1000]), flush=True)

p.close()
