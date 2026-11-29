# Writes a cu8 recording into dump1090's FIFO at a fixed byte rate (real time), followed by noise,
# so dump1090-fa sees a live-like stream. Usage: adsb_pace.py in.cu8 fifo bytes_per_second
import sys, time, os, random
data = open(sys.argv[1], 'rb').read()
rate = float(sys.argv[3])  # bytes per second
noise = bytes(random.randint(124, 131) for _ in range(65536))
with open(sys.argv[2], 'wb', buffering=0) as f:
    t0 = time.time(); sent = 0
    def put(b):
        global sent
        f.write(b); sent += len(b)
        ahead = sent / rate - (time.time() - t0)
        if ahead > 0: time.sleep(ahead)
    for i in range(0, len(data), 65536): put(data[i:i+65536])
    for _ in range(int(3 * rate / 65536)): put(noise)
