import sys, time
import serial

# Robust capture: survives USB re-enumeration when the app takes over the
# USB-Serial/JTAG console. User presses physical RST during capture.
port = sys.argv[1]
secs = int(sys.argv[2]) if len(sys.argv) > 2 else 25

def open_port():
    s = serial.Serial()
    s.port = port
    s.baudrate = 115200
    s.timeout = 0.5
    s.rts = False   # never hold EN in reset
    s.dtr = False
    s.open()
    return s

buf = b""
try:
    s = open_port()
except Exception as e:
    print("initial open failed:", repr(e))
    s = None

print("=== capturing %ds (press RST now) ===" % secs, flush=True)
t0 = time.time()
while time.time() - t0 < secs:
    if s is None:
        try:
            s = open_port()
        except Exception:
            time.sleep(0.3)
            continue
    try:
        data = s.read(1024)
        if data:
            buf += data
            sys.stdout.buffer.write(data)
            sys.stdout.buffer.flush()
    except Exception:
        try:
            s.close()
        except Exception:
            pass
        s = None
print("\n=== end, %d bytes ===" % len(buf))
