import serial, time

def attempt(reset_seq, tag):
    try:
        p = serial.Serial('COM3', 115200, timeout=0.02, write_timeout=0.02)
    except Exception as e:
        return None
    try:
        for line in reset_seq:
            if line[0] == 'D':
                p.setDTR(line[1])
            elif line[0] == 'R':
                p.setRTS(line[1])
            elif line[0] == 'W':
                time.sleep(line[1])
        sync = bytes([7, 7, 0x12, 0x20]) + bytes([0x55]) * 32
        resp = b''
        for i in range(800):
            try:
                p.write(sync)
                p.flush()
            except Exception:
                pass
            try:
                r = p.read(128)
                if r:
                    resp += r
            except Exception:
                pass
            if 0xc0 in resp:
                return resp
            time.sleep(0.001)
        return None
    finally:
        p.close()

# esptool USBJTAGSerialReset 时序
usbjtag = [('R', False), ('D', False), ('W', 0.1),
           ('D', True), ('R', False), ('W', 0.1),
           ('R', True), ('D', False), ('R', True), ('W', 0.1),
           ('D', False), ('R', False)]
# HardReset
hard = [('R', True), ('W', 0.1), ('R', False)]

for rnd in range(6):
    for seq, tag in [(usbjtag, 'usbjtag'), (hard, 'hard')]:
        r = attempt(seq, tag)
        if r:
            print('SUCCESS', rnd, tag, r[:32].hex(), flush=True)
            with open('SYNC_SUCCESS', 'w') as f:
                f.write('%s %s' % (tag, r.hex()))
            raise SystemExit(0)
    print('round', rnd, 'no sync', flush=True)
print('ALL FAILED', flush=True)
