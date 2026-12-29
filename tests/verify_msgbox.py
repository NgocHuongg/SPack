import ctypes, subprocess, time, sys

user32 = ctypes.windll.user32
found = []

@ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_longlong)
def enum_proc(hwnd, _):
    if user32.IsWindowVisible(hwnd):
        n = user32.GetWindowTextLengthW(hwnd)
        if n:
            buf = ctypes.create_unicode_buffer(n + 1)
            user32.GetWindowTextW(hwnd, buf, n + 1)
            if buf.value == "Demo":
                found.append(buf.value)
    return True

for exe in sys.argv[1:]:
    del found[:]
    p = subprocess.Popen([exe])
    for _ in range(40):          # up to 8s
        user32.EnumWindows(enum_proc, 0)
        if found:
            break
        time.sleep(0.2)
    status = "WINDOW FOUND: %r" % found[0] if found else "NO WINDOW (process exit=%s)" % p.poll()
    print("%-28s %s" % (exe, status))
    p.kill()
    try:
        p.wait(timeout=5)
    except Exception:
        pass
