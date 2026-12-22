#!/usr/bin/env python3
"""Friday OS automated tests (make test).

Boots build/friday.img headless in QEMU, types commands into the Terminal through the QEMU monitor, mirrors the
Terminal output to the serial port (`serial on`) and checks the text. Runs the kernel self-test (`selftest`) and a few
Linux programs (tests/linux/*.c, prebuilt into disk/BIN) that exercise fork/COW, demand paging, mmap, threads, jobs.

Needs: qemu-system-x86_64, OVMF, mtools. Usage: python3 tests/run_tests.py [--keep] [name ...]
Exit code 0 = everything passed.
"""
import os, re, shutil, socket, subprocess, sys, tempfile, time, urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMG = os.path.join(ROOT, "build", "friday.img")
OFFSET = 1048576
CODE = next((p for p in ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/ovmf/OVMF.fd") if os.path.exists(p)), None)
VARS = next((p for p in ("/usr/share/OVMF/OVMF_VARS_4M.fd", "/usr/share/OVMF/OVMF_VARS.fd") if os.path.exists(p)), None)

KEYS = {'|': 'shift-backslash', '$': 'shift-4', '&': 'shift-7', '%': 'shift-5', ';': 'semicolon', "'": 'apostrophe', '=': 'equal',
        '(': 'shift-9', ')': 'shift-0', ':': 'shift-semicolon', '+': 'shift-equal', '*': 'shift-8', '/': 'slash', '.': 'dot',
        ',': 'comma', '>': 'shift-dot', '"': 'shift-apostrophe', '^': 'shift-6', ' ': 'spc', '-': 'minus', '_': 'shift-minus'}

def make_test_pki(tmp):
    """CA + RSA leaf + EC leaf (SAN DNS:10.0.2.2) + a leaf for another name, all short-lived"""
    d = os.path.join(tmp, "pki"); os.makedirs(d)
    def sh(*a): subprocess.run(a, cwd=d, check=True, capture_output=True)
    sh("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-subj", "/CN=FridayTestCA", "-days", "2",
       "-addext", "basicConstraints=critical,CA:TRUE", "-addext", "keyUsage=critical,keyCertSign,cRLSign")
    def leaf(name, keyargs, san):
        if keyargs[0] == "ec": sh("openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout", "-out", name + ".key")
        else: sh("openssl", "genrsa", "-out", name + ".key", "2048")
        sh("openssl", "req", "-new", "-key", name + ".key", "-out", name + ".csr", "-subj", "/CN=" + san)
        open(d + "/" + name + ".ext", "w").write(f"subjectAltName=DNS:{san}\nbasicConstraints=CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n")
        sh("openssl", "x509", "-req", "-in", name + ".csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-out", name + ".pem", "-days", "2", "-extfile", name + ".ext")
    leaf("rsa", ["rsa"], "10.0.2.2"); leaf("ec", ["ec"], "10.0.2.2"); leaf("other", ["rsa"], "example.org")
    return d

class Vm:
    def __init__(self, tmp):
        self.tmp = tmp
        img = os.path.join(tmp, "test.img"); self.p_img = img
        shutil.copy(IMG, img)
        cfg = os.path.join(tmp, "SYSTEM.CFG")
        open(cfg, "w").write("setup=1\n")                    # skip the first-boot wizard
        subprocess.run(["mcopy", "-o", "-i", f"{img}@@{OFFSET}", cfg, "::/SYSTEM.CFG"], check=True)
        self.pki = make_test_pki(tmp)                         # private CA appended to the guest trust store (/CA.PEM)
        ca = os.path.join(tmp, "CA.PEM")
        open(ca, "wb").write(open(os.path.join(ROOT, "disk", "CA.PEM"), "rb").read() + b"\n" + open(self.pki + "/ca.pem", "rb").read())
        subprocess.run(["mcopy", "-o", "-i", f"{img}@@{OFFSET}", ca, "::/CA.PEM"], check=True)
        aicfg = os.path.join(tmp, "AI.CFG")                   # Friday AI points at the mock API of test_ai (host port 14466)
        open(aicfg, "w").write("host=10.0.2.2\npath=/v1/chat/completions\nmodel=mock-1\nkey=testkey\nextra=\"reasoning_effort\":\"none\"\nport=14466\ntls=1\n")
        subprocess.run(["mcopy", "-o", "-i", f"{img}@@{OFFSET}", aicfg, "::/AI.CFG"], check=True)
        crash = os.path.join(tmp, "CRASH.TXT")                # a saved panic report for the /crash command of Friday AI
        open(crash, "w").write("FRIDAY OS CRASH REPORT\nreason: Kernel stack overflow in thread 3 (marker-XYZ)\nrip=0xffffffff80012345\n")
        subprocess.run(["mcopy", "-o", "-i", f"{img}@@{OFFSET}", crash, "::/CRASH.TXT"], check=True)
        self.img2 = os.path.join(tmp, "disk2.img")            # second disk (bare FAT32) for the dls/dcat/dcp tests
        subprocess.run(["truncate", "-s", "64M", self.img2], check=True)
        subprocess.run(["mkfs.fat", "-F", "32", self.img2], check=True, capture_output=True)
        self.blob = os.path.join(tmp, "BIG.BIN"); open(self.blob, "wb").write(os.urandom(100000))
        note = os.path.join(tmp, "NOTE.TXT"); open(note, "w").write("hello from the second disk\n")
        subprocess.run(["mmd", "-i", self.img2, "::DOCS"], check=True)
        subprocess.run(["mcopy", "-i", self.img2, note, self.blob, "::/"], check=True)
        subprocess.run(["mcopy", "-i", self.img2, note, "::/DOCS/"], check=True)
        shutil.copy(VARS, os.path.join(tmp, "vars.fd"))
        self.serial = os.path.join(tmp, "serial.log")
        mon = os.path.join(tmp, "mon.sock")
        cmd = ["qemu-system-x86_64", "-machine", "q35", "-m", "512M", "-display", "none",
               "-drive", f"if=pflash,format=raw,readonly=on,file={CODE}", "-drive", f"if=pflash,format=raw,file={os.path.join(tmp, 'vars.fd')}",
               "-drive", f"format=raw,file={img}", "-drive", f"format=raw,file={self.img2}", "-nic", "user,model=e1000", "-serial", f"file:{self.serial}",
               "-monitor", f"unix:{mon},server,nowait"]
        probe = socket.socket(); probe.bind(("127.0.0.1", 0)); self.fwd = probe.getsockname()[1]; probe.close()   # free host port forwarded to guest port 8080
        cmd[cmd.index("user,model=e1000")] = f"user,model=e1000,hostfwd=tcp::{self.fwd}-:8080"
        self.com2 = os.path.join(tmp, "com2.sock")            # COM2 = the Friday voice bridge link (host side: tools/friday_bridge.py --unix)
        cmd += ["-serial", f"unix:{self.com2},server,nowait"]
        self.p = subprocess.Popen(cmd)
        for _ in range(100):
            if os.path.exists(mon): break
            time.sleep(0.1)
        self.s = socket.socket(socket.AF_UNIX); self.s.connect(mon); time.sleep(0.3); self.s.recv(65536)
        self.wait_for("mouse ready", 90)                      # boot messages appear on the serial port
        time.sleep(3)                                         # desktop + Terminal come up

    def log(self):
        try: return open(self.serial, errors="ignore").read().replace("\r", "")
        except OSError: return ""

    def wait_for(self, text, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if re.search(text, self.log()): return True
            time.sleep(0.5)
        return False

    def key(self, k):
        self.s.send((f"sendkey {k}\n").encode()); time.sleep(0.12); self.s.recv(65536)

    def type(self, text):
        for ch in text:
            if ch == "\n": self.key("ret")
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(KEYS.get(ch, ch))

    def run(self, cmd, done, timeout=60):
        """type a command, return the serial text produced until `done` (regex) shows up after it"""
        start = len(self.log())
        self.type(cmd + "\n")
        ok = self.wait_for(done, timeout) if start == 0 else self._wait_after(start, done, timeout)
        return ok, self.log()[start:]

    def _wait_after(self, start, done, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if re.search(done, self.log()[start:]): return True
            time.sleep(0.5)
        return False

    def close(self):
        self.p.terminate()
        try: self.p.wait(10)
        except subprocess.TimeoutExpired: self.p.kill()

# ---- test cases: (name, command, regex that marks the end of output, [substrings that must appear], timeout s) ----
PROMPT_DONE = r"\[exit \d+\]"
CASES = [
    ("selftest", "selftest", r"SELFTEST: \d+/\d+ passed", [], 60),
    ("mmap/munmap/mremap/sendfile (memlx)", "memlx", PROMPT_DONE, ["20 x 64MB mmap/munmap ok", "mremap ok", "sendfile 40 bytes"], 90),
    ("fork + copy-on-write (cowlx)", "cowlx", PROMPT_DONE,
        ["child: first half own=1, second half shared=1", "first half untouched=1, second half=1", "20 forks ok, parent still intact=1"], 90),
    ("demand paging (dpglx)", "dpglx", PROMPT_DONE,
        ["mmap 300 MB: ok", "zero-filled + kept: 1", "read() into untouched page:", "recursion 3 MB deep:", "malloc 40 MB heap: 7", "after hole: 99 98", "fork child exit 3"], 120),
    ("threads (thrlx)", "thrlx", PROMPT_DONE, ["counter=80000 (expect 80000)", "waiter woke"], 60),
    ("python", "python3 /BIN/HELLO.PY", PROMPT_DONE, ["Python 3.12", "sqrt(2) = 1.414214", "332833500"], 90),
    ("lua", "lua /BIN/FIB.LUA", PROMPT_DONE, ["fib(24) = 46368", "sorted: 2 5 8 11 14 16 19 22 25 28"], 60),
    ("/proc and sysinfo", "busybox cat /proc/meminfo", PROMPT_DONE, ["MemTotal:", "MemFree:"], 40),
    ("free (sysinfo syscall)", "busybox free", PROMPT_DONE, ["Mem:", "Swap:"], 40),
    ("epoll (eplx)", "eplx", PROMPT_DONE, ["idle=0", "ready=1 ev=1 data=abcd1234", "after_del=0", "eplx: PASS"], 40),
    ("epoll ET/ONESHOT + timed futex (epetx)", "epetx", PROMPT_DONE, ["et: first=1 ev=1 again=0 afterdrain=1", "oneshot: first=1 second=0 rearmed=1", "futex wait rel: r=-1 err=110 ok=1", "futex bitset mono: r=-1 ok=1", "futex bitset real: r=-1 ok=1", "futex past: ok=1", "epetx: PASS"], 60),
    ("AF_UNIX datagram/seqpacket boundaries (dgmx)", "dgmx", PROMPT_DONE, ["dgram: 2 a | 2 d | 1 z | -1 eagain=1 | back=4", "seqpacket: 2 a | 2 d | 1 z | -1 eagain=1 | back=4", "dgmx: PASS"], 40),
    ("AF_UNIX SCM_RIGHTS (scmx)", "scmx", PROMPT_DONE, ["pass: sent=1 tag=W newfd=1 wrote=2 read=2 'hi' eof=0", "child: tag=R got 'abc' n=3", "noctrl: r=1 flags_ctrunc=1", "scmx: PASS"], 40),
    ("AF_UNIX named datagram sockets (dgnx)", "dgnx", PROMPT_DONE, ["send=5,4 poll=0,1 recv=5 'hello' from=/DGC.SOCK len=12", "short=2 'cd' empty=-1 eagain=1", "reply=8 recv=8 're:hello' from=/DGS.SOCK", "unbound sender: recv=4 len=0", "connect=0 send=4 recv=4", "enoent=2 eprototype=91 refused=111 destaddr=107", "dgnx: done"], 40),
    ("nanosleep precision (nsl)", "nsl", PROMPT_DONE, ["ok=1"], 40),
    ("AF_UNIX named sockets (unplx)", "unplx", PROMPT_DONE, ["addrinuse=98 missing=2", "refused=111", "name=/UNP.SOCK len=12", "epoll=1 got=hello child=0 again=11 eof=0", "abstract=1 data=1", "filesock=1 unlink=0 afterunlink=2 rebind=1 exists=1", "unplx: done"], 40),
    ("socketpair (unxlx)", "unxlx", PROMPT_DONE, ["epoll=1 got=echo:ping", "eof=0 child=0", "send/recv=3 again=-1", "unxlx: done"], 40),
    ("python asyncio unix server", "python3 /BIN/AUN.PY", PROMPT_DONE, ["socket file: True", "asyncio unix: echo unix socket"], 90),
    ("python asyncio/socketpair", "python3 /BIN/AIO.PY", PROMPT_DONE, ["asyncio ok: 42"], 90),
    ("ps lists threads", "ps", r"KIND[\s\S]*kernel", ["ID  NAME", "STATE", "CPU(s)"], 30),
    ("peek: mapped kernel memory", "peek 0xffffffff80000000 16", r"ffffffff80000008 ", ["ffffffff80000000 ", "ffffffff80000008 "], 30),
    ("peek: unmapped address is refused", "peek 0x10 8", r"not mapped", ["10 is not mapped"], 30),
    ("peek: continues without address", "peek", r"ffffffff80000010 ", ["ffffffff80000010 "], 30),
    ("acpi tables (MADT, HPET)", "acpi", r"HPET at 0x[0-9a-f]+, \d+ fs/tick", ["processor(s) in MADT", "Local APIC: id 0, version 0x"], 30),
    ("python fine clock (HPET)", "python3 /BIN/CLK.PY", r"distinct True mono True", [], 90),
    ("second disk: disks + dls", "disks", r"SATA 1\s+64 MB", ["SATA 0", "(running from this one)"], 30),
    ("second disk: dls /DOCS and dcat", "dls 1 /DOCS", r"NOTE\.TXT\s+27", ["../"], 30),
    ("second disk: dcat", "dcat 1 /NOTE.TXT", r"hello from the second disk", [], 30),
    ("second disk: errors", "dls 7", r"no such disk", [], 30),
    ("job control", "sleep 2 &", r"Done \(exit 0\)  sleep", ["[1] "], 30),
]

def host_get(vm, path, timeout=40):
    return urllib.request.urlopen(f"http://127.0.0.1:{vm.fwd}{path}", timeout=timeout).read()

def test_server_sockets(vm):
    """srvlx listens on 8080 (listen/accept); the host connects through QEMU's port forward"""
    problems = []
    vm.type("srvlx\n")
    if not vm.wait_for("srvlx: listening on 8080", 30): return ["server did not start"]
    try:
        small = host_get(vm, "/")
        if b"hello from Friday OS" not in small: problems.append(f"unexpected reply {small[:40]!r}")
        big = host_get(vm, "/big")
        if big != bytes(ord("A") + (i * 7) % 26 for i in range(100000)): problems.append(f"100 KB response wrong ({len(big)} bytes)")
        host_get(vm, "/third")
    except Exception as e:
        problems.append(f"host request failed: {e}")
    if not vm.wait_for(r"srvlx: done", 30): problems.append("server did not finish 3 requests")
    return problems

def test_tls_suites(vm):
    """host `openssl s_server` offers exactly one cipher suite at a time; the guest must negotiate it (verification off: self-signed)"""
    import subprocess
    tmp = tempfile.mkdtemp(prefix="friday-tls-")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", tmp + "/k.pem", "-out", tmp + "/c.pem",
                    "-subj", "/CN=test", "-days", "2"], check=True, capture_output=True)
    open(tmp + "/www", "w").write("x")
    suites = [("TLS 1.3 ChaCha20-Poly1305", 14431, ["-tls1_3", "-ciphersuites", "TLS_CHACHA20_POLY1305_SHA256"]),
              ("TLS 1.3 AES-128-GCM", 14432, ["-tls1_3", "-ciphersuites", "TLS_AES_128_GCM_SHA256"]),
              ("TLS 1.2 ChaCha20-Poly1305", 14433, ["-tls1_2", "-cipher", "ECDHE-RSA-CHACHA20-POLY1305"]),
              ("TLS 1.3 AES-256-GCM", 14435, ["-tls1_3", "-ciphersuites", "TLS_AES_256_GCM_SHA384"]),
              ("TLS 1.2 AES-256-GCM", 14436, ["-tls1_2", "-cipher", "ECDHE-RSA-AES256-GCM-SHA384"]),
              ("TLS 1.2 AES-128-GCM", 14434, ["-tls1_2", "-cipher", "ECDHE-RSA-AES128-GCM-SHA256"]),
              ("TLS 1.3 HelloRetryRequest -> P-256, AES-128", 14437, ["-tls1_3", "-groups", "P-256", "-ciphersuites", "TLS_AES_128_GCM_SHA256"]),
              ("TLS 1.3 HelloRetryRequest -> P-256, AES-256 (SHA-384 transcript)", 14438, ["-tls1_3", "-groups", "P-256", "-ciphersuites", "TLS_AES_256_GCM_SHA384"]),
              ("TLS 1.3 HelloRetryRequest -> P-256, ChaCha20", 14439, ["-tls1_3", "-groups", "P-256", "-ciphersuites", "TLS_CHACHA20_POLY1305_SHA256"]),
              ("TLS 1.2 ECDHE with P-256 only", 14430, ["-tls1_2", "-groups", "P-256", "-cipher", "ECDHE-RSA-AES128-GCM-SHA256"])]
    problems = []
    vm.type("tlsverify off\n")
    for name, port, args in suites:
        srv = subprocess.Popen(["openssl", "s_server", "-accept", str(port), "-cert", tmp + "/c.pem", "-key", tmp + "/k.pem", "-www"] + args,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            time.sleep(1)
            ok, out = vm.run(f"wget https://10.0.2.2:{port}/", r"HTTP \d+, \d+ bytes|failed \(", 40)
            if not re.search(r"HTTP 200, \d+ bytes", out): problems.append(f"{name}: {out.strip()[-120:]!r}")
        finally:
            srv.kill()
    shutil.rmtree(tmp, ignore_errors=True)
    return problems

def test_tls_resume(vm):
    """TLS 1.3 session resumption: two connections to the same openssl s_server; the second must be accepted as a PSK resumption (binder checked by the server)"""
    import subprocess
    tmp = tempfile.mkdtemp(prefix="friday-tlsr-")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", tmp + "/k.pem", "-out", tmp + "/c.pem",
                    "-subj", "/CN=test", "-days", "2"], check=True, capture_output=True)
    problems = []
    vm.type("tlsverify off\n")
    for name, port, suite in [("AES-128/SHA-256", 14451, "TLS_AES_128_GCM_SHA256"), ("AES-256/SHA-384", 14452, "TLS_AES_256_GCM_SHA384"), ("ChaCha20", 14453, "TLS_CHACHA20_POLY1305_SHA256")]:
        log = open(tmp + f"/log{port}", "w")
        srv = subprocess.Popen(["openssl", "s_server", "-accept", str(port), "-cert", tmp + "/c.pem", "-key", tmp + "/k.pem", "-www", "-tls1_3", "-ciphersuites", suite, "-state"],
                               stdout=log, stderr=subprocess.STDOUT)
        try:
            time.sleep(1)
            for i in range(3):
                ok, out = vm.run(f"wget https://10.0.2.2:{port}/", r"HTTP \d+, \d+ bytes|failed \(", 40)
                if not re.search(r"HTTP 200, \d+ bytes", out): problems.append(f"{name} connect {i + 1}: {out.strip()[-100:]!r}")
            ok, out = vm.run("tlsinfo", r"last connection resumed: \w+", 20)
            m = re.search(r"resumed: (\d+), last connection resumed: (\w+)", out)
            if not m or int(m.group(1)) < 2 or m.group(2) != "yes": problems.append(f"{name}: tlsinfo says {out.strip()[-100:]!r}")
        finally:
            srv.kill(); log.close()
    shutil.rmtree(tmp, ignore_errors=True)
    return problems

def test_tls_verify(vm):
    """certificate verification ON against a private CA: RSA and ECDSA leaves, SHA-384 suites, and a wrong-name certificate that must be refused"""
    import subprocess
    cases = [("1.3 AES-256 + RSA cert", 14441, "rsa", ["-tls1_3", "-ciphersuites", "TLS_AES_256_GCM_SHA384"], True),
             ("1.3 ChaCha + ECDSA cert", 14442, "ec", ["-tls1_3", "-ciphersuites", "TLS_CHACHA20_POLY1305_SHA256"], True),
             ("1.2 AES-256 + RSA cert", 14443, "rsa", ["-tls1_2", "-cipher", "ECDHE-RSA-AES256-GCM-SHA384"], True),
             ("1.2 AES-256 + ECDSA cert", 14444, "ec", ["-tls1_2", "-cipher", "ECDHE-ECDSA-AES256-GCM-SHA384"], True),
             ("wrong site name is refused", 14445, "other", ["-tls1_3"], False)]
    problems = []
    vm.type("tlsverify on\n")
    for name, port, cert, args, good in cases:
        srv = subprocess.Popen(["openssl", "s_server", "-accept", str(port), "-cert", f"{vm.pki}/{cert}.pem", "-key", f"{vm.pki}/{cert}.key", "-www"] + args,
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            time.sleep(1)
            ok, out = vm.run(f"wget https://10.0.2.2:{port}/", r"HTTP \d+, \d+ bytes|failed \(", 40)
            got = bool(re.search(r"HTTP 200, \d+ bytes", out))
            if got != good: problems.append(f"{name}: {out.strip()[-140:]!r}")
        finally:
            srv.kill()
    return problems

def test_http_keepalive(vm):
    """HTTP/1.1 keep-alive: the host server counts TCP connections while the guest fetches several pages from it"""
    import http.server, threading
    conns = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def setup(self): conns.append(1); super().setup()
        def log_message(self, *a): pass
        def do_GET(self):
            if self.path == "/chunk":
                self.send_response(200); self.send_header("Transfer-Encoding", "chunked"); self.end_headers()
                for part in (b"hello ", b"chunked ", b"world"): self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
                self.wfile.write(b"0\r\n\r\n"); return
            body = b"page " + self.path.encode() + b" " + b"x" * 3000
            self.send_response(200); self.send_header("Content-Length", str(len(body)))
            if self.path == "/close": self.send_header("Connection", "close")
            self.end_headers(); self.wfile.write(body)
            if self.path == "/close": self.close_connection = True
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14455), H)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        res = {}
        for path in ("/a", "/b", "/chunk", "/close", "/a"):
            ok, out = vm.run(f"wget http://10.0.2.2:14455{path}", r"HTTP \d+, \d+ bytes|failed \(", 40)
            res[path + str(len(res))] = out
            if "HTTP 200" not in out: problems.append(f"{path}: {out.strip()[-100:]!r}")
        outs = list(res.values())
        if "kept-alive" in outs[0]: problems.append("first request cannot reuse a connection")
        if "kept-alive" not in outs[1]: problems.append("second request did not reuse the connection")
        if "hello chunked world" not in outs[2] or "kept-alive" not in outs[2]: problems.append(f"chunked reply: {outs[2].strip()[-100:]!r}")
        if "kept-alive" not in outs[3]: problems.append("/close request itself should still reuse the open connection")
        if "kept-alive" in outs[4]: problems.append("request after 'Connection: close' must open a new connection")
        if len(conns) != 2: problems.append(f"host saw {len(conns)} TCP connections, expected 2")
    finally:
        srv.shutdown()
    return problems

