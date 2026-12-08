#!/usr/bin/env python3
"""Mock of the Rosalina remote-control server, for testing the bridge without a 3DS."""
import socket, struct, threading, os

ROOT = "/tmp/mock-sd"
PW = "testpw"


def bmp(w, h, color):
    data = bytes(color) * (w * h)
    hdr = bytearray(0x40)
    hdr[0:2] = b"BM"
    struct.pack_into("<I", hdr, 2, 0x40 + len(data))
    struct.pack_into("<I", hdr, 10, 0x40)
    struct.pack_into("<IiiHHI", hdr, 14, 40, w, h, 1, 24, 0)
    return bytes(hdr) + data


def serve(c):
    f = c.makefile("rb")
    rl = lambda: f.readline().decode().rstrip("\n")
    if rl() != "AUTH " + PW:
        c.sendall(b"ERR auth\n"); return
    c.sendall(b"OK rosalina-rc 1\n")
    while True:
        line = rl()
        if not line:
            return
        cmd, _, args = line.partition(" ")
        p = lambda a: os.path.join(ROOT, a.lstrip("/"))
        if cmd == "PING": c.sendall(b"OK pong\n")
        elif cmd == "INFO": c.sendall(b"OK n3ds=1 top=400 3d=0 input=0 port=4955 ver=1\n")
        elif cmd == "INPUT": c.sendall(b"OK\n")
        elif cmd == "SHOT":
            b = bmp(400, 240, (255, 0, 0)) if args == "TOP" else bmp(320, 240, (0, 255, 0))
            c.sendall(b"OK %d\n" % len(b) + b)
        elif cmd == "LS":
            c.sendall(b"OK\n")
            for n in sorted(os.listdir(p(args))):
                fp = os.path.join(p(args), n)
                c.sendall(b"%s %d %s\n" % (b"d" if os.path.isdir(fp) else b"f", 0 if os.path.isdir(fp) else os.path.getsize(fp), n.encode()))
            c.sendall(b".\n")
        elif cmd == "GET":
            d = open(p(args), "rb").read(); c.sendall(b"OK %d\n" % len(d) + d)
        elif cmd == "PUT":
            n, _, path = args.partition(" ")
            d = f.read(int(n)); open(p(path), "wb").write(d); c.sendall(b"OK\n")
        elif cmd == "MKDIR": os.makedirs(p(args), exist_ok=True); c.sendall(b"OK\n")
        elif cmd == "RM": os.remove(p(args)); c.sendall(b"OK\n")
        elif cmd == "MV":
            a, b2 = args.split("\t"); os.rename(p(a), p(b2)); c.sendall(b"OK\n")
        elif cmd == "QUIT": c.sendall(b"OK bye\n"); return
        else: c.sendall(b"ERR unknown\n")


def udp():
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind(("127.0.0.1", 4950))
    with open("/tmp/mock-udp.log", "w") as log:
        while True:
            d, _ = u.recvfrom(64)
            log.write(" ".join("%08x" % v for v in struct.unpack("<IIIII", d)) + "\n"); log.flush()


os.makedirs(ROOT, exist_ok=True)
threading.Thread(target=udp, daemon=True).start()
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", 4955)); s.listen(1)
while True:
    c, _ = s.accept()
    try:
        serve(c)
    finally:
        c.close()
