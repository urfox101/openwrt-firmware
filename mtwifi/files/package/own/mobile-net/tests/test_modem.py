"""Usage: test_modem.py <mobile-net>. Plays the modem at the other end of a socket."""
import json, os, signal, socket, struct, subprocess as sp, sys, tempfile

program = os.path.abspath(sys.argv[1])
BASIC = bytes.fromhex("a289cc33bcbb8b4fb6b0133ec2aae6df")
READY, RADIO, PIN, REGISTER, PACKET, SIGNAL, CONNECT, IP = 2, 3, 4, 9, 10, 11, 12, 15


def u(*v):
    return struct.pack(f"<{len(v)}I", *v)


def text(body, at):
    o, n = struct.unpack_from("<II", body, at)
    assert o % 4 == 0 and o + n <= len(body)
    return body[o:o + n].decode("utf-16le")


class Modem:
    def __init__(self, work, **env):
        self.ours, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.ours.settimeout(20)
        self.events, self.status = f"{work}/events", f"{work}/status"
        with open(f"{work}/script", "w") as f:
            f.write(f'#!/bin/sh\necho "$EVENT|$ERROR|$DEVICE|$ADDRESS/$PREFIX|$GATEWAY|$DNS|$MTU|$MOBILE_PIN" >> {self.events}\n')
        os.chmod(f"{work}/script", 0o755)
        if os.path.exists(self.events):
            os.unlink(self.events)
        self.p = sp.Popen([program, "connect", f"fd:{theirs.fileno()}", "wwan0", f"{work}/script", self.status], pass_fds=[theirs.fileno()],
                          env=dict(os.environ, **{f"MOBILE_{k}": v for k, v in env.items()}), stderr=sp.DEVNULL)
        theirs.close()
        kind, size, self.t, longest = struct.unpack("<4I", self.ours.recv(65536))
        assert (kind, size) == (1, 16) and longest >= 64
        self.ours.send(u(0x80000001, 16, self.t, 0))

    def expect(self, cid, set_=False):
        m = self.ours.recv(65536)
        kind, size, self.t, total, current = struct.unpack_from("<5I", m)
        assert kind == 3 and size == len(m) and (total, current) == (1, 0) and m[20:36] == BASIC
        got, is_set, n = struct.unpack_from("<3I", m, 36)
        assert (got, is_set) == (cid, int(set_)), (got, is_set, cid)
        assert n == len(m) - 48
        return m[48:]

    def answer(self, cid, body, status=0, parts=1):
        data = BASIC + u(cid, status, len(body)) + body
        step = (len(data) + parts - 1) // parts
        for i in range(parts):
            d = data[i * step:(i + 1) * step]
            self.ours.send(u(0x80000003, 20 + len(d), self.t, parts, i) + d)

    def indicate(self, cid, body):
        data = BASIC + u(cid, len(body)) + body
        self.ours.send(u(0x80000007, 20 + len(data), 0, 1, 0) + data)

    def register(self, state=3, name="中華電信"):
        self.expect(REGISTER)
        n = name.encode("utf-16le")
        self.answer(REGISTER, u(0, state, 1, 32, 1, 0, 0, 48, len(n), 0, 0, 0) + n, parts=3)

    def signal(self):
        self.expect(SIGNAL)
        self.answer(SIGNAL, u(20, 99, 0, 0, 0))

    def end(self):
        self.ours.close()
        code = self.p.wait(20)
        return code, open(self.events).read().splitlines() if os.path.exists(self.events) else []


