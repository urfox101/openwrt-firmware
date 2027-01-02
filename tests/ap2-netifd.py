"""Boot netifd from a finished mtwifi FIT in an isolated CI network namespace."""
import json
from hashlib import sha256
import os
from pathlib import Path
import shutil
import signal
import socket
import stat
import subprocess as sp
import sys
import tarfile
import tempfile
import time

IMAGE = "6b7c71ef36eca5eb3df9c3498e9f4d6b73bde649befa5fcab22bd9f3c38392a2"
ORIGINAL = "9601c500d498103eb3b22010fd6fba0885840f10f32d8c8db7f05911e4aedeb9"
IMMORTAL = "aa245937f23c63206cb11567436da7e33ef4640bfdfe0b5873ff99d2531ea106"


def eof_fix(data):
    # Recreate the working image's loader, matching its exact digest.
    assert sha256(data).hexdigest() == ORIGINAL
    data = data.replace(b'while (!f.error()) {\n\t\t\tlet data = trim(f.read("line"));',
                        b'while (true) {\n\t\t\tlet data = f.read("line");\n'
                        b'\t\t\tif (data == null || data == "")\n\t\t\t\tbreak;\n')
    data = data.replace(b'data = json(data);', b'data = json(trim(data));')
    assert sha256(data).hexdigest() == IMMORTAL
    return data


def case(source, root, *, archived=None, rpc=False):
    shutil.copytree(source, root, symlinks=True,
                    ignore=lambda path, _: ["dev"] if Path(path) == source else [])
    script = root / "lib/netifd/wireless/mtwifi.sh"
    loader = root / "lib/netifd/utils.uc"
    if archived is not None:
        fix_eof, executable = archived
        assert stat.S_IMODE(script.stat().st_mode) == 0o644
        assert sha256(loader.read_bytes()).hexdigest() == ORIGINAL
        if executable:
            script.chmod(0o755)
        if fix_eof:
            loader.write_bytes(eof_fix(loader.read_bytes()))
        print(f"CASE eof={fix_eof} executable={executable}", flush=True)
    else:
        # Never repair the scripts in a candidate image.
        assert sha256(loader.read_bytes()).hexdigest() == IMMORTAL, "unexpected netifd loader"
        for path in (script, root / "lib/wifi/mtwifi.sh", root / "lib/wifi/mtwifi.uc"):
            mode = stat.S_IMODE(path.stat().st_mode)
            print(path.relative_to(root), oct(mode))
            assert mode == 0o755, path
    # No hardware, no saved settings, no physical links.
    (root / "etc/config/network").write_text(
        "config interface 'lan'\n\toption proto 'none'\n\toption device 'lo'\n")
    (root / "etc/config/wireless").write_text("")
    for d in ["tmp/run/ubus", "tmp/state", "tmp/lock", "tmp/resolv.conf.d", "dev"]:
        (root / d).mkdir(exist_ok=True, parents=True)
    for d, minor in [("null", 3), ("zero", 5), ("urandom", 9), ("random", 8)]:
        path = root / "dev" / d
        if not path.exists():
            os.mknod(path, stat.S_IFCHR | 0o666, os.makedev(1, minor))
    (root / "probe.uc").write_text(
        "import { handler_load } from '/lib/netifd/utils.uc';\n"
        "handler_load('/lib/netifd/wireless', (s, d) => { print(d.name + '\\n'); });\n"
        "print('DONE\\n');\n")
    cmd = ["chroot", str(root)]
    sp.run(cmd + ["/bin/busybox", "true"], check=True, timeout=5)
    children = []

    def start(*args):
        p = sp.Popen(cmd + list(args), start_new_session=True)
        children.append(p)
        return p

    try:
        bus = start("/sbin/ubusd")
        for _ in range(60):
            if (root / "tmp/run/ubus/ubus.sock").is_socket():
                break
            time.sleep(0.05)
        assert bus.poll() is None and (root / "tmp/run/ubus/ubus.sock").is_socket()
        daemon = start("/sbin/netifd", "-S")
        time.sleep(4)
        ticks = Path(f"/proc/{daemon.pid}/stat").read_text().split()
        cpu = (int(ticks[13]) + int(ticks[14])) / os.sysconf("SC_CLK_TCK")
        objects = sp.check_output(cmd + ["/bin/ubus", "list"], text=True, timeout=5).splitlines()
        lan = "network.interface.lan" in objects
        wireless = "network.wireless" in objects
        print(f"DAEMON alive={daemon.poll() is None} cpu_s={cpu:.2f} lan={lan} wireless={wireless}")
        print("OBJECTS", objects)
        if archived is None:
            assert daemon.poll() is None and lan and wireless, "netifd startup failed"
        # Run the RPC gate natively. Under qemu-user the daemon
        # can block in recvmsg even after the ubus objects are registered.
        if rpc:
            for limit in (5, 5):
                started = time.monotonic()
                try:
                    status = json.loads(sp.check_output(
                        cmd + ["/bin/ubus", "-t", str(limit), "call",
                               "network.interface.lan", "status", "{}"],
                        stdin=sp.DEVNULL, timeout=limit + 1))
                except (sp.SubprocessError, ValueError):
                    for p in (bus, daemon):
                        if p.poll() is None:
                            proc = Path(f"/proc/{p.pid}")
                            print(p.pid, "waiting in", (proc / "wchan").read_text(),
                                  "syscall", (proc / "syscall").read_text().split()[0])
                    raise
                assert isinstance(status.get("up"), bool), status
                print(f"LAN status RPC answered in {time.monotonic() - started:.3f}s")
        try:
            probe = sp.run(cmd + ["/usr/bin/ucode", "/probe.uc"], timeout=5,
                           stdout=sp.PIPE, text=True)
            names = probe.stdout.splitlines()
            print("HANDLERS", names, "exit", probe.returncode)
            if archived is None:
                probe.check_returncode()
                assert "mac80211" in names and names[-1] == "DONE", names
        except sp.TimeoutExpired:
            print("HANDLERS timed out")
            names = []
        return lan, wireless, "mtwifi" in names, "DONE" in names
    finally:
        for p in reversed(children):
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGKILL)
            p.wait()


