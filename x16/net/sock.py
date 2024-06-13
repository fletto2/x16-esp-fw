#!/bin/python3

import socket

PORT = 65343

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
    s.bind(("", PORT))
    s.listen()
    conn, addr = s.accept()
    with conn:
        print(f"connected to {addr}")
        conn.send(b'TEST123\0')