with tempfile.TemporaryDirectory() as work:
    # all the way, with a PIN and a login
    m = Modem(work, APN="internet", USER="me", PASSWORD="pass", AUTH="chap", PIN="1234")
    m.expect(READY)
    m.ours.send(b"junk")
    m.ours.send(u(0x80000003, 5000, m.t, 1, 0))
    m.ours.send(u(0x80000003, 20, m.t, 9, 4))
    m.answer(READY, u(6, 0, 0, 0, 0, 0, 0))
    m.expect(PIN)
    m.answer(PIN, u(2, 1, 3))
    body = m.expect(PIN, True)
    assert struct.unpack_from("<2I", body) == (2, 0) and text(body, 8) == "1234"
    m.answer(PIN, u(2, 0, 3))
    m.expect(RADIO)
    m.answer(RADIO, u(1, 0))
    assert m.expect(RADIO, True) == u(1)
    m.answer(RADIO, u(1, 1))
    m.register(2)
    m.register()
    m.expect(PACKET, True)
    m.answer(PACKET, u(0, 2, 32, 0, 0, 0, 0))
    body = m.expect(CONNECT, True)
    assert struct.unpack_from("<2I", body) == (0, 1) and [text(body, i) for i in (8, 16, 24)] == ["internet", "me", "pass"]
    assert struct.unpack_from("<3I", body, 32) == (0, 2, 1) and body[44:60] == bytes.fromhex("7e5e2a7e4e6f7272736b656e7e5e2a7e")
    m.answer(CONNECT, u(0, 1, 0, 1) + body[44:60] + u(0))
    assert len(m.expect(IP)) == 60
    m.answer(IP, u(0, 15, 0, 1, 60, 0, 0, 68, 0, 2, 72, 0, 0, 1420, 0) + u(30) + bytes([10, 1, 2, 3, 10, 1, 2, 4, 168, 95, 1, 1, 168, 95, 192, 1]))
    m.signal()
    m.register()
    m.ours.settimeout(1)
    try:
        raise AssertionError(m.ours.recv(100))
    except TimeoutError:
        pass
    assert json.load(open(m.status)) == {"state": "connected", "error": "", "network": "中華電信", "roaming": False, "signal": -73}
    m.ours.settimeout(20)
    m.p.send_signal(signal.SIGTERM)
    assert struct.unpack_from("<2I", m.expect(CONNECT, True)) == (0, 0)
    m.answer(CONNECT, u(0, 3, 0, 1) + bytes(16) + u(0))
    assert struct.unpack_from("<2I", m.ours.recv(100)) == (2, 12)
    code, events = m.end()
    assert code == 0 and events == ["up||wwan0|10.1.2.3/30|10.1.2.4|168.95.1.1 168.95.192.1|1420|"], events
    assert not os.path.exists(m.status)

    def locked(tries, **env):
        m = Modem(work, **env)
        m.expect(READY)
        m.answer(READY, u(6, 0, 0, 0, 0, 0, 0))
        m.expect(PIN)
        m.answer(PIN, u(2, 1, tries))
        return m

    # a wrong PIN is tried once and never again
    m = locked(3, PIN="0000")
    m.expect(PIN, True)
    m.answer(PIN, u(2, 1, 2), status=2)
    assert struct.unpack_from("<I", m.ours.recv(100))[0] == 2
    code, events = m.end()
    assert code == 1 and events[0].startswith("blocked|PIN_WRONG|"), events
    for tries, env, error in ((2, {"PIN": "1234"}, "PIN_TRIES_LEFT"), (3, {}, "PIN_NEEDED")):
        m = locked(tries, **env)
        assert struct.unpack_from("<I", m.ours.recv(100))[0] == 2
        code, events = m.end()
        assert code == 1 and events[0].startswith(f"blocked|{error}|"), events

    def ready(**env):
        m = Modem(work, **env)
        m.expect(READY)
        m.answer(READY, u(1, 0, 0, 0, 0, 0, 0))
        m.expect(RADIO)
        m.answer(RADIO, u(1, 1))
        return m

    # abroad only when that is wanted
    m = ready(APN="x")
    m.register(4)
    m.ours.recv(100)
    code, events = m.end()
    assert code == 1 and events[0].startswith("blocked|ROAMING|"), events

    # the network ends the connection; the other answers are damaged
    m = ready(APN="x", ROAMING="1")
    m.register(4)
    m.expect(PACKET, True)
    m.answer(PACKET, b"", status=9)
    m.expect(CONNECT, True)
    m.answer(CONNECT, u(0, 1))
    m.expect(IP)
    m.answer(IP, u(0, 15, 0, 1, 0xFFFFFFF0, 0, 0, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0xFFFFFFFD, 0, 0, 7, 0))
    m.signal()
    m.expect(REGISTER)
    m.answer(REGISTER, u(0, 4, 1, 32, 1, 0, 0, 0xFFFFFFFF, 0xFFFFFFFF))
    m.indicate(CONNECT, u(0, 3, 0, 1) + bytes(16) + u(0))
    assert struct.unpack_from("<I", m.ours.recv(100))[0] == 2
    code, events = m.end()
    assert code == 1 and events == ["up||wwan0|/32||||"], events
    assert json.load(open(m.status))["error"] == "LOST"

    # pulled out in the middle
    m = ready(APN="x")
    code, events = m.end()
    assert code == 1 and events[0].startswith("failed|NO_DEVICE|"), events

    # which devices are modems
    def device(name, driver, control=None, product="Stick"):
        usb = f"{work}/sys/devices/{name}"
        os.makedirs(f"{usb}/if")
        os.makedirs(f"{work}/sys/class/net/{name}")
        os.makedirs(f"{work}/sys/drivers/{driver}", exist_ok=True)
        os.symlink(f"{work}/sys/drivers/{driver}", f"{usb}/if/driver")
        os.symlink(f"{usb}/if", f"{work}/sys/class/net/{name}/device")
        for k, v in (("manufacturer", "HUAWEI"), ("product", product), ("idVendor", "12d1"), ("idProduct", "14dc")):
            open(f"{usb}/{k}", "w").write(v + "\n")
        if control:
            os.makedirs(f"{usb}/if/usbmisc/{control}")

    os.makedirs(f"{work}/sys/class/net/lo")
    assert sp.run([program, "first", f"{work}/sys"], capture_output=True).returncode == 1
    device("eth0", "mtk_soc_eth")
    device("wwan0", "qmi_wwan", "cdc-wdm0")
    device("wwan1", "cdc_mbim", "cdc-wdm1", 'A "B"')
    first = lambda: sp.run([program, "first", f"{work}/sys"], capture_output=True, text=True, check=True).stdout
    assert first() == "mbim wwan1 /dev/cdc-wdm1\n"
    device("eth2", "cdc_ether")
    assert first() == "net eth2\n"
    found = json.loads(sp.run([program, "detect", f"{work}/sys"], capture_output=True, check=True).stdout)
    assert [(f["kind"], f["device"]) for f in found] == [("net", "eth2"), ("unknown", "wwan0"), ("mbim", "wwan1")]
    assert found[2]["name"] == 'HUAWEI A "B"' and found[0]["id"] == "12d1:14dc"
print("ok mobile-net")
