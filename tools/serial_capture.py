"""Capture the ESP32 serial console for N seconds and print it.

Usage: python tools/serial_capture.py [seconds] [port] [baud]
"""
import sys, time, io
sys.stdout.reconfigure(encoding='utf-8', errors='replace') if hasattr(sys.stdout, 'reconfigure') else None
import serial

secs = float(sys.argv[1]) if len(sys.argv) > 1 else 20
port = sys.argv[2] if len(sys.argv) > 2 else 'COM25'
baud = int(sys.argv[3]) if len(sys.argv) > 3 else 115200

buf = bytearray()
t0 = time.time()
with serial.Serial(port, baud, timeout=0.2) as s:
    # Do NOT toggle DTR/RTS: that would reset the board.
    while time.time() - t0 < secs:
        n = s.in_waiting
        if n:
            buf += s.read(n)
    sys.stdout.write(buf.decode('utf-8', 'replace'))
print(f'\n--- {len(buf)} bytes in {secs:.0f}s ---')
