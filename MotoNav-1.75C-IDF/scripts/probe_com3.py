import serial
import time

p = serial.Serial('COM3', 115200, timeout=0.2)
p.setRTS(False)
p.setDTR(False)
time.sleep(0.1)
p.setDTR(True)
time.sleep(0.1)
p.setRTS(True)
p.setDTR(False)
p.setRTS(True)
time.sleep(0.1)
p.setDTR(False)
p.setRTS(False)
time.sleep(0.5)
sync = b'\x07' * 20
try:
    p.write(sync)
    p.flush()
    time.sleep(0.5)
    d = p.read(1024)
    print('resp bytes', len(d), repr(d[:100]))
except Exception as e:
    print('write error', repr(e))
p.close()
