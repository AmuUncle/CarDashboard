import serial, time, sys
p = serial.Serial('COM3', 115200, timeout=0.3, write_timeout=2)
def st(tag):
    print(tag, 'dtr=', p.dtr, 'rts=', p.rts, 'in=', p.in_waiting, flush=True)
st('open')
# exact esptool USBJTAGSerialReset
p.setRTS(False); p.setDTR(False); time.sleep(0.15); st('idle')
p.setDTR(True); p.setRTS(False); time.sleep(0.15); st('boot0')
p.setRTS(True); p.setDTR(False); p.setRTS(True); time.sleep(0.15); st('reset')
p.setDTR(False); p.setRTS(False); time.sleep(1.2); st('released')
try:
    n = p.write(bytes([7])*20); p.flush(); print('write', n, flush=True)
except Exception as e:
    print('WRITE FAIL', repr(e), flush=True)
time.sleep(0.5)
d = p.read(200)
print('read', len(d), repr(d[:80]), flush=True)
p.close()
