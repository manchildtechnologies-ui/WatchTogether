"""For the PC tests: shares one folder over SMB 2.1 (port 44545) and HTTP (port 44580). Written from
the protocol documents rather than with the app's SMB library, so that both cannot be wrong alike.
User "bad" is refused; folder "locked" may not be opened."""
import http.server, os, socket, socketserver, struct, sys, threading
root = sys.argv[1]
OK, MORE, NO_FILES = 0, 0xC0000016, 0x80000006
LOGON, NOT_FOUND, NO_SHARE, DENIED, EOF_ = 0xC000006D, 0xC0000034, 0xC00000CC, 0xC0000022, 0xC0000011
FT = 133000000000000000

def der(tag, body):
    n = len(body)
    return bytes([tag]) + (bytes([n]) if n < 128 else bytes([0x82]) + struct.pack(">H", n)) + body
NTLM = bytes.fromhex("060a2b06010401823702020a")
SPNEGO = bytes.fromhex("06062b0601050502")
hello = der(0x60, SPNEGO + der(0xA0, der(0x30, der(0xA0, der(0x30, NTLM)))))

def challenge():
    name = "NAS".encode("utf-16le")
    info = struct.pack("<HH", 2, len(name)) + name + struct.pack("<HH", 1, len(name)) + name + \
        struct.pack("<HHQ", 7, 8, FT) + struct.pack("<HH", 0, 0)
    flags = 0x00000001 | 0x00000200 | 0x00010000 | 0x00800000 | 0x20000000 | 0x00080000 | 0x4
    fixed = b"NTLMSSP\0" + struct.pack("<IHHII", 2, len(name), len(name), 56, flags) + b"12345678" + bytes(8) + \
        struct.pack("<HHI", len(info), len(info), 56 + len(name)) + bytes([10, 0, 0, 0, 0, 0, 0, 15])
    return fixed + name + info

def need(s, n):
    out = b""
    while len(out) < n:
        got = s.recv(n - len(out))
        if not got: raise EOFError
        out += got
    return out

