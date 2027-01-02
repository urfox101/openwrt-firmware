"""Usage (as root): test_downloads.py <downloads>. Real transfers with a small web server, tracker and BitTorrent client."""
import hashlib, http.server, json, os, random, re, shutil, socket, struct, subprocess as sp, sys, tempfile, threading, time, urllib.parse

program = os.path.abspath(sys.argv[1])
BLOCK = 16384


def benc(v):
    if isinstance(v, int):
        return b"i%de" % v
    if isinstance(v, str):
        v = v.encode()
    if isinstance(v, bytes):
        return b"%d:%s" % (len(v), v)
    if isinstance(v, list):
        return b"l" + b"".join(map(benc, v)) + b"e"
    return b"d" + b"".join(benc(k) + benc(v[k]) for k in sorted(v)) + b"e"


class Seeder:
    """Gives away one torrent. bad: spoils every block; part: has only these pieces."""

    def __init__(self, info, data, bad=False, part=None):
        self.info, self.data, self.bad = benc(info), data, bad
        self.size, self.count = info["piece length"], len(info["pieces"]) // 20
        self.part = range(self.count) if part is None else part
        self.hash = hashlib.sha1(self.info).digest()
        self.got, self.sent = b"", 0
        self.s = socket.socket()
        self.s.bind(("127.0.0.1", 0))
        self.s.listen(20)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            c, _ = self.s.accept()
            threading.Thread(target=self.talk, args=(c,), daemon=True).start()

    def talk(self, c):
        f = c.makefile("rb")
        hello = f.read(68)
        if len(hello) < 68 or hello[28:48] != self.hash:
            return c.close()

        def say(kind, body=b""):
            c.sendall(struct.pack("!IB", len(body) + 1, kind) + body)

        try:
            c.sendall(b"\x13BitTorrent protocol" + bytes([0, 0, 0, 0, 0, 16, 0, 0]) + self.hash + os.urandom(20))
            say(20, b"\0" + benc({"m": {"ut_metadata": 7}, "metadata_size": len(self.info)}))
            bits = bytearray((self.count + 7) // 8)
            for i in self.part:
                bits[i // 8] |= 128 >> i % 8
            say(5, bytes(bits))
            while head := f.read(4):
                body = f.read(struct.unpack("!I", head)[0])
                if not body:
                    continue
                if body[0] == 2:
                    say(1)
                    say(2)  # wants something as well
                elif body[0] == 6:
                    piece, offset, size = struct.unpack("!3I", body[1:])
                    assert piece in self.part and size <= BLOCK
                    at = piece * self.size + offset
                    block = self.data[at:at + size]
                    assert len(block) == size
                    self.sent += size
                    say(7, body[1:9] + (bytes(size) if self.bad else block))
                elif body[0] == 20 and body[1] == 7:
                    n = int(re.search(rb"5:piecei(\d+)e", body).group(1))
                    say(20, b"\1" + benc({"msg_type": 1, "piece": n, "total_size": len(self.info)}) + self.info[n * BLOCK:(n + 1) * BLOCK])
        except (OSError, struct.error):
            pass
        finally:
            c.close()


class Web(http.server.BaseHTTPRequestHandler):
    files, peers, asked, slow = {}, [], [], 0

    def log_message(self, *a):
        pass

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        if url.path == "/announce":
            Web.asked.append(urllib.parse.parse_qs(url.query, encoding="latin1"))
            body = benc({"interval": 1800, "peers": b"".join(socket.inet_aton("127.0.0.1") + struct.pack("!H", p) for p in Web.peers)})
            self.send_response(200)
            self.end_headers()
            return self.wfile.write(body)
        body = Web.files.get(urllib.parse.unquote(url.path))
        if body is None:
            return self.send_error(404)
        m = re.match(r"bytes=(\d+)-", self.headers.get("Range", ""))
        start = int(m.group(1)) if m else 0
        self.send_response(206 if m else 200)
        if m:
            self.send_header("Content-Range", f"bytes {start}-{len(body) - 1}/{len(body)}")
        self.send_header("Content-Length", str(len(body) - start))
        self.end_headers()
        try:
            for i in range(start, len(body), 65536):
                self.wfile.write(body[i:i + 65536])
                time.sleep(Web.slow)
        except OSError:
            pass


web = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Web)
threading.Thread(target=web.serve_forever, daemon=True).start()
base = f"http://127.0.0.1:{web.server_port}"


def udp_tracker(peers):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))

    def run():
        while True:
            d, a = s.recvfrom(2048)
            if d[:12] == struct.pack("!QI", 0x41727101980, 0):
                s.sendto(struct.pack("!I", 0) + d[12:16] + b"12345678", a)
            elif d[:12] == b"12345678" + struct.pack("!I", 1) and len(d) == 98:
                s.sendto(struct.pack("!I", 1) + d[12:16] + struct.pack("!3I", 1800, 0, 1) + b"".join(socket.inet_aton("127.0.0.1") + struct.pack("!H", p) for p in peers), a)

    threading.Thread(target=run, daemon=True).start()
    return f"udp://127.0.0.1:{s.getsockname()[1]}/announce"