def test_python_http_server(vm):
    """Python's own http.server (socketserver + poll + threads) serving the FAT32 disk to the host"""
    vm.type("python3 -m http.server 8080 &\n")
    if not vm.wait_for("Serving HTTP on", 90): return ["http.server did not start"]
    try:
        page = host_get(vm, "/README.TXT", 60)
        return [] if b"Welcome to Friday OS" in page else [f"unexpected content {page[:40]!r}"]
    except Exception as e:
        return [f"host request failed: {e}"]

def test_second_disk_copy(vm):
    """dcp copies a 100 KB file from disk 1 to the system disk byte for byte; the system volume still works afterwards;
    while a Linux program runs the other disk is refused"""
    problems = []
    ok, out = vm.run("dcp 1 /BIG.BIN GOT.BIN", r"copied 100000 bytes to /GOT\.BIN|could not|no such|not found", 40)
    if "copied 100000 bytes" not in out: return ["dcp did not finish: " + out[-200:].replace("\n", " | ")]
    ok, out = vm.run("busybox cat /README.TXT", r"Welcome to Friday OS", 30)
    if not ok: problems.append("system disk not readable after visiting disk 1")
    vm.run("sleep 7 &", r"\[\d\] \d+", 10)
    ok, out = vm.run("dls 1", r"a program is running|DOCS/", 20)
    if "a program is running" not in out: problems.append("disk 1 was not refused while a program runs: " + out[-120:].replace("\n", " | "))
    time.sleep(8)                                          # let the background sleep finish
    got = os.path.join(vm.tmp, "GOT.BIN")
    r = subprocess.run(["mcopy", "-o", "-i", f"{vm.p_img}@@{OFFSET}", "::/GOT.BIN", got], capture_output=True)
    if r.returncode or open(got, "rb").read() != open(vm.blob, "rb").read(): problems.append("copied file differs from the original (checked on the host)")
    return problems

