#!/usr/bin/env python3
"""Stands in for the PS5's ELF loader on a PC: takes a program on port 9021, up to the end of
its section table, and runs it with the connection as its standard input and output."""
import os, signal, socket, struct, subprocess, sys, tempfile

signal.signal(signal.SIGCHLD, signal.SIG_IGN)
server = socket.socket()
server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
server.bind(("127.0.0.1", 9021))
server.listen(4)
count = 0
while True:
    peer, _ = server.accept()
    data = b""
    def need(n):
        global data
        while len(data) < n:
            data += peer.recv(n - len(data)) or sys.exit("short program")
    need(64)
    table, = struct.unpack_from("<Q", data, 40)
    size, number = struct.unpack_from("<HH", data, 58)
    need(table + size * number)
    count += 1
    path = f"{sys.argv[1]}/helper-{count}"
    with open(path, "wb") as f:
        f.write(data)
    os.chmod(path, 0o755)
    subprocess.Popen([path], stdin=peer.fileno(), stdout=peer.fileno(), close_fds=True)
    peer.close()
