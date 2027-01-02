#!/usr/bin/env python3
"""What the server tells the console app (src/diag.c), against a stand-in console under $DIAG_ROOT.

  - /__eboot: the game's eboot.bin in parts, the end of the file, a title that isn't there, no path outside the game
  - a crash, then a start that works (a report of 2026-12-02): the report made after it still carries the crash record,
    also when the server was started again in between. The app's own report.js does the collecting.
  - a game in /mnt/sandbox/<title>_001 (a report of 2026-11-16): its version, files and eboot are found there

usage: python3 -I test/diag_test.py build/bond-server-host
"""
import base64
import hashlib
import http.client
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
NODE = os.environ.get("NODE") or shutil.which("node") or "/opt/homebrew/bin/node"
GAME, OTHER, ODD, M2 = "PPSA11386", "PPSA11387", "PPSA02124", "PPSA11388"
PART_MAX = 768 * 1024


passed = 0


def check(cond, what):
    global passed
    if not cond:
        raise AssertionError(what)
    passed += 1
    print(f"  ok  {what}")


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Server:
    def __init__(self, binary, data_dir, port):
        self.binary, self.port, self.proc = binary, port, None
        self.config = os.path.join(data_dir, "config.ini")
        with open(self.config, "w") as f:
            f.write(f"port = {port}\nbind = 127.0.0.1\ndata_dir = {data_dir}\npatch = false\nlog_level = debug\n")

    def start(self):
        self.proc = subprocess.Popen([self.binary, self.config], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                if self.request("GET", "/healthz")[0] == 200:
                    return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("server did not start")

    def stop(self):
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            self.proc.wait(5)

    def request(self, method, path):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        c.request(method, path)
        r = c.getresponse()
        raw = r.read()
        c.close()
        return r.status, json.loads(raw) if raw and "json" in (r.getheader("Content-Type") or "") else raw


def put(root, path, data):
    p = root + path
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p + ".new", "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())
    os.replace(p + ".new", p)


def kernel_block(pid):
    return (f"# A user thread receives a fatal signal\n#\n# signal: 10 (SIGBUS)\n# thread ID: 100200\n# proc ID: {pid}\n"
            f"# proc name: eboot.bin\n#\n# registers:\n# rip: 0000000002964470\n"
            f"<118>[SceSysCore] App Crash : PID=0x{pid:x}, title={GAME}\n")


def main(binary):
    root = tempfile.mkdtemp(prefix="bond-diag-root-")
    data = tempfile.mkdtemp(prefix="bond-diag-data-")
    os.environ["DIAG_ROOT"] = root
    app0 = f"/mnt/sandbox/{GAME}_000/app0"
    eboot, moved = os.urandom(2_000_003), os.urandom(5000)
    put(root, app0 + "/eboot.bin", eboot)
    put(root, app0 + "/sce_sys/param.json", json.dumps({"contentId": f"EP3969-{GAME}_00-007FIRSTLIGHT000", "contentVersion": "01.041.000", "titleId": GAME}))
    put(root, f"/user/app/{OTHER}/mount.lnk", "/data/homebrew/007 First Light\n")
    put(root, "/data/homebrew/007 First Light/eboot.bin", moved)
    put(root, f"/user/app/{ODD}/mount.lnk", "/data/homebrew/../../secret\n")
    put(root, "/secret/eboot.bin", b"not the game's")
    put(root, f"/mnt/ext1/user/app/{M2}/mount.lnk", "/mnt/ext1/homebrew/007")
    put(root, "/mnt/ext1/homebrew/007/eboot.bin", moved[::-1])
    put(root, "/msgbuf.txt", "")
    srv = Server(binary, data, free_port())

    def part(title, **q):
        c = http.client.HTTPConnection("127.0.0.1", srv.port, timeout=10)
        c.request("GET", f"/__eboot?title={title}" + "".join(f"&{k}={v}" for k, v in q.items()))
        r = c.getresponse()
        body, size = r.read(), r.getheader("X-File-Size")
        c.close()
        return r.status, base64.b64decode(body, validate=True) if r.status == 200 else body, size

    def game(pid, title=GAME):
        if pid:
            put(root, "/sim/game.json", json.dumps({"title": title, "pid": pid, "phases": [f"patching pid {pid}"]}))
        else:
            os.unlink(root + "/sim/game.json")

    def status(cond, what):
        end = time.time() + 8
        while time.time() < end:
            s = srv.request("GET", "/__status")[1]
            if cond(s):
                return s
            time.sleep(0.1)
        raise AssertionError(f"never: {what}; game {s.get('game')}, lastCrash {s.get('lastCrash')}")

    def report():
        r = subprocess.run([NODE, os.path.join(HERE, "report_test.mjs"), str(srv.port)], capture_output=True, text=True, timeout=30)
        if r.returncode:
            raise AssertionError(r.stderr[-1500:])
        return json.loads(r.stdout)

    try:
        srv.start()
        print("the game's eboot.bin")
        got, answers = b"", []
        while len(got) < len(eboot):
            st, b, size = part(GAME, offset=len(got))
            answers.append((st, size, len(b)))
            if st != 200 or not b:
                break
            got += b
        check(got == eboot, "read in parts, byte for byte")
        check([a[2] for a in answers] == [PART_MAX, PART_MAX, len(eboot) - 2 * PART_MAX] and {a[:2] for a in answers} == {(200, str(len(eboot)))},
              "768 KiB a part at most, each with the file's size")
        check(all(part(GAME, offset=o, bytes=n)[:2] == (200, eboot[o:o + n]) for o, n in ((0, 1), (1, 2), (7, 3), (786431, 4))), "small parts at odd offsets")
        check(part(GAME, offset=len(eboot) - 5, bytes=100)[1] == eboot[-5:], "a part past the end stops at the end")
        check(part(GAME, offset=len(eboot))[:2] == (200, b""), "nothing at the end")
        check(part(GAME, offset=len(eboot) + 1)[0] == 416 and part(GAME, offset=-1)[0] == 416, "an offset outside the file is refused")
        check(len(part(GAME, bytes=1 << 40)[1]) == PART_MAX and len(part(GAME, bytes=-3)[1]) == PART_MAX, "an odd size gives a normal part")
        check(part(OTHER)[1] == moved, "a game that isn't running is read from the folder in its mount.lnk")
        check(part(M2)[1] == moved[::-1], "also when it is installed on the M.2 drive")
        check(part(ODD)[0] == 404, "a mount.lnk that leads out of its folder is not followed")
        check(part("PPSA99999")[0] == 404, "a title that isn't there")
        check({part(t)[0] for t in ("", "../secret", "ppsa11386", "PPSA11386_000", "PPSA1138%2F", "..%2F..%2Fsecret")} == {400}, "only a title id is taken")
        check(srv.request("GET", "/__file?name=../secret/eboot.bin")[0] == 400, "no file outside the data folder either")

        print("a crash, then a start that works")
        check(srv.request("GET", "/__status")[1].get("lastCrash", 0) is None, "no crash yet: none is named")
        check("crash.txt" not in report()["items"], "and the report has no crash record")
        game(183)
        status(lambda s: s["game"] and s["game"]["running"], "the game runs")
        put(root, "/msgbuf.txt", kernel_block(183))
        game(None)
        s = status(lambda s: s["game"]["crashed"], "the crash is seen")
        record = s["game"]["crashFile"]
        check(record.startswith(f"crashes/{GAME}-") and s["lastCrash"]["file"] == record and s["lastCrash"]["title"] == GAME, "the crash record is named")
        check(abs(time.time() - time.mktime(time.strptime(s["lastCrash"]["at"], "%Y-%m-%dT%H:%M:%SZ")) + time.timezone) < 30, "with its time")
        game(184)
        s = status(lambda s: s["game"]["pid"] == 184 and s["game"]["running"], "the second start runs")
        check(s["game"]["crashFile"] == "" and not s["game"]["crashed"], "the second start has no crash of its own")
        rep = report()
        check("signal: 10 (SIGBUS)" in rep["logs"].get("crash.txt", "") and "pid 183" in rep["logs"]["crash.txt"], "the report made then carries the first one's record")
        check("crashed; the kernel's lines are in " + record in rep["logs"]["server.log"], "and the log names it")
        srv.stop()
        os.unlink(root + "/sim/game.json")
        srv.start()
        s = srv.request("GET", "/__status")[1]
        check(s["game"] is None and s["lastCrash"]["file"] == record, "it is still named after the server was started again")
        check("signal: 10 (SIGBUS)" in report()["logs"].get("crash.txt", ""), "and still in the report")

        print("a game that runs in _001")
        param = json.dumps({"contentId": f"UP3969-{OTHER}_00-007FIRSTLIGHT000", "contentVersion": "01.017.000", "titleId": OTHER})
        os.makedirs(f"{root}/mnt/sandbox/{OTHER}_000/app0")   # left over, nothing in it
        for name in (f"{OTHER}_01", f"{OTHER}_0001", f"{OTHER}_abc", f"{OTHER}-001"):
            put(root, f"/mnt/sandbox/{name}/app0/eboot.bin", b"not a sandbox of the game")
        right = f"/mnt/sandbox/{OTHER}_001/app0"
        put(root, right + "/eboot.bin", eboot[::-1])
        put(root, right + "/sce_sys/param.json", param)
        put(root, f"/mnt/sandbox/{OTHER}_002/app0/eboot.bin", b"a later one")
        game(185, OTHER)
        info = status(lambda s: s["game"] and s["game"]["title"] == OTHER and s["game"].get("info"), "the game's files are read")["game"]["info"]
        check(info["param"] == right + "/sce_sys/param.json" and info["contentVersion"] == "01.017.000" and info["region"] == "US", "its version and region")
        check((info["paths"]["app0"] or {}).get("path") == right and sorted(info["app0"]) == ["eboot.bin", "sce_sys"], "its folder and what is in it")
        check(info["eboot"].get("path") == right + "/eboot.bin" and info["eboot"].get("sha256") == hashlib.sha256(eboot[::-1]).hexdigest(), "its eboot")
        check(part(OTHER, bytes=64)[1] == eboot[::-1][:64], "/__eboot reads that one, before the folder in mount.lnk")
        check(right in report()["logs"]["game-files.txt"] and "01.017.000" in report()["logs"]["game-files.txt"], "and the report has its param.json")

        put(data, f"/crashes/{ODD}-20990101-010203.txt", "a newer one of another title\n")
        put(data, "/crashes/zzzz.txt", "not a record")
        put(data, "/crashes/PPSA11386-20990101-010204.txt.new.tmp", "not a record")
        last = srv.request("GET", "/__status")[1]["lastCrash"]
        check(last == {"file": f"crashes/{ODD}-20990101-010203.txt", "title": ODD, "at": "2099-01-01T01:02:03Z"}, "the newest counts, whatever its title")
    finally:
        srv.stop()
    shutil.rmtree(root)
    shutil.rmtree(data)
    print(f"\n{passed} checks passed")


if __name__ == "__main__":
    main(sys.argv[1])
