#!/usr/bin/env python3
"""One-command PS4 dev loop: payloads -> install -> launch -> log.

    tools/ps4_cycle.py --pkg out/dist/ps4/xbeloader.pkg --title XBEL00001 \
        --log /data/xbeloader/xbeloader.log --wait 60

Steps, each skipped when already done:
  1. Launcher daemon (9099) not up: send ps4_launcher_daemon.elf to elfldr
     (9021); elfldr not up either: first send elfldr.bin to GoldHEN's
     BinLoader (9090, enable it in GoldHEN settings; once per console boot).
     9090 is never probed: an empty connection uses up GoldHEN's one-shot
     BinLoader.
  2. --pkg: install through Remote Package Installer (12800); the title is
     closed and RPI brought to the front first. The installed copy of --title is removed first, since RPI
     refuses the same version (0x80990015).
  3. --title: kill it if running, launch it.
  4. --log: wait --wait seconds, then print the log's tail over FTP
     (and save it under --save-dir).

Payloads come from the superbuild's ps4_payloads target
(out/dist/ps4/payloads), or --payloads.
"""
import argparse
import os
import socket
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "mcp"))
import ps4_mcp as ps4  # noqa: E402  (its MCP server only runs under __main__)


def up(host, port, timeout=2.0):
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def wait_up(host, port, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if up(host, port):
            return True
        time.sleep(1.0)
    return False


def send(host, port, path):
    with open(path, "rb") as f:
        data = f.read()
    with socket.create_connection((host, port), timeout=10.0) as s:
        s.sendall(data)
    print(f"  sent {os.path.basename(path)} ({len(data)} bytes) -> {host}:{port}")


def ensure_launcher(host, payloads):
    if up(host, ps4.DEFAULT_LAUNCHER_PORT):
        print(f"launcher daemon: up ({ps4.DEFAULT_LAUNCHER_PORT})")
        return
    if not up(host, ps4.DEFAULT_ELFLDR_PORT):
        print("elfldr: down, sending elfldr.bin to GoldHEN BinLoader")
        send(host, ps4.DEFAULT_BINLOADER_PORT, os.path.join(payloads, "elfldr.bin"))
        if not wait_up(host, ps4.DEFAULT_ELFLDR_PORT, 20):
            sys.exit(f"elfldr did not come up on {ps4.DEFAULT_ELFLDR_PORT}"
                     " (is BinLoader enabled in GoldHEN settings?)")
    print("launcher daemon: down, sending it to elfldr")
    send(host, ps4.DEFAULT_ELFLDR_PORT, os.path.join(payloads, "ps4_launcher_daemon.elf"))
    if not wait_up(host, ps4.DEFAULT_LAUNCHER_PORT, 15):
        sys.exit(f"launcher daemon did not come up on {ps4.DEFAULT_LAUNCHER_PORT}")
    print("  " + ps4._launcher_cmd(host, "PING"))


def kill(host, title):
    try:
        print(f"  kill {title}: " + ps4._launcher_cmd(host, f"KILL {title}"))
        time.sleep(2)
    except OSError:
        pass


def install(host, pkg, title, rpi_title):
    # RPI only answers in the foreground: close the title (it may sit
    # crashed on screen) and bring RPI up through the launcher daemon.
    if title:
        kill(host, title)
    if up(host, ps4.DEFAULT_LAUNCHER_PORT):
        print(f"  open RPI: " + ps4._launcher_cmd(host, f"LAUNCH {rpi_title}"))
        time.sleep(3)
    if not wait_up(host, ps4.DEFAULT_RPI_PORT, 20):
        sys.exit(f"Remote Package Installer is not listening on {ps4.DEFAULT_RPI_PORT}:"
                 " open it on the PS4 and run again")
    print(f"installing {pkg}")
    args = {"pkg_path": pkg, "host": host, "serve_timeout_seconds": 300}
    if title:
        args["uninstall_title_id"] = title
    for attempt in (1, 2):
        try:
            reply = ps4.tool_rpi_install(args)
            break
        except (TimeoutError, OSError) as e:
            if attempt == 2:
                sys.exit(f"RPI did not answer: {e}")
            print(f"  RPI did not answer ({e}), reopening it and retrying")
            ps4._launcher_cmd(host, f"LAUNCH {rpi_title}")
            time.sleep(5)
    print("  " + reply.replace("\n", "\n  "))
    if "FAILED" in reply:
        sys.exit(1)
    # BGFT installs in the background after the download.
    time.sleep(8)


def launch(host, title):
    print(f"launching {title}")
    kill(host, title)
    print("  " + ps4._launcher_cmd(host, f"LAUNCH {title}"))


def fetch_log(host, remote, save_dir, tail):
    ftp = ps4._ftp_connect(host)
    try:
        chunks = []
        ftp.retrbinary(f"RETR {remote}", chunks.append)
    finally:
        ftp.quit()
    text = b"".join(chunks).decode("utf-8", errors="replace")
    os.makedirs(save_dir, exist_ok=True)
    out = os.path.join(save_dir, time.strftime("%Y%m%d-%H%M%S-") + os.path.basename(remote))
    with open(out, "w") as f:
        f.write(text)
    lines = text.splitlines()
    print(f"--- {remote}: {len(lines)} lines, saved {out}")
    for line in lines[-tail:]:
        print(line)


def start_klog(host, seconds, save_dir):
    """GoldHEN klog (3232) in the background: the driver's [vkps4] lines and
    crash reports land there, not in the title's own log."""
    os.makedirs(save_dir, exist_ok=True)
    out = os.path.join(save_dir, time.strftime("%Y%m%d-%H%M%S-klog.log"))
    if not up(host, ps4.DEFAULT_KLOG_PORT):
        print(f"klog: port {ps4.DEFAULT_KLOG_PORT} down, not captured")
        return None, None
    t = threading.Thread(target=ps4.tool_klog_capture, daemon=True, args=({
        "host": host, "duration_seconds": min(300, seconds), "out_path": out, "max_lines": 1},))
    t.start()
    return t, out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=ps4.DEFAULT_HOST)
    ap.add_argument("--payloads", default=os.path.join(HERE, "..", "out", "dist", "ps4", "payloads"),
                    help="dir with elfldr.bin and ps4_launcher_daemon.elf")
    ap.add_argument("--pkg", help="package to install")
    ap.add_argument("--title", help="Title ID to (re)launch, e.g. XBEL00001")
    ap.add_argument("--log", help="console log to read after launch, e.g. /data/xbeloader/xbeloader.log")
    ap.add_argument("--wait", type=float, default=30.0, help="seconds between launch and reading --log")
    ap.add_argument("--tail", type=int, default=60)
    ap.add_argument("--no-klog", dest="klog", action="store_false",
                    help="do not capture GoldHEN's kernel log during the run")
    ap.add_argument("--rpi-title", default="FLTZ00003", help="Remote Package Installer's Title ID")
    ap.add_argument("--save-dir", default=os.path.join(HERE, "..", "out", "ps4-logs"))
    a = ap.parse_args()

    if not up(a.host, ps4.DEFAULT_FTP_PORT):
        sys.exit(f"PS4 FTP ({a.host}:{ps4.DEFAULT_FTP_PORT}) is down: is the PS4 on with GoldHEN running?")
    if a.title or a.pkg:
        ensure_launcher(a.host, os.path.abspath(a.payloads))
    if a.pkg:
        install(a.host, os.path.abspath(a.pkg), a.title, a.rpi_title)
    klog_thread = klog_out = None
    if a.title:
        if a.klog:
            klog_thread, klog_out = start_klog(a.host, a.wait + 5, os.path.abspath(a.save_dir))
        launch(a.host, a.title)
    if a.log:
        time.sleep(a.wait)
        fetch_log(a.host, a.log, os.path.abspath(a.save_dir), a.tail)
    if klog_thread:
        klog_thread.join(timeout=15)
        print(f"--- klog saved {klog_out}")


if __name__ == "__main__":
    main()
