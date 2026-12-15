import ctypes

dll = r"D:\Espressif\tools\dfu-util\0.11\dfu-util-0.11-win64\libusb-1.0.dll"
lib = ctypes.CDLL(dll)

class Dev(ctypes.Structure):
    pass
PDev = ctypes.POINTER(Dev)

lib.libusb_init.restype = ctypes.c_int
lib.libusb_init.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
lib.libusb_get_device_list.restype = ctypes.c_ssize_t
lib.libusb_get_device_list.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.POINTER(PDev))]
lib.libusb_get_device_descriptor.restype = ctypes.c_int
lib.libusb_get_device_descriptor.argtypes = [PDev, ctypes.c_void_p]
lib.libusb_open.restype = ctypes.c_int
lib.libusb_open.argtypes = [PDev, ctypes.POINTER(ctypes.c_void_p)]
lib.libusb_reset_device.argtypes = [ctypes.c_void_p]
lib.libusb_free_device_list.argtypes = [ctypes.POINTER(PDev), ctypes.c_int]
lib.libusb_exit.argtypes = [ctypes.c_void_p]
lib.libusb_error_name.restype = ctypes.c_char_p
lib.libusb_error_name.argtypes = [ctypes.c_int]

ctx = ctypes.c_void_p()
print('init', lib.libusb_init(ctypes.byref(ctx)), flush=True)
lst = ctypes.POINTER(PDev)()
n = lib.libusb_get_device_list(ctx, ctypes.byref(lst))
print('devices', n, flush=True)
for i in range(n):
    buf = (ctypes.c_ubyte * 18)()
    rc = lib.libusb_get_device_descriptor(lst[i], buf)
    if rc != 0:
        continue
    vid = buf[8] + (buf[9] << 8)
    pid = buf[10] + (buf[11] << 8)
    if vid == 0x303a:
        print('ESP dev bus=%d addr=%d vid=%04x pid=%04x' %
              (buf[0] if False else i, 0, vid, pid), flush=True)
        h = ctypes.c_void_p()
        orc = lib.libusb_open(lst[i], ctypes.byref(h))
        print('  open rc=%d (%s) handle=%s' %
              (orc, lib.libusb_error_name(orc).decode(), hex(h.value or 0)), flush=True)
        if orc == 0:
            print('  resetting device via USB reset...', flush=True)
            lib.libusb_reset_device(h)
            print('  USB reset sent', flush=True)
lib.libusb_free_device_list(lst, 1)
lib.libusb_exit(ctx)
print('done', flush=True)
