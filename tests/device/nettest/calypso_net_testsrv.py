#!/usr/bin/env python3
"""Servers for NETTEST.PRG: 8790 echo, 8791 says BYE and closes, 8793 slow
sink (checks the pattern), then sends one UDP datagram to the X16 on 8792.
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

for p, f in ((8790, echo), (8791, bye), (8793, sink)):
    threading.Thread(target=serve, args=(p, f), daemon=True).start()
print("ready", flush=True)
while True:
    time.sleep(60)