def main():
    if not __debug__:
        raise RuntimeError("Run without -O")
    assert sys.argv[2:] in ([], ["--archived"], ["--qemu"])
    archive = sys.argv[2:] == ["--archived"]
    native = not sys.argv[2:]
    assert os.getpid() == 1 and os.uname().machine == ("aarch64" if native else "x86_64")
    print("RUNNER", os.uname().machine, "native LAN RPC" if native else "QEMU registration")
    assert [name for _, name in socket.if_nameindex()] == ["lo"]
    image, = Path(sys.argv[1]).glob("*-sysupgrade.[ib]*")
    digest = sha256(image.read_bytes()).hexdigest()
    print("IMAGE", image, digest)
    if archive:
        assert digest == IMAGE
    else:
        manifest, = image.parent.glob("*.manifest")
        pkgs = dict(line.split(" - ", 1) for line in manifest.read_text().splitlines())
        print("PACKAGES", pkgs["netifd"], pkgs["mtwifi-cfg-ucode"])
        assert pkgs["netifd"].endswith("-r102") and pkgs["mtwifi-cfg-ucode"] == "3-r3"
    with tempfile.TemporaryDirectory() as work:
        if image.suffix == ".bin":  # a tar archive with the root file system as one of its files
            root = Path(work) / "squashfs"
            with tarfile.open(image) as tar:
                member, = (m for m in tar.getmembers() if m.name.endswith("/root"))
                root.write_bytes(tar.extractfile(member).read())
            image, offset = root, 0
        else:
            offset = int(sp.check_output(["fdtget", "-t", "u", image, "/images/rootfs-1", "data-position"]))
        src = Path(work) / "root"
        sp.run(["unsquashfs", "-no-progress", "-offset", str(offset), "-d", src, image], check=True)
        if not archive:
            result = case(src, Path(work) / "candidate", rpc=native)
            assert all(result), result
            print("PASS", "native netifd RPC" if native else "QEMU registration", "and wireless handlers", digest)
            return
        results = {}
        for eof, mode in [(False, False), (False, True), (True, False), (True, True)]:
            results[eof, mode] = case(src, Path(work) / f"case-{eof}-{mode}", archived=(eof, mode))
        print("RESULTS (EOF fix, executable) => (LAN, wireless, mtwifi, finished)", results)
        assert all(results[True, True]), "combined control did not start correctly"


if __name__ == "__main__":
    main()