def test_idle(vm):
    """with nothing running the GUI thread must sleep in hlt (power saving): >= 85 % idle over a few quiet seconds"""
    vm.run("idle", r"CPU idle: \d+%", 30)
    time.sleep(5)
    ok, out = vm.run("idle", r"CPU idle: \d+%", 30)
    m = re.findall(r"CPU idle: (\d+)%", out)
    return [] if m and int(m[-1]) >= 85 else [f"idle only {m[-1] if m else '?'} %"]

def test_panics(_vm):
    """crash df (unusable stack -> double fault on its own IST stack) and crash pf must end in the panic screen text on the serial port, not in a silent reboot; each needs a fresh VM"""
    problems = []
    for cmd, want in [("crash df", "KERNEL PANIC: Double fault (vector 8)"), ("crash pf", "KERNEL PANIC: Page fault (vector 14)"), ("crash stack", "[guard page hit]"), ("crash bstack", "[guard page hit]"), ("crash nmistack", "Kernel stack overflow in the NMI handler stack"), ("crash canary", "Kernel stack canary overwritten in thread")]:
        tmp = tempfile.mkdtemp(prefix="friday-panic-")
        v = Vm(tmp)
        try:
            v.type("serial on\n"); v.wait_for("serial mirror on", 20)
            ok, out = v.run(cmd, re.escape(want), 30)
            if not ok: ok, out = v.run(cmd, re.escape(want), 30)
            if not ok: problems.append(f"{cmd}: no {want!r} on the serial port")
        finally:
            v.close(); shutil.rmtree(tmp, ignore_errors=True)
    tmp = tempfile.mkdtemp(prefix="friday-nmi-")                  # a real NMI (QEMU monitor `nmi`) must give the panic screen too (own IST stack)
    v = Vm(tmp)
    try:
        v.type("serial on\n"); v.wait_for("serial mirror on", 20)
        v.s.send(b"nmi\n"); time.sleep(0.5)
        if not v.wait_for(re.escape("KERNEL PANIC: Non-maskable interrupt (vector 2)"), 20): problems.append("monitor `nmi`: no NMI panic text on the serial port")
    finally:
        v.close(); shutil.rmtree(tmp, ignore_errors=True)
    tmp = tempfile.mkdtemp(prefix="friday-dbg-")                  # panic-screen debugger: D, then bt / regs / m RIP
    v = Vm(tmp)
    try:
        v.type("serial on\n"); v.wait_for("serial mirror on", 20)
        v.type("crash pf\n")
        if not v.wait_for("KERNEL PANIC: Page fault", 30): problems.append("debugger: no panic screen")
        else:
            time.sleep(1.5); v.key("d")
            if not v.wait_for("dbg> ", 10): problems.append("debugger: D gave no prompt")
            for k in ["r","e","g","s","ret"]: v.key(k); time.sleep(0.15)
            if not v.wait_for("rflags 0x", 10): problems.append("debugger: `regs` printed nothing")
            for k in ["b","t","ret"]: v.key(k); time.sleep(0.15)
            if not v.wait_for(r"#0 0x[0-9a-f]+ [A-Za-z_]\w+", 10): problems.append("debugger: `bt` frame #0 has no function name")
            for k in ["m","spc","0","x","1","spc","4","ret"]: v.key(k); time.sleep(0.15)
            if not v.wait_for("not mapped", 10): problems.append("debugger: `m 0x1 4` should say not mapped")
            n0 = len(v.log())
            for k in ["l","o","g","ret"]: v.key(k); time.sleep(0.15)
            time.sleep(2)
            if len(v.log()) - n0 < 40: problems.append("debugger: `log` printed (almost) nothing")
            for k in ["s","a","v","e","ret"]: v.key(k); time.sleep(0.15)
            if not v.wait_for("saved /CRASH.TXT", 15): problems.append("debugger: `save` did not report saved")
    finally:
        v.close(); shutil.rmtree(tmp, ignore_errors=True)
    return problems

