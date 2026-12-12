#!/usr/bin/env python3
import argparse
import json
import os
import re
import sys
import threading
import time
import zlib

try:
    import serial
except ImportError:
    sys.exit("hwtest: needs pyserial (python -m pip install pyserial)")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OK_RE = re.compile(r"(?:^|\n)(?:\{\d+\} )?ok $")
# async log lines can follow the prompt, so it is not anchored at the end
SHELL_RE = re.compile(r"(?:^|\n)u5> ")
BOOT_FAIL = [
    r"panic: .*",
    r"fault: trap .* during boot",
    r"Can't open boot device",
    r"Timeout waiting for ARP/RARP packet",
    r"Boot load failed",
    r"Fast Data Access MMU Miss",
]
CMD_REJECT = [r"panic: ", r"no such command", r"fault: trap "]


class Fail(Exception):
    pass


class Link:
    def __init__(self, port, baud, log_path, char_delay):
        # a url like socket://127.0.0.1:4555 drives a qemu -serial tcp:... instead
        self.ser = serial.serial_for_url(port, baud, bytesize=8, parity="N", stopbits=1,
                                         timeout=0.1, rtscts=False, dsrdtr=False, xonxoff=False)
        self.char_delay = char_delay
        self.buf = ""
        self.lock = threading.Lock()
        self.log = open(log_path, "w", encoding="utf-8", newline="")
        self.running = True
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        while self.running:
            try:
                data = self.ser.read(256)
            except serial.SerialException:
                break
            if not data:
                continue
            text = data.decode("latin-1").replace("\r", "")
            with self.lock:
                self.buf += text
            self.log.write(text)
            self.log.flush()

    def mark(self):
        with self.lock:
            return len(self.buf)

    def since(self, pos):
        with self.lock:
            return self.buf[pos:]

    def note(self, text):
        self.log.write(f"\n### {text}\n")
        self.log.flush()

    def send(self, text):
        for ch in text:
            self.ser.write(ch.encode("latin-1"))
            self.ser.flush()
            if self.char_delay:
                time.sleep(self.char_delay)

    def brk(self):
        self.note("break")
        self.ser.send_break(0.5)

    def wait(self, pos, patterns, timeout, fail=()):
        end = time.monotonic() + timeout
        pats = [re.compile(p) for p in patterns]
        bad = [re.compile(p) for p in fail]
        while True:
            text = self.since(pos)
            for b in bad:
                m = b.search(text)
                if m:
                    raise Fail(f"saw \"{m.group(0).strip()}\"")
            for i, p in enumerate(pats):
                if p.search(text):
                    return i, text
            if time.monotonic() > end:
                return None, text
            time.sleep(0.05)

    def close(self):
        self.running = False
        self.reader.join(1)
        self.ser.close()
        self.log.close()


def to_ok(link, timeout=10):
    for attempt in ("cr", "exit", "break", "break"):
        pos = link.mark()
        if attempt == "cr":
            link.send("\r")
        elif attempt == "exit":
            link.send("\x15exit\r")
        else:
            link.brk()
            time.sleep(1)
            link.send("\r")
        i, text = link.wait(pos, [OK_RE.pattern, SHELL_RE.pattern], timeout)
        if i == 0:
            return
        if i == 1 and attempt == "cr":
            continue
    raise Fail("no ok prompt (is the box on, and is the console on ttya?)")


def ok_cmd(link, cmd, timeout=10):
    pos = link.mark()
    link.send(cmd + "\r")
    i, text = link.wait(pos, [OK_RE.pattern], timeout)
    if i is None:
        raise Fail(f"ok: {cmd}: no prompt back")
    return text


def check_nvram(link):
    out = ok_cmd(link, "banner")
    m = re.search(r"Ethernet address ([0-9a-fA-F:]+)", out)
    mac = m.group(1).lower() if m else ""
    if not mac or mac in ("ff:ff:ff:ff:ff:ff", "0:0:0:0:0:0"):
        raise Fail(f"bad MAC \"{mac}\": NVRAM lost, redo the recipe in docs/netboot.md")
    for var in ("boot-device", "boot-file", "input-device", "output-device"):
        out = ok_cmd(link, f"printenv {var}")
        line = next((l for l in out.splitlines() if l.startswith(var)), "").split()
        print(f"  {var}: {' '.join(line[1:2]) if len(line) > 1 else '?'}")
    return mac


def boot(link, args, timeout):
    pos = link.mark()
    link.send(f"boot {args}".rstrip() + "\r")
    i, text = link.wait(pos, [SHELL_RE.pattern, r"\n(?:\{\d+\} )?ok $"], timeout, BOOT_FAIL)
    if i is None:
        raise Fail(f"no shell prompt after {timeout} s")
    if i == 1:
        raise Fail("dropped back to ok")
    return text


