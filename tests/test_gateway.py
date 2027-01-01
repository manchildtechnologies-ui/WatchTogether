#!/usr/bin/env python3
"""The room helper on its own: many friends at once, wrong callers, and its ending.
Needs test_loader.py running and the PC helper in $WT_ASSETS."""
import os, socket, threading, time

SECRET = b"0123456789abcdef0123456789abcdef"
bad = 0
def ok(good, what):
    global bad
    print("ok  " if good else "FAIL", what)
    bad += not good

def start(first=43000):
    c = socket.create_connection(("127.0.0.1", 9021))
    c.sendall(open(os.environ["WT_ASSETS"] + "/gateway.elf", "rb").read())
    c.sendall(b"WT1 %d 16 %s\n" % (first, SECRET))
    c.settimeout(5)
    line = c.makefile("rb", buffering=0).readline().split()
    return c, int(line[2]), int(line[3])

def refused(port):
    try:
        socket.create_connection(("127.0.0.1", port), 1).close()
        return False
    except OSError:
        return True

control, lan, app = start()
answer = os.urandom(300000)
stop = False
def app_side():  # reads 4 bytes and an id, answers, hangs up
    while not stop:
        s = socket.create_connection(("127.0.0.1", app))
        s.sendall(SECRET)
        try:
            who = s.recv(5, socket.MSG_WAITALL)
            if who:
                s.sendall(who + answer)
        except OSError:
            pass
        s.close()
threads = [threading.Thread(target=app_side, daemon=True) for _ in range(12)]
for t in threads: t.start()
right = []
def friend(i):
    s = socket.create_connection(("127.0.0.1", lan)); s.settimeout(20)
    who = b"id%03d" % i
    s.sendall(who[:2]); time.sleep(0.01); s.sendall(who[2:])
    got = b""
    while True:
        part = s.recv(65536)
        if not part: break
        got += part
        if i % 5 == 0: time.sleep(0.001)
    right.append(got == who + answer)
for batch in range(8):
    f = [threading.Thread(target=friend, args=(batch * 20 + i,)) for i in range(20)]
    for t in f: t.start()
    for t in f: t.join()
ok(len(right) == 160 and all(right), f"160 friends, 20 at a time, each got their own 300 kB ({sum(right)} right)")

s = socket.create_connection(("127.0.0.1", app)); s.settimeout(3)
s.sendall(b"x" * 32)
ok(s.recv(1) == b"", "a caller with the wrong secret is cut off")
s = socket.create_connection(("127.0.0.1", lan)); s.close()
friend(500)
ok(right[-1], "still works after a friend hangs up at once")

c2, lan2, app2 = start()
ok(lan2 != lan, "a second room takes the next port")
c2.close(); time.sleep(0.5)
ok(refused(lan2) and refused(app2), "the helper ends when its app goes away")
ok(not refused(lan), "and the other room is untouched")
stop = True
control.close(); time.sleep(1.8)
ok(refused(lan), "the first helper ends too")
raise SystemExit(bad != 0)