def test_ai(vm):
    """Friday AI: Terminal `ai` posts JSON over verified HTTPS to a mock OpenAI-style API on the host; checks auth header, request JSON, conversation history, reply decoding"""
    import http.server, ssl, threading, json
    seen = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
            req = json.loads(body)
            seen.append((self.path, self.headers.get("Authorization"), self.headers.get("Content-Type"), req))
            last = req["messages"][-1]["content"]
            text = f"Mock reply to: {last} (msgs={len(req['messages'])}) it\u2019s \u201cfine\u201d \u00e9 \"quoted\"\nsecond line"
            out = json.dumps({"choices": [{"index": 0, "message": {"role": "assistant", "content": text}}]}).encode()
            self.send_response(200); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        vm.type("tlsverify on\n")
        ok, out = vm.run("ai hello there", r"second line", 60)
        if "Mock reply to: hello there (msgs=2)" not in out: problems.append(f"first answer missing: {out.strip()[-200:]!r}")
        if "it's \"fine\" ? \"quoted\"" not in out: problems.append(f"reply decoding wrong (unicode/escapes): {out.strip()[-200:]!r}")
        ok, out = vm.run("ai and again", r"second line", 60)
        if "(msgs=4)" not in out: problems.append(f"history not sent with the second question: {out.strip()[-200:]!r}")
        if not seen: problems.append("the mock server never saw a request")
        else:
            path, auth, ctype, req = seen[0]
            if path != "/v1/chat/completions": problems.append(f"wrong path {path}")
            if auth != "Bearer testkey": problems.append(f"wrong Authorization header {auth!r}")
            if ctype != "application/json": problems.append(f"wrong content type {ctype!r}")
            if req.get("model") != "mock-1" or req["messages"][0]["role"] != "system": problems.append(f"bad request JSON {str(req)[:120]!r}")
            if req.get("reasoning_effort") != "none" or req.get("max_tokens") != 2000: problems.append(f"extra field / max_tokens missing in request: {str(req)[:160]!r}")
    finally:
        srv.shutdown()
    return problems