class Smb(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.files, self.next = {}, 1
        try:
            while True:
                size = struct.unpack(">I", need(self.request, 4))[0]
                data, out, last = need(self.request, size), [], None
                while data:
                    after = struct.unpack_from("<I", data, 20)[0]
                    one = data[:after] if after else data
                    data = data[after:] if after else b""
                    out.append(self.answer(one))
                joined = b""
                for i, r in enumerate(out):
                    if i + 1 < len(out):
                        r += bytes(-len(r) % 8)
                        r = r[:20] + struct.pack("<I", len(r)) + r[24:]
                    joined += r
                self.request.sendall(struct.pack(">I", len(joined)) + joined)
        except (EOFError, ConnectionError): pass
    def answer(self, q):
        cmd = struct.unpack_from("<H", q, 12)[0]
        status, body = self.do(cmd, q, q[64:])
        if body is None: body = struct.pack("<HHI", 9, 0, 0) + b"\0"
        self.status = status
        head = b"\xfeSMB" + struct.pack("<HHIHHII", 64, 1, status, cmd, 64, 1, 0) + q[24:32] + struct.pack("<II", 0, 5) + \
            struct.pack("<Q", 77) + bytes(16)
        return head + body
    def fid(self, raw):
        n = struct.unpack("<Q", raw[:8])[0]
        return self.current if n == 0xFFFFFFFFFFFFFFFF else n
    def do(self, cmd, q, b):
        if cmd == 0:
            return OK, struct.pack("<HHHH", 65, 1, 0x0210, 0) + bytes(16) + struct.pack("<IIIIQQHHI", 4, 1 << 20, 1 << 20, 1 << 20, FT, 0, 128, len(hello), 0) + hello
        if cmd == 1:
            off, n = struct.unpack_from("<HH", b, 12)
            blob = q[off:off + n]; at = blob.find(b"NTLMSSP\0"); m = blob[at:]
            if struct.unpack_from("<I", m, 8)[0] == 1:
                r = challenge()
                if at: r = der(0xA1, der(0x30, der(0xA0, der(0x0A, b"\1")) + der(0xA1, NTLM) + der(0xA2, der(0x04, r))))
                return MORE, struct.pack("<HHHH", 9, 0, 72, len(r)) + r
            n, _, off = struct.unpack_from("<HHI", m, 36)
            if m[off:off + n].decode("utf-16le") == "bad": return LOGON, None
            r = der(0xA1, der(0x30, der(0xA0, der(0x0A, b"\0")))) if at else b""
            return OK, struct.pack("<HHHH", 9, 0, 72, len(r)) + r
        if cmd == 3:
            off, n = struct.unpack_from("<HH", b, 4)
            share = q[off:off + n].decode("utf-16le").split("\\")[-1]
            return (OK, struct.pack("<HBBIII", 16, 1, 0, 0, 0, 0x1F01FF)) if share == "films" else (NO_SHARE, None)
        if cmd == 5:
            off, n = struct.unpack_from("<HH", b, 44)
            name = q[off:off + n].decode("utf-16le").replace("\\", "/")
            path = os.path.join(root, name)
            if name == "locked": return DENIED, None
            if not os.path.exists(path): return NOT_FOUND, None
            self.current = self.next; self.next += 1
            self.files[self.current] = [path, False]
            d = os.path.isdir(path); size = 0 if d else os.path.getsize(path)
            return OK, struct.pack("<HBBI4QQQII", 89, 0, 0, 1, FT, FT, FT, FT, size, size, 0x10 if d else 0x80, 0) + struct.pack("<QQ", self.current, 0) + bytes(8)
        if cmd == 6:
            self.files.pop(self.fid(b[8:24]), None)
            return OK, struct.pack("<HHI", 60, 0, 0) + bytes(52)
        if cmd == 8:
            n, at = struct.unpack_from("<IQ", b, 4)
            with open(self.files[self.fid(b[16:32])][0], "rb") as f:
                f.seek(at); data = f.read(min(n, 1 << 20))
            return (OK, struct.pack("<HBBIII", 17, 80, 0, len(data), 0, 0) + data) if data else (EOF_, None)
        if cmd == 14:
            f = self.files[self.fid(b[8:24])]
            if f[1]: return NO_FILES, None
            f[1] = True; out = b""; names = [".", ".."] + os.listdir(f[0])
            for i, name in enumerate(names):
                p = os.path.join(f[0], name); d = os.path.isdir(p); raw = name.encode("utf-16le")
                e = struct.pack("<I4QQQIIII", 0, FT, FT, FT, FT, 0 if d else os.path.getsize(p), 0, 0x10 if d else 0x80, len(raw), 0, 0) + bytes(8) + raw
                if i + 1 < len(names):
                    e += bytes(-(len(e) + 4) % 8); e = struct.pack("<I", len(e) + 4) + e
                else: e = bytes(4) + e
                out += e
            return OK, struct.pack("<HHI", 9, 72, len(out)) + out
        if cmd == 16:
            p = self.files[self.fid(b[24:40])][0]; d = os.path.isdir(p); size = 0 if d else os.path.getsize(p)
            r = struct.pack("<4QII", FT, FT, FT, FT, 0x10 if d else 0x80, 0) + struct.pack("<QQIBBH", size, size, 1, 0, d, 0) + struct.pack("<QIIQIII", 1, 0, 0, 0, 0, 0, 0)
            return OK, struct.pack("<HHI", 9, 72, len(r)) + r
        return OK, struct.pack("<HH", 4, 0)

class Web(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def do_GET(self):
        path = self.path.split("?")[0]
        def small(code, kind, body=b"x", **more):
            self.send_response(code); self.send_header("Content-Type", kind); self.send_header("Content-Length", str(len(body)))
            for k, v in more.items(): self.send_header(k, v)
            self.end_headers(); self.wfile.write(body)
        if path == "/page": return small(200, "text/html")
        if path == "/list": return small(200, "application/vnd.apple.mpegurl")
        if path == "/moved": return small(302, "text/html", Location="/sun%20rise.mp4?k=1")
        if path == "/round": return small(302, "text/html", Location="/round")
        name = os.path.join(root, os.path.basename(path.replace("%20", " ")))
        if not os.path.isfile(name): return small(404, "text/html")
        size = os.path.getsize(name); r = self.headers.get("Range")
        if path.startswith("/whole/"): r = None
        a, b = 0, size - 1
        if r:
            x, y = r[6:].split("-"); a = int(x); b = min(b, int(y)) if y else b
        self.send_response(206 if r else 200); self.send_header("Content-Type", "video/mp4"); self.send_header("Content-Length", str(b - a + 1))
        if r: self.send_header("Content-Range", f"bytes {a}-{b}/{size}")
        self.end_headers()
        with open(name, "rb") as f:
            f.seek(a); left = b - a + 1
            try:
                while left:
                    d = f.read(min(left, 65536)); self.wfile.write(d); left -= len(d)
            except ConnectionError: pass

class Many(socketserver.ThreadingTCPServer): allow_reuse_address = True; daemon_threads = True
class ManyWeb(http.server.ThreadingHTTPServer): allow_reuse_address = True
threading.Thread(target=Many(("127.0.0.1", 44545), Smb).serve_forever, daemon=True).start()
ManyWeb(("127.0.0.1", 44580), Web).serve_forever()
