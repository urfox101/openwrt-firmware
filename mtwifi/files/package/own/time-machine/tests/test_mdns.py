"""Usage (as root): test_mdns.py <time-machine>. Asks the real responder over the loopback device."""
import os, signal, socket, struct, subprocess as sp, sys, tempfile, time

program = os.path.abspath(sys.argv[1])
GROUP = ("224.0.0.251", 5353)


def name(*parts):
    return b"".join(bytes([len(p.encode())]) + p.encode() for p in parts) + b"\0"


def read_name(d, at):
    parts = []
    while d[at]:
        assert d[at] < 64
        parts.append(d[at + 1:at + 1 + d[at]].decode())
        at += 1 + d[at]
    return tuple(parts), at + 1


def parse(d):
    ident, flags, questions, answers, _, _ = struct.unpack("!6H", d[:12])
    assert flags == 0x8400
    at, out = 12, []
    for _ in range(questions):
        _, at = read_name(d, at)
        at += 4
    for _ in range(answers):
        n, at = read_name(d, at)
        kind, cls, ttl, size = struct.unpack("!HHIH", d[at:at + 10])
        out.append((n, kind, cls, ttl, d[at + 10:at + 10 + size]))
        at += 10 + size
    assert at == len(d)
    return ident, out


def ask(s, *parts, kind=12, ident=0):
    s.sendto(struct.pack("!6H", ident, 0, 1, 0, 0, 0) + name(*parts) + struct.pack("!HH", kind, 1), GROUP)


def answer(s):
    """The next answer; our own questions come back on this device, too."""
    while True:
        d = s.recv(9000)
        if d[2:4] == b"\x84\0":
            return d


server = None
try:
    mac = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    mac.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    mac.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    mac.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"lo\0")
    mac.bind(("", 5353))
    mac.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton(GROUP[0]) + socket.inet_aton("127.0.0.1"))
    mac.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("127.0.0.1"))
    mac.settimeout(5)

    server = sp.Popen([program, "announce", "lo", "TX-AX6000", "TimeMachine"])
    _, records = parse(answer(mac))
    texts = {(r[0], r[1]): r[4] for r in records}
    disk = texts[("TX-AX6000", "_adisk", "_tcp", "local"), 16]
    assert b"\x23dk0=adVN=TimeMachine,adVF=0x82" in disk or b"dk0=adVN=TimeMachine,adVF=0x82" in disk, disk
    assert texts[("TX-AX6000", "local"), 1] == bytes([127, 0, 0, 1])
    assert texts[("TX-AX6000", "_smb", "_tcp", "local"), 33] == struct.pack("!3H", 0, 0, 445) + name("TX-AX6000", "local")
    time.sleep(3)
    mac.setblocking(False)
    try:
        while True:
            mac.recv(9000)
    except BlockingIOError:
        pass
    mac.settimeout(5)

    ask(mac, "_ADISK", "_tcp", "local")
    _, records = parse(answer(mac))
    assert [(r[0], r[4]) for r in records] == [(("_adisk", "_tcp", "local"), name("TX-AX6000", "_adisk", "_tcp", "local"))]

    # broken packets and questions for others are left alone, and the program survives them
    for junk in (b"", b"x", os.urandom(300), struct.pack("!6H", 0, 0, 9, 0, 0, 0), struct.pack("!6H", 0, 0, 1, 0, 0, 0) + b"\xc0\x0c\0\x0c\0\1",
                 struct.pack("!6H", 0, 0, 1, 0, 0, 0) + b"\x3fabc"):
        mac.sendto(junk, GROUP)
    ask(mac, "_ipp", "_tcp", "local")
    plain = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    plain.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"lo\0")
    plain.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("127.0.0.1"))
    plain.settimeout(5)
    ask(plain, "tx-ax6000", "local", kind=1, ident=77)
    ident, records = parse(plain.recv(9000))
    assert ident == 77 and records[0][4] == bytes([127, 0, 0, 1]) and records[0][3] <= 10
    mac.settimeout(0.5)
    try:
        raise AssertionError(answer(mac))
    except TimeoutError:
        pass
    mac.settimeout(5)

    server.send_signal(signal.SIGTERM)
    _, records = parse(answer(mac))
    assert all(r[3] == 0 for r in records)
    assert server.wait(5) == 0
finally:
    if server and server.poll() is None:
        server.kill()

with tempfile.TemporaryDirectory() as work:
    with open(f"{work}/smbpasswd", "w") as f:
        f.write(f'#!/bin/sh\necho "$*" > {work}/args\ncat > {work}/input\n')
    os.chmod(f"{work}/smbpasswd", 0o755)
    env = dict(os.environ, PATH=f"{work}:{os.environ['PATH']}")
    for text, code in (("short\n", 1), ("long enough\n", 0)):
        open(f"{work}/new", "w").write(text)
        assert sp.run([program, "password", "usb", f"{work}/new"], env=env, stderr=sp.DEVNULL).returncode == code
        assert not os.path.exists(f"{work}/new")
    assert open(f"{work}/args").read() == "-s -a usb\n" and open(f"{work}/input").read() == "long enough\n" * 2
print("ok time-machine")