def test_voice(vm):
    """Voice bridge: tools/friday_bridge.py talks to the guest over COM2. 'open files' = app command; a free question goes to Friday AI (mock API) and the answer comes back to the host as speech text"""
    import http.server, ssl, threading, json, subprocess
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            out = json.dumps({"choices": [{"message": {"content": "Voice answer to: " + req["messages"][-1]["content"]}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    bridge = os.path.join(ROOT, "tools", "friday_bridge.py")
    try:
        vm.type("tlsverify on\n")
        r = subprocess.run([sys.executable, bridge, "--unix", vm.com2, "--say", "hey Friday open the browser"], capture_output=True, text=True, timeout=30)
        if "command (1, 10)" not in r.stdout or "ack=b'\\x06',b'\\x06'" not in r.stdout: problems.append(f"app command not acknowledged: {r.stdout.strip()[-200:]!r} {r.stderr.strip()[-100:]!r}")
        if not vm.wait_for(r"friday: ok", 10): problems.append("guest did not log 'friday: ok'")
        r = subprocess.run([sys.executable, bridge, "--unix", vm.com2, "--say", "why is the sky blue", "--wait", "40"], capture_output=True, text=True, timeout=60)
        if "asked Friday AI" not in r.stdout: problems.append(f"question was not sent: {r.stdout.strip()[-200:]!r}")
        if "Friday: Voice answer to: why is the sky blue" not in r.stdout: problems.append(f"spoken answer did not come back to the host: {r.stdout.strip()[-200:]!r} {r.stderr.strip()[-100:]!r}")
    finally:
        srv.shutdown()
    return problems

def test_ai_files(vm):
    """Friday AI chat window: /crash sends the saved panic report, /file NAME question sends a file, both to the mock API (typed into the real window)"""
    import http.server, ssl, threading, json, subprocess
    seen = []
    mine = lambda: [x for x in seen if not x.startswith("tlsverify")]   # an earlier test may leave an AI window focused, then "tlsverify on" below is typed into it as a question: ignore that one
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            seen.append(req["messages"][-1]["content"])
            out = json.dumps({"choices": [{"message": {"content": "ok"}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        vm.type("tlsverify on\n")
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "friday_bridge.py"), "--unix", vm.com2, "--say", "open ai"], capture_output=True, timeout=30)
        time.sleep(2)
        vm.type("/crash\n")
        for _ in range(60):
            if mine(): break
            time.sleep(0.5)
        if not mine(): problems.append("/crash sent nothing to the API")
        elif "marker-XYZ" not in mine()[0] or "crash report of my own kernel" not in mine()[0]: problems.append(f"/crash request wrong: {mine()[0][:200]!r}")
        n = len(mine())
        time.sleep(3)
        vm.type("/file README.TXT what is this\n")
        for _ in range(60):
            if len(mine()) > n: break
            time.sleep(0.5)
        if len(mine()) <= n: problems.append("/file sent nothing to the API")
        elif "file README.TXT" not in mine()[n] or not mine()[n].rstrip().endswith("what is this"): problems.append(f"/file request wrong: {mine()[n][:120]!r} ... {mine()[n][-60:]!r}")
    finally:
        srv.shutdown()
    return problems

def test_notepad_ai(vm):
    """Notepad Ctrl+J: the selected text goes to Friday AI (mock API) wrapped in the editor instruction; runs last among the shared-VM cases because it leaves Notepad focused"""
    import http.server, ssl, threading, json, subprocess
    seen = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            seen.append(req["messages"][-1]["content"])
            out = json.dumps({"choices": [{"message": {"content": "Haiku answer"}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "friday_bridge.py"), "--unix", vm.com2, "--say", "open notepad"], capture_output=True, timeout=30)   # voice: opens it with focus even if an AI window of an earlier test is in front
        time.sleep(2)
        vm.type("write a haiku about notepads"); time.sleep(0.5)
        vm.key("ctrl-a"); vm.key("ctrl-j")
        for _ in range(40):
            if seen: break
            time.sleep(0.5)
        if not seen: problems.append("Ctrl+J sent nothing to the API")
        elif "plain-text editor" not in seen[0] or not seen[0].rstrip().endswith("write a haiku about notepads"): problems.append(f"bad prompt: {seen[0][:80]!r} ... {seen[0][-60:]!r}")
    finally:
        srv.shutdown()
    return problems

def test_code_ai(vm):
    """Code editor Ctrl+J: the text goes to Friday AI wrapped in the code-editor instruction (the stripping of ``` fences is checked by screenshot only)"""
    import http.server, ssl, threading, json, subprocess
    seen = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            seen.append(req["messages"][-1]["content"])
            out = json.dumps({"choices": [{"message": {"content": "```c\nint zzfn(void){return 7;}\n```"}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "friday_bridge.py"), "--unix", vm.com2, "--say", "open code"], capture_output=True, timeout=30)
        time.sleep(2)
        vm.type("// add two numbers"); time.sleep(0.5)
        vm.key("ctrl-a"); vm.key("ctrl-j")
        for _ in range(40):
            if seen: break
            time.sleep(0.5)
        if not seen: problems.append("Ctrl+J in Code sent nothing to the API")
        elif "code editor" not in seen[0] or not seen[0].rstrip().endswith("// add two numbers"): problems.append(f"bad prompt: {seen[0][:80]!r}")
    finally:
        srv.shutdown()
    return problems

def test_writer_ai(vm):
    """Writer Ctrl+J: the text goes to Friday AI wrapped in the word-processor instruction (insertion of the answer is checked by screenshot only)"""
    import http.server, ssl, threading, json, subprocess
    seen = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            seen.append(req["messages"][-1]["content"])
            out = json.dumps({"choices": [{"message": {"content": "```c\nint Writer answer\n```"}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "friday_bridge.py"), "--unix", vm.com2, "--say", "open writer"], capture_output=True, timeout=30)
        time.sleep(2)
        vm.type("tell me about writers"); time.sleep(0.5)
        vm.key("ctrl-a"); vm.key("ctrl-j")
        for _ in range(40):
            if seen: break
            time.sleep(0.5)
        if not seen: problems.append("Ctrl+J in Writer sent nothing to the API")
        elif "word processor" not in seen[0] or not seen[0].rstrip().endswith("tell me about writers"): problems.append(f"bad prompt: {seen[0][:80]!r}")
    finally:
        srv.shutdown()
    return problems

def test_ai_offline(_vm):
    """no API key (AI.CFG removed): Friday AI answers from the built-in offline helper: Friday OS knowledge, integer math, app opening; a text-editing request is refused politely"""
    problems = []
    tmp = tempfile.mkdtemp(prefix="friday-offai-")
    v = Vm(tmp)
    try:
        v.type("serial on\n"); v.wait_for("serial mirror on", 20)
        v.run("rm /AI.CFG", r"friday>", 15)
        for q, want in [("what commands are there", "[offline] Terminal commands"), ("what is 12 * 7 + 3", "= 87"), ("how to open paint", "Opening paint"),
                        ("my app crashed with a red screen", "panic screen"), ("tell me a joke about cats", "I only know Friday OS"),
                        ("hello", "Hi!"), ("shutdown kaise karu", "Power menu"), ("password bhul gaya", "LOCK.CFG"), ("madad chahiye", "Terminal commands"), ("excel jaisa app hai kya", "Sheets:")]:
            ok, out = v.run("ai " + q, re.escape(want), 30)
            if not ok: ok, out = v.run("ai " + q, re.escape(want), 30)
            if not ok: problems.append(f"ai {q!r}: no {want!r}")
    finally:
        v.close(); shutil.rmtree(tmp, ignore_errors=True)
    return problems

def test_slides_ai(vm):
    """Slides Ctrl+J: the slide title goes to Friday AI with the bullet-point instruction (the bullets landing on the slide are checked by screenshot only)"""
    import http.server, ssl, threading, json, subprocess
    seen = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            seen.append(req["messages"][-1]["content"])
            out = json.dumps({"choices": [{"message": {"content": "```c\nint - Cheap\n2. Clean\n* Free\n```"}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "friday_bridge.py"), "--unix", vm.com2, "--say", "open slides"], capture_output=True, timeout=30)
        time.sleep(2)
        vm.key("ret"); vm.type("Solar power"); time.sleep(0.5)
        vm.key("ctrl-j")
        for _ in range(40):
            if seen: break
            time.sleep(0.5)
        if not seen: problems.append("Ctrl+J in Slides sent nothing to the API")
        elif "presentation slide" not in seen[0] or not seen[0].rstrip().endswith("Solar power"): problems.append(f"bad prompt: {seen[0][:80]!r}")
    finally:
        srv.shutdown()
    return problems

def test_ai_offline(_vm):
    """no API key (AI.CFG removed): Friday AI answers from the built-in offline helper: Friday OS knowledge, integer math, app opening; a text-editing request is refused politely"""
    problems = []
    tmp = tempfile.mkdtemp(prefix="friday-offai-")
    v = Vm(tmp)
    try:
        v.type("serial on\n"); v.wait_for("serial mirror on", 20)
        v.run("rm /AI.CFG", r"friday>", 15)
        for q, want in [("what commands are there", "[offline] Terminal commands"), ("what is 12 * 7 + 3", "= 87"), ("how to open paint", "Opening paint"),
                        ("my app crashed with a red screen", "panic screen"), ("tell me a joke about cats", "I only know Friday OS"),
                        ("hello", "Hi!"), ("shutdown kaise karu", "Power menu"), ("password bhul gaya", "LOCK.CFG"), ("madad chahiye", "Terminal commands"), ("excel jaisa app hai kya", "Sheets:")]:
            ok, out = v.run("ai " + q, re.escape(want), 30)
            if not ok: ok, out = v.run("ai " + q, re.escape(want), 30)
            if not ok: problems.append(f"ai {q!r}: no {want!r}")
    finally:
        v.close(); shutil.rmtree(tmp, ignore_errors=True)
    return problems

def test_sheets_ai(vm):
    """Sheets Ctrl+J: the active cell text goes to Friday AI wrapped in the spreadsheet instruction (the answer landing in the cell below is checked by screenshot only)"""
    import http.server, ssl, threading, json, subprocess
    seen = []
    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))))
            seen.append(req["messages"][-1]["content"])
            out = json.dumps({"choices": [{"message": {"content": "```c\nint Paris\n```"}}]}).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(out))); self.end_headers(); self.wfile.write(out)
    srv = http.server.ThreadingHTTPServer(("0.0.0.0", 14466), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{vm.pki}/rsa.pem", f"{vm.pki}/rsa.key")
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    problems = []
    try:
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "friday_bridge.py"), "--unix", vm.com2, "--say", "open sheets"], capture_output=True, timeout=30)
        time.sleep(2)
        vm.type("capital of france"); time.sleep(0.5)
        vm.key("ctrl-j")
        for _ in range(40):
            if seen: break
            time.sleep(0.5)
        if not seen: problems.append("Ctrl+J in Sheets sent nothing to the API")
        elif "spreadsheet" not in seen[0] or not seen[0].rstrip().endswith("capital of france"): problems.append(f"bad prompt: {seen[0][:80]!r}")
    finally:
        srv.shutdown()
    return problems

def test_ai_offline(_vm):
    """no API key (AI.CFG removed): Friday AI answers from the built-in offline helper: Friday OS knowledge, integer math, app opening; a text-editing request is refused politely"""
    problems = []
    tmp = tempfile.mkdtemp(prefix="friday-offai-")
    v = Vm(tmp)
    try:
        v.type("serial on\n"); v.wait_for("serial mirror on", 20)
        v.run("rm /AI.CFG", r"friday>", 15)
        for q, want in [("what commands are there", "[offline] Terminal commands"), ("what is 12 * 7 + 3", "= 87"), ("how to open paint", "Opening paint"),
                        ("my app crashed with a red screen", "panic screen"), ("tell me a joke about cats", "I only know Friday OS"),
                        ("hello", "Hi!"), ("shutdown kaise karu", "Power menu"), ("password bhul gaya", "LOCK.CFG"), ("madad chahiye", "Terminal commands"), ("excel jaisa app hai kya", "Sheets:")]:
            ok, out = v.run("ai " + q, re.escape(want), 30)
            if not ok: ok, out = v.run("ai " + q, re.escape(want), 30)
            if not ok: problems.append(f"ai {q!r}: no {want!r}")
    finally:
        v.close(); shutil.rmtree(tmp, ignore_errors=True)
    return problems

def test_bridge_intents(vm):
    """tools/friday_bridge.py phrase routing (no VM needed): short app commands vs questions for the AI; 'open code' once played Ode to Joy because 'ode' matched inside 'code'"""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import friday_bridge as fb
    want = {"open code": ("cmd", (1, 15)), "open the code editor": ("cmd", (1, 15)), "open ai": ("cmd", (1, 17)), "hey Friday open the browser": ("cmd", (1, 10)),
            "play ode to joy": ("cmd", (9, 0)), "volume 40": ("cmd", (11, 40)), "close": ("cmd", (2, 0)), "notepad": ("cmd", (1, 5)),
            "what is a node in a linked list": ("ask", None), "why is the sky blue": ("ask", None), "explain how a scheduler works in an operating system": ("ask", None)}
    problems = []
    for text, (kind, it) in want.items():
        k, i, _ = fb.decide(text)
        if k != kind or (kind == "cmd" and i != it): problems.append(f"{text!r} -> {k} {i}, wanted {kind} {it}")
    return problems

def test_mouse_trace(vm):
    """Terminal `mouse trace`: the last pointer events with raw hardware numbers (to find the VirtualBox jump / teleport); `mouse clear` empties it"""
    problems = []
    vm.run("mouse clear", r"trace cleared", 15)
    for dx, dy in [(30, 10), (-20, 15), (40, -5)]:
        vm.s.send(f"mouse_move {dx} {dy}\n".encode()); time.sleep(0.4)
    ok, out = vm.run("mouse trace", r"last pointer events[\s\S]*friday>", 20)
    n = len(re.findall(r"PS/2 b0=0x[0-9a-f]{2} dx=-?\d+ dy=-?\d+ -> \d+,\d+", out))
    if n < 3: problems.append(f"mouse trace shows {n} PS/2 events, wanted >= 3: {out.strip()[-300:]!r}")
    return problems

def test_diag(vm):
    """Terminal `diag`: one screen with build id, mouse counters, USB, network and AI status (what to paste when reporting a problem from VirtualBox / a real PC)"""
    ok, out = vm.run("diag", r"AI: ", 20)
    problems = []
    for want in ("FRIDAY DIAG  build ", "PS/2 packets", "net: link up", "key set"):
        if want not in out: problems.append(f"diag output lacks {want!r}: {out.strip()[-300:]!r}")
    return problems

FUNC_CASES = [("idle CPU sleeps in hlt", test_idle),
              ("diag command: build id, mouse, USB, network, AI", test_diag),
              ("mouse trace: raw pointer events", test_mouse_trace),
              ("second disk: dcp copy, restore, busy refusal", test_second_disk_copy),
              ("HTTP keep-alive (connection count on the host)", test_http_keepalive),
              ("TLS cipher suites against host openssl", test_tls_suites),
              ("TLS 1.3 session resumption (PSK)", test_tls_resume),
              ("TLS verification on (private CA, RSA/ECDSA, SHA-384)", test_tls_verify),
              ("server sockets (listen/accept, 100 KB reply)", test_server_sockets),
              ("python http.server serves a file", test_python_http_server),
              ("voice bridge routing: commands vs questions", test_bridge_intents),
              ("Friday AI over HTTPS (mock API, history, reply decoding)", test_ai),
              ("voice bridge over COM2: app command + spoken question/answer", test_voice),
              ("Friday AI /crash and /file send disk files to the API", test_ai_files),
              ("Notepad Ctrl+J asks Friday AI about the selection", test_notepad_ai),
              ("Code Ctrl+J asks Friday AI (code-editor prompt)", test_code_ai),
              ("Friday AI offline helper (no key)", test_ai_offline),
              ("Writer Ctrl+J asks Friday AI (word-processor prompt)", test_writer_ai),
              ("Sheets Ctrl+J asks Friday AI (spreadsheet prompt)", test_sheets_ai),
              ("Slides Ctrl+J asks Friday AI (bullet prompt)", test_slides_ai),
              ("panic screen: crash df / pf / stack / bstack / nmistack / canary + NMI", test_panics)]

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not os.path.exists(IMG): sys.exit("build/friday.img missing: run `make image` first")
    if not CODE or not VARS: sys.exit("OVMF firmware not found (apt install ovmf)")
    tmp = tempfile.mkdtemp(prefix="friday-test-")
    vm = Vm(tmp)
    results = []
    try:
        vm.type("serial on\n"); vm.wait_for("serial mirror on", 20)
        for name, cmd, done, needles, timeout in CASES:
            if args and not any(a in name for a in args): continue
            ok, out = vm.run(cmd, done, timeout)
            if not ok and timeout <= 30: ok, out = vm.run(cmd, done, timeout)       # quick commands: the emulated keyboard sometimes drops a key, try once more
            problems = [] if ok else ["timeout waiting for end of output"]
            problems += [f"missing: {n!r}" for n in needles if n not in out]
            if name == "selftest":
                m = re.search(r"SELFTEST: (\d+)/(\d+) passed", out)
                if m and m.group(1) != m.group(2): problems.append("self-test failures: " + ", ".join(re.findall(r"TEST (.*) \.\.\. FAIL", out)))
            if re.search(r"(kernel panic|PANIC|Exception #|EXCEPTION)", out): problems.append("kernel panic text in output")
            results.append((name, problems))
            print(("PASS  " if not problems else "FAIL  ") + name)
            for p in problems: print("      " + p)
            if "--verbose" in sys.argv[1:]: print(out)
        for name, fn in FUNC_CASES:
            if args and not any(a in name for a in args): continue
            problems = fn(vm)
            results.append((name, problems))
            print(("PASS  " if not problems else "FAIL  ") + name)
            for p in problems: print("      " + p)
    finally:
        vm.close()
        if "--keep" in sys.argv[1:]: print("log kept in", tmp)
        else: shutil.rmtree(tmp, ignore_errors=True)
    failed = [n for n, p in results if p]
    print(f"\n{len(results) - len(failed)}/{len(results)} passed")
    sys.exit(1 if failed else 0)

if __name__ == "__main__":
    main()
