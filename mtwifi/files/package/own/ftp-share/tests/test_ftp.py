"""Usage (as root): test_ftp.py <ftp-share>. Talks to the real server with ftplib."""
import ftplib, io, os, socket, subprocess as sp, sys, tempfile, time

program = os.path.abspath(sys.argv[1])
PORT = 2121


def refused(call, code):
    try:
        call()
    except ftplib.all_errors as e:
        assert str(e).startswith(code), e
        return
    raise AssertionError(f"accepted, expected {code}")


with tempfile.TemporaryDirectory() as work:
    root, secret = f"{work}/disks", f"{work}/password"
    os.makedirs(f"{root}/sda1/電影")
    open(f"{work}/outside", "w").write("secret")
    os.symlink(f"{work}/outside", f"{root}/sda1/link")
    os.symlink("/etc", f"{root}/sda1/etc")
    with open(secret + ".new", "w") as f:
        f.write("short\n")
    assert sp.run([program, "passwd", secret], stderr=sp.DEVNULL).returncode == 1 and not os.path.exists(secret)
    with open(secret + ".new", "w") as f:
        f.write("correct horse 1\n")
    sp.run([program, "passwd", secret], check=True)
    assert not os.path.exists(secret + ".new") and os.stat(secret).st_mode & 0o777 == 0o600
    assert "horse" not in open(secret).read()

    def start(*more):
        p = sp.Popen([program, "serve", "--root", root, "--user", "usb", "--password-file", secret, "--port", str(PORT), *more])
        for _ in range(50):
            try:
                socket.create_connection(("127.0.0.1", PORT), 1).close()
                return p
            except OSError:
                time.sleep(0.1)
        raise AssertionError("does not listen")

    def client(password="correct horse 1", host="127.0.0.1"):
        f = ftplib.FTP(timeout=10, encoding="utf-8")
        f.connect(host, PORT)
        f.login("usb", password)
        return f

    server = start()
    try:
        refused(lambda: client("wrong password"), "530")
        f = ftplib.FTP(timeout=10)
        f.connect("127.0.0.1", PORT)
        refused(lambda: f.sendcmd("PWD"), "530")
        refused(lambda: f.sendcmd("PASV"), "530")
        f.close()

        f = client()
        assert f.pwd() == "/"
        assert f.nlst() == ["sda1"]
        f.cwd("sda1")
        data = os.urandom(3_000_000)
        f.storbinary("STOR 電影/片.bin", io.BytesIO(data))
        assert open(f"{root}/sda1/電影/片.bin", "rb").read() == data
        assert f.size("電影/片.bin") == len(data)
        got = io.BytesIO()
        f.retrbinary("RETR 電影/片.bin", got.write)
        assert got.getvalue() == data
        got = io.BytesIO()
        f.retrbinary("RETR 電影/片.bin", got.write, rest=2_999_990)
        assert got.getvalue() == data[-10:]
        f.storbinary("STOR 電影/片.bin", io.BytesIO(b"end"), rest=5)
        assert open(f"{root}/sda1/電影/片.bin", "rb").read() == data[:5] + b"end"
        f.storbinary("APPE 電影/片.bin", io.BytesIO(b"!"))
        assert f.size("電影/片.bin") == 9
        names = dict(f.mlsd("電影"))
        assert names["片.bin"]["type"] == "file" and names["片.bin"]["size"] == "9"
        lines = []
        f.retrlines("LIST -la", lines.append)
        assert any(x.startswith("drwx") and x.endswith(" 電影") for x in lines), lines

        # nothing outside of the disks, neither with ".." nor through links
        f.cwd("/../../../..")
        assert f.pwd() == "/"
        for path in ("/sda1/link", "/sda1/etc/passwd", "/../outside", "/etc/passwd"):
            refused(lambda: f.retrbinary(f"RETR {path}", bytes), "550")
        refused(lambda: f.sendcmd("PORT 127,0,0,1,0,80"), "502")

        assert f.mkd("/sda1/new") == "/sda1/new"
        f.rename("/sda1/new", "/sda1/old")
        f.rmd("/sda1/old")
        f.delete("/sda1/電影/片.bin")
        refused(lambda: f.delete("/sda1/電影/片.bin"), "550")
        f.sendcmd("TYPE I")
        assert f.sendcmd("NOOP").startswith("200")
        f.quit()

        f = client(host="::1")
        assert f.nlst() == ["sda1"]
        f.quit()
    finally:
        server.terminate()
        assert server.wait(5) == 0

    server = start("--read-only")
    try:
        f = client()
        refused(lambda: f.storbinary("STOR sda1/x", io.BytesIO(b"x")), "550")
        refused(lambda: f.mkd("sda1/x"), "550")
        f.quit()
    finally:
        server.terminate()
        assert server.wait(5) == 0
print("ok ftp-share")
