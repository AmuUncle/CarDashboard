import re
import collections


def load(p):
    d = {}
    for line in open(p, encoding='utf-8', errors='replace'):
        s = line.strip()
        m = re.match(r'^(CONFIG_[A-Z0-9_]+)=(.*)$', s)
        if m:
            d[m.group(1)] = m.group(2)
        else:
            m = re.match(r'^# (CONFIG_[A-Z0-9_]+) is not set', s)
            if m:
                d[m.group(1)] = '<unset>'
    return d


a = load('F:/develop/workbench/esp32/S3/CarDashboard/MotoNav-1.75C-IDF/sdkconfig')
b = load('F:/develop/workbench/esp32/S3/CarDashboard/VoiceProbe-1.75C/sdkconfig')
diff = [k for k in sorted(set(a) | set(b)) if a.get(k) != b.get(k)]
print('total diff', len(diff))
pref = collections.Counter(k.split('_')[1] if '_' in k else k for k in diff)
print(pref.most_common(30))
pat = re.compile(r'SPIRAM|PSRAM|MMU|CACHE|MEM|MALLOC|HEAP|WDT|PANIC|FREERTOS|TICK|STACK|INTR|ISR|IPC|OPTIM|ASSERT|LOG|CONSOLE|UART|USB|PARTITION|FLASH|PHYS|IMAGE')
sel = [k for k in diff if pat.search(k)]
print('selected', len(sel))
for k in sel:
    print(k, '\n   M=', a.get(k), '\n   V=', b.get(k))
