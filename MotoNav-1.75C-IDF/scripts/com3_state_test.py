import serial, time
for rts in [True, False, True, False]:
    p = serial.Serial('COM3', 115200, timeout=0.2, write_timeout=1)
    p.setDTR(False); p.setRTS(rts); time.sleep(0.3)
    try:
        n = p.write(b'ABCDEFGH'); p.flush(); r = f'OK {n}'
    except Exception as e:
        r = 'FAIL ' + type(e).__name__
    print(f'rts={rts} write={r}', flush=True)
    p.close(); time.sleep(0.2)