def make(name, files, size=65536):
    data = b"".join(d for _, d in files)
    info = {"name": name, "piece length": size, "pieces": b"".join(hashlib.sha1(data[i:i + size]).digest() for i in range(0, len(data), size))}
    if len(files) == 1 and files[0][0] is None:
        info["length"] = len(data)
    else:
        info["files"] = [{"length": len(d), "path": p} for p, d in files]
    return info, data


with tempfile.TemporaryDirectory() as work:
    os.chmod(work, 0o755)
    disk, sock = f"{work}/sda1", f"{work}/sock"
    down = f"{disk}/Downloads"
    service = None

    def start(*more):
        global service
        service = sp.Popen([program, "--socket", sock, "serve", "--mount", disk, "--state", f"{work}/state", "--local", *more])
        for _ in range(50):
            if os.path.exists(sock):
                return
            time.sleep(0.1)
        raise AssertionError("no socket")

    def stop():
        service.terminate()
        assert service.wait(15) == 0

    def run(*a, ok=True):
        r = sp.run([program, "--socket", sock, *a], capture_output=True, text=True, timeout=20)
        assert (r.returncode == 0) == ok, (a, r)
        return r.stdout.strip()

    def task(i):
        return next((t for t in json.loads(run("list"))["tasks"] if t["id"] == int(i)), None)

    def until(i, state, seconds=60):
        for _ in range(seconds * 5):
            t = task(i)
            if t["state"] == state:
                return t
            assert t["state"] not in ("failed", "done"), t
            time.sleep(0.2)
        raise AssertionError((state, t))

    def add_torrent(info, *trackers, **kw):
        with open(f"{work}/t", "wb") as f:
            f.write(benc({"announce": trackers[0], "announce-list": [[t] for t in trackers], "info": info}))
        return run("add-file", f"{work}/t", **kw)

    start()
    try:
        # the disk is not there yet
        big = os.urandom(5_000_000)
        Web.files["/a b/電影.bin"] = big
        first = run("add", base + "/a%20b/%E9%9B%BB%E5%BD%B1.bin?x=/y")
        time.sleep(1)
        assert task(first)["state"] == "queued" and json.loads(run("list"))["problem"] == "no disk"
        os.mkdir(disk)
        t = until(first, "done")
        assert t["name"] == "電影.bin" and t["size"] == len(big), t
        assert open(f"{down}/電影.bin", "rb").read() == big and not os.path.exists(f"{down}/電影.bin.part")
        assert os.stat(f"{down}/電影.bin").st_uid == 1000

        # the same name again, paused in the middle, and the service restarted meanwhile
        Web.slow = 0.05
        again = run("add", base + "/a%20b/%E9%9B%BB%E5%BD%B1.bin")
        time.sleep(1.5)
        run("pause", again)
        size = os.path.getsize(f"{down}/電影 (2).bin.part")
        assert 0 < size < len(big)
        stop()
        start()
        assert task(again)["state"] == "paused"
        Web.slow = 0
        run("resume", again)
        until(again, "done")
        assert open(f"{down}/電影 (2).bin", "rb").read() == big

        gone = run("add", base + "/missing")
        for _ in range(50):
            if task(gone)["state"] == "failed":
                break
            time.sleep(0.2)
        assert "404" in task(gone)["error"]
        for bad in ("file:///etc/passwd", "gopher://x/", "-o/etc/x", "http://a b", "magnet:?xt=urn:btih:12"):
            run("add", bad, ok=False)
        run("remove", gone)
        assert task(gone) is None

        # a torrent with several files; one of the others sends rubbish, two have only half of it each
        files = [(["a.bin"], os.urandom(300_001)), (["sub", "empty"], b""), (["sub", "b.bin"], os.urandom(1_500_000)), (["..", "..", "c"], os.urandom(7))]
        info, data = make("很多 檔案", files)
        even, odd, rubbish = Seeder(info, data, part=range(0, 28, 2)), Seeder(info, data, part=range(1, 28, 2)), Seeder(info, data, bad=True)
        Web.peers = [rubbish.port, even.port, odd.port]
        i = add_torrent(info, base + "/announce")
        t = until(i, "done")
        assert t["name"] == "很多 檔案" and t["done"] == len(data), t
        assert open(f"{down}/很多 檔案/a.bin", "rb").read() == files[0][1]
        assert open(f"{down}/很多 檔案/sub/b.bin", "rb").read() == files[2][1]
        assert os.path.getsize(f"{down}/很多 檔案/sub/empty") == 0
        everything = [os.path.join(d, f) for d, _, fs in os.walk(work) for f in fs if os.path.getsize(os.path.join(d, f)) == 7]
        assert len(everything) == 1 and everything[0].startswith(f"{down}/很多 檔案/"), everything
        assert even.sent > 0 and odd.sent > 0
        assert [a.get("event") for a in Web.asked] == [["started"], ["stopped"]], Web.asked
        assert not os.path.exists(f"{work}/state/{i}.torrent")

        # what is there already is not fetched again
        with open(f"{down}/很多 檔案/sub/b.bin", "r+b") as f:
            f.seek(1_000_000)
            f.write(b"spoiled")
        good = Seeder(info, data)
        Web.peers = [good.port]
        until(add_torrent(info, base + "/announce"), "done")
        assert open(f"{down}/很多 檔案/sub/b.bin", "rb").read() == files[2][1]
        assert good.sent <= 2 * 65536, good.sent

        # a magnet link over a UDP tracker; the description is longer than one part of it
        info, data = make("one.iso", [(None, os.urandom(16_000_000))], 16384)
        seed = Seeder(info, data)
        assert len(seed.info) > BLOCK
        link = f"magnet:?xt=urn:btih:{seed.hash.hex()}&dn=something&tr={urllib.parse.quote(udp_tracker([seed.port]), safe='')}"
        t = until(run("add", link), "done")
        assert t["name"] == "one.iso" and open(f"{down}/one.iso", "rb").read() == data

        # a limit of the speed
        stop()
        start("--down", "500")
        info, data = make("slow", [(None, os.urandom(2_000_000))])
        Web.peers = [Seeder(info, data).port]
        begin = time.monotonic()
        until(add_torrent(info, base + "/announce"), "done")
        took = time.monotonic() - begin
        assert took > 2.5, took
        assert open(f"{down}/slow", "rb").read() == data

        # paths that lead outside by means of a link
        info, data = make("trap", [(["x"], b"12345")])
        Web.peers = [Seeder(info, data).port]
        os.mkdir(f"{work}/outside", 0o777)
        os.chmod(f"{work}/outside", 0o777)
        os.symlink(f"{work}/outside", f"{down}/trap")
        i = add_torrent(info, base + "/announce")
        for _ in range(50):
            if task(i)["state"] == "failed":
                break
            time.sleep(0.2)
        assert task(i)["state"] == "failed" and os.listdir(f"{work}/outside") == []

        with open(f"{work}/t", "wb") as f:
            f.write(b"d4:infod6:lengthi5eee")
        run("add-file", f"{work}/t", ok=False)
        private = run("add", "magnet:?xt=urn:btih:" + "a" * 40)
        time.sleep(1)
        assert "tracker" in task(private)["error"]
        s = socket.socket(socket.AF_UNIX)
        s.connect(sock)
        s.sendall(b"\0\xff nonsense\n" + os.urandom(1000))
        s.shutdown(socket.SHUT_WR)
        assert s.recv(100).startswith(b"error")
    finally:
        stop()
print("ok downloads")
