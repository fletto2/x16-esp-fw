#!/usr/bin/env python3
"""Servers for NETTEST.PRG: 8790 echo, 8791 says BYE and closes, 8793 slow
sink (checks the pattern), then sends one UDP datagram to the X16 on 8792;
8794 says BYE, closes its side and sends what it then gets ("GOT" + data) by
UDP to the X16's port 8795; UDP 8796 answers "PONG" + the data.
calypso_net_testsrv.py X16_IP"""
import socket, sys, threading, time

X16 = sys.argv[1]

def pat(i):
    return (i * 7 + (i >> 8) + 3) & 0xFF

def serve(port, fn):
    ls = socket.socket()
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    ls.bind(("", port))
    ls.listen(8)
    while True:
        c, a = ls.accept()
        threading.Thread(target=fn, args=(c,), daemon=True).start()

n_echo = 0
def echo(c):
    global n_echo
    n_echo += 1
    c.settimeout(30)
    try:
        while True:
            d = c.recv(4096)
            if not d:
                break
            c.sendall(d)
    except OSError:
        pass
    c.close()

n_bye = 0
def bye(c):
    global n_bye
    n_bye += 1
    c.sendall(b"BYE\r\n")
    c.close()

def sink(c):
    c.settimeout(30)
    total = 0
    bad = 0
    t0 = time.time()
    try:
        while True:
            d = c.recv(1024)
            if not d:
                break
            for k, b in enumerate(d):
                if b != pat((total + k) % 4096):
                    bad += 1
            total += len(d)
            time.sleep(0.01)
    except OSError as e:
        print("sink error", e, flush=True)
    print("sink: %d bytes (want %d), %d bad, %.0f s" % (total, 50 * 4096, bad, time.time() - t0), flush=True)
    c.close()
    time.sleep(2)
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for _ in range(5):
        u.sendto(b"HELLO", (X16, 8792))
        time.sleep(1)
    print("udp sent; echo connections %d, bye connections %d" % (n_echo, n_bye), flush=True)

def half(c):
    c.sendall(b"BYE\r\n")
    c.shutdown(socket.SHUT_WR)
    c.settimeout(20)
    d = b""
    try:
        while len(d) < 5:
            r = c.recv(64)
            if not r:
                break
            d += r
    except OSError:
        pass
    print("half close: got %r" % d, flush=True)
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for _ in range(3):
        u.sendto(b"GOT" + d, (X16, 8795))
        time.sleep(0.5)
    c.close()

def udp_echo():
    u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    u.bind(("", 8796))
    while True:
        d, a = u.recvfrom(2048)
        print("udp 8796: %r from %s:%d" % (d, a[0], a[1]), flush=True)
        u.sendto(b"PONG" + d, a)

for p, f in ((8790, echo), (8791, bye), (8793, sink), (8794, half)):
    threading.Thread(target=serve, args=(p, f), daemon=True).start()
threading.Thread(target=udp_echo, daemon=True).start()
print("ready", flush=True)
while True:
    time.sleep(60)
