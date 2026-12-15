import subprocess, time, serial

PS = "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"
PARENT = r"USB\VID_303A&PID_1001\80:45:6B:34:2E:48"

def ps_cycle():
    cmd = ("$id='%s'; Disable-PnpDevice -InstanceId $id -Confirm:$false; "
           "Start-Sleep -Milliseconds 500; "
           "Enable-PnpDevice -InstanceId $id -Confirm:$false" % PARENT)
    subprocess.run([PS, "-NoProfile", "-Command", cmd],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def try_sync():
    try:
        p = serial.Serial('COM3', 115200, timeout=0.15, write_timeout=0.4)
    except Exception as e:
        return b'', 'open fail ' + type(e).__name__
    p.setDTR(False); p.setRTS(False)
    sync = bytes([7, 7, 0x12, 0x20]) + bytes([0x55]) * 32
    resp = b''
    try:
        for i in range(50):
            try:
                p.write(sync); p.flush()
            except Exception:
                pass
            r = p.read(64)
            if r:
                resp += r
            if 0xc0 in resp:
                return resp, 'SYNC_OK'
            time.sleep(0.02)
    finally:
        p.close()
    return resp, 'no sync'

for rnd in range(4):
    print('=== round', rnd, '===', flush=True)
    ps_cycle()
    for attempt in range(20):
        time.sleep(0.1)
        resp, status = try_sync()
        if status == 'SYNC_OK':
            print('ROUND', rnd, 'ATTEMPT', attempt, 'GOT SYNC:', resp[:32].hex(), flush=True)
            raise SystemExit(0)
        if 'open fail' not in status:
            print('  attempt', attempt, status, 'resp', len(resp), flush=True)
print('FAILED to catch ROM window', flush=True)
