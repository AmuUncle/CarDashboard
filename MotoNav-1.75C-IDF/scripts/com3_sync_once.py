import serial
import time

p = serial.Serial('COM3', 115200, timeout=0.3, write_timeout=3)


def st(t):
    print(t, 'dtr', p.dtr, 'rts', p.rts, 'in', p.in_waiting, flush=True)


st('open')
try:
    print('w0', p.write(b'Z'), flush=True)
except Exception as e:
    print('w0 FAIL', e, flush=True)
p.setRTS(False)
p.setDTR(False)
time.sleep(0.1)
st('idle')
p.setDTR(True)
time.sleep(0.1)
st('boot')
p.setRTS(True)
p.setDTR(False)
p.setRTS(True)
time.sleep(0.1)
st('rst')
p.setDTR(False)
p.setRTS(False)
time.sleep(0.3)
st('rel')
for i in range(3):
    try:
        print('w', i, p.write(bytes([7]) * 20), flush=True)
    except Exception as e:
        print('w', i, 'FAIL', type(e).__name__, flush=True)
    time.sleep(0.3)
    d = p.read(100)
    if d:
        print('r', repr(d[:40]), flush=True)
p.close()