def shell_cmd(link, cmd, timeout):
    pos = link.mark()
    link.send("\x15" + cmd + "\r")
    i, text = link.wait(pos, [SHELL_RE.pattern], timeout, [r"panic: "])
    if i is None:
        raise Fail(f"no prompt after {timeout} s")
    lines = text.splitlines()
    # drop the echoed command line and the trailing prompt
    if lines and lines[0].endswith(cmd):
        lines = lines[1:]
    for k in range(len(lines) - 1, -1, -1):
        if lines[k].startswith("u5> "):
            lines = lines[:k]
            break
    return "\n".join(lines)


def payload_tests():
    data = os.path.join(ROOT, "userland", "data")
    tests = [{"cmd": "payload", "expect": []}, {"cmd": "payload -c", "expect": []}]
    for name in sorted(os.listdir(data)) if os.path.isdir(data) else []:
        path = os.path.join(data, name)
        if not os.path.isfile(path):
            continue
        blob = open(path, "rb").read()
        up = re.escape(name.upper())
        tests[0]["expect"].append(rf"{up}\s+{len(blob)}\b")
        tests[1]["expect"].append(rf"{up}\s+{len(blob)}\s+crc {zlib.crc32(blob):08x}")
        text = blob.decode("latin-1")
        first = next((l for l in text.splitlines() if l.strip()), "")
        if first and len(blob) < 4096:
            tests.append({"cmd": f"payload {name}", "expect": [re.escape(first.rstrip())]})
    return tests


def load_suite(path):
    with open(path, encoding="utf-8") as f:
        suite = json.load(f)
    tests = []
    for t in suite:
        if t == "@payload":
            tests += payload_tests()
        else:
            tests.append(t)
    return tests


def run_tests(link, tests, default_timeout):
    results = []
    for t in tests:
        cmd = t["cmd"]
        link.note(f"test: {cmd}")
        err = None
        try:
            out = shell_cmd(link, cmd, t.get("timeout", default_timeout))
            for p in t.get("expect", []):
                if not re.search(p, out, re.M):
                    err = f"missing /{p}/"
                    break
            if not err:
                for p in t.get("reject", CMD_REJECT):
                    m = re.search(p, out, re.M)
                    if m:
                        err = f"saw \"{m.group(0).strip()}\""
                        break
        except Fail as e:
            err = str(e)
        results.append((cmd, err))
        print(f"  {'PASS' if not err else 'FAIL'}  {cmd}{'  (' + err + ')' if err else ''}")
        if err and "no prompt" in err:
            break
    return results


def main():
    ap = argparse.ArgumentParser(description="boot the real ultra 5 over serial and run shell checks")
    ap.add_argument("--port", default=os.environ.get("U5_SERIAL", "COM7"))
    ap.add_argument("--baud", type=int, default=9600)
    ap.add_argument("--boot-args", default="", help="appended to 'boot', e.g. 'net ide=poll'")
    ap.add_argument("--suite", default=os.path.join(ROOT, "tools", "hwtest-basic.json"))
    ap.add_argument("--cmd", action="append", help="run these instead of the suite (repeatable)")
    ap.add_argument("--no-boot", action="store_true", help="the kernel shell is already up")
    ap.add_argument("--no-exit", action="store_true", help="leave the kernel running")
    ap.add_argument("--boot-timeout", type=float, default=180)
    ap.add_argument("--timeout", type=float, default=30, help="per command")
    ap.add_argument("--char-delay", type=float, default=0.005)
    ap.add_argument("--log", help="default: build/hwtest/<time>.log")
    a = ap.parse_args()

    log = a.log or os.path.join(ROOT, "build", "hwtest", time.strftime("%Y%m%d-%H%M%S") + ".log")
    os.makedirs(os.path.dirname(log), exist_ok=True)
    tests = [{"cmd": c} for c in a.cmd] if a.cmd else load_suite(a.suite)

    try:
        link = Link(a.port, a.baud, log, a.char_delay)
    except serial.SerialException as e:
        sys.exit(f"hwtest: can't open {a.port} ({e}); close any terminal using it")

    results, failed = [], None
    try:
        if not a.no_boot:
            print("getting to ok")
            to_ok(link)
            print(f"  mac {check_nvram(link)}")
            print(f"boot {a.boot_args}".rstrip())
            t0 = time.monotonic()
            boot(link, a.boot_args, a.boot_timeout)
            print(f"  shell up after {time.monotonic() - t0:.0f} s")
        else:
            pos = link.mark()
            link.send("\x15\r")
            if link.wait(pos, [SHELL_RE.pattern], 5)[0] is None:
                raise Fail("--no-boot: no u5> prompt")
        print("tests")
        results = run_tests(link, tests, a.timeout)
        if not a.no_exit:
            print("exit")
            to_ok(link)
    except Fail as e:
        failed = str(e)
        print(f"  ERROR: {failed}")
        try:
            to_ok(link)
        except Fail:
            pass
    finally:
        link.close()

    bad = sum(1 for _, e in results if e)
    print(f"{len(results) - bad}/{len(results)} passed{', ' + failed if failed else ''}; log {log}")
    sys.exit(1 if bad or failed else 0)


if __name__ == "__main__":
    main()
