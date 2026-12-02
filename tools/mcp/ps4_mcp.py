#!/usr/bin/env python3
"""MCP server for a jailbroken PlayStation 4 running GoldHEN.

Environment variables:
  PS4_HOST            Console IP address (default: 192.168.1.111)
  PS4_FTP_PORT        GoldHEN FTP port (default: 2121)
  PS4_FTP_USER        FTP username (default: anonymous / empty)
  PS4_FTP_PASS        FTP password (default: empty)
  PS4_KLOG_PORT       GoldHEN Klog TCP port (default: 3232)
  PS4_BINLOADER_PORT  GoldHEN BinLoader TCP port (default: 9090)
  PS4_RPI_PORT        Remote Package Installer HTTP port (default: 12800)
"""

import ftplib
import hashlib
import http.server
import io
import json
import os
import posixpath
import re
import socket
import socketserver
import sys
import threading
import time
import urllib.request
from typing import Any, Dict, List

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_stdio import McpServer

DEFAULT_HOST = os.environ.get("PS4_HOST", "192.168.1.111")
DEFAULT_FTP_PORT = int(os.environ.get("PS4_FTP_PORT", "2121"))
DEFAULT_FTP_USER = os.environ.get("PS4_FTP_USER", "")
DEFAULT_FTP_PASS = os.environ.get("PS4_FTP_PASS", "")
DEFAULT_KLOG_PORT = int(os.environ.get("PS4_KLOG_PORT", "3232"))
DEFAULT_BINLOADER_PORT = int(os.environ.get("PS4_BINLOADER_PORT", "9090"))
DEFAULT_ELFLDR_PORT = int(os.environ.get("PS4_ELFLDR_PORT", "9021"))
DEFAULT_LAUNCHER_PORT = int(os.environ.get("PS4_LAUNCHER_PORT", "9099"))
DEFAULT_RPI_PORT = int(os.environ.get("PS4_RPI_PORT", "12800"))

SAFE_WRITE_PREFIXES = (
    "/data",
    "/mnt/usb0",
    "/mnt/usb1",
    "/mnt/usb2",
    "/mnt/usb3",
    "/user/data",
    "/user/home",
    "/tmp",
)


def _host(args: Dict[str, Any]) -> str:
    return str(args.get("host") or DEFAULT_HOST)


def _norm_path(path: str) -> str:
    p = path.replace("\\", "/")
    if not p.startswith("/"):
        p = "/" + p
    return posixpath.normpath(p)


def _assert_safe_write_path(path: str) -> str:
    norm = _norm_path(path)
    for pref in SAFE_WRITE_PREFIXES:
        if norm == pref or norm.startswith(pref + "/"):
            return norm
    raise ValueError(
        f"Refusing write/delete outside safe PS4 user/data paths ({', '.join(SAFE_WRITE_PREFIXES)}): {norm}"
    )


def _tcp_probe(host: str, port: int, timeout: float = 2.0) -> Dict[str, Any]:
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return {"reachable": True, "port": port}
    except Exception as exc:
        return {"reachable": False, "port": port, "error": str(exc)}


def _ftp_connect(host: str, port: int = DEFAULT_FTP_PORT, timeout: float = 15.0) -> ftplib.FTP:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=timeout)
    ftp.login(DEFAULT_FTP_USER, DEFAULT_FTP_PASS)
    ftp.set_pasv(True)
    return ftp


def _ftp_makedirs(ftp: ftplib.FTP, remote_dir: str) -> None:
    parts = [p for p in _norm_path(remote_dir).split("/") if p]
    cur = ""
    for p in parts:
        cur += "/" + p
        try:
            ftp.mkd(cur)
        except ftplib.error_perm:
            pass


def _local_ip_for(target_host: str, port: int = DEFAULT_FTP_PORT) -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((target_host, port))
        return s.getsockname()[0]
    finally:
        s.close()


server = McpServer(
    name="ps4-mcp",
    version="1.0.0",
    instructions=(
        f"Controls a jailbroken PlayStation 4 at {DEFAULT_HOST} over GoldHEN FTP (port {DEFAULT_FTP_PORT}), "
        f"GoldHEN Klog (port {DEFAULT_KLOG_PORT}), BinLoader (port {DEFAULT_BINLOADER_PORT}), "
        f"and Remote Package Installer (port {DEFAULT_RPI_PORT}). "
        f"FTP writes/deletes are restricted to safe user/data paths ({', '.join(SAFE_WRITE_PREFIXES)})."
    ),
)


@server.tool(
    name="ps4_status",
    description="Probe connectivity to the PS4's GoldHEN FTP (2121), Klog (3232), elfldr (9021), launcher daemon (9099), and RPI (12800) services. Does not probe BinLoader (9090) unless probe_binloader=true (connecting with 0 bytes closes GoldHEN's single-shot BinLoader).",
    properties={
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "probe_binloader": {"type": "boolean", "description": "Also probe BinLoader port 9090 (default: false)"},
    },
)
def tool_status(args: Dict[str, Any]) -> Dict[str, Any]:
    host = _host(args)
    ftp_info: Dict[str, Any]
    try:
        ftp = _ftp_connect(host, DEFAULT_FTP_PORT, timeout=3.0)
        try:
            welcome = ftp.getwelcome()
        finally:
            ftp.quit()
        ftp_info = {"reachable": True, "port": DEFAULT_FTP_PORT, "welcome": welcome}
    except Exception as exc:
        ftp_info = {"reachable": False, "port": DEFAULT_FTP_PORT, "error": str(exc)}

    out: Dict[str, Any] = {
        "host": host,
        "ftp": ftp_info,
        "klog": _tcp_probe(host, DEFAULT_KLOG_PORT),
        "elfldr": _tcp_probe(host, DEFAULT_ELFLDR_PORT),
        "launcher": _tcp_probe(host, DEFAULT_LAUNCHER_PORT),
        "rpi": _tcp_probe(host, DEFAULT_RPI_PORT),
    }
    if bool(args.get("probe_binloader", False)):
        out["binloader"] = _tcp_probe(host, DEFAULT_BINLOADER_PORT)
    return out


@server.tool(
    name="ps4_ftp_list",
    description="List files in a directory on the PS4 over GoldHEN FTP (port 2121).",
    properties={
        "remote_dir": {"type": "string", "description": "Remote PS4 directory (default: /data)"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
)
def tool_ftp_list(args: Dict[str, Any]) -> str:
    remote_dir = _norm_path(str(args.get("remote_dir") or "/data"))
    port = int(args.get("port", DEFAULT_FTP_PORT))
    ftp = _ftp_connect(_host(args), port)
    lines: List[str] = []
    try:
        ftp.cwd(remote_dir)
        ftp.retrlines("LIST", lines.append)
    finally:
        ftp.quit()
    return "\n".join(lines) if lines else f"(empty: {remote_dir})"


@server.tool(
    name="ps4_ftp_upload",
    description="Upload a local file to the PS4 over GoldHEN FTP (restricted to safe /data, /mnt/usb*, /user/data, /user/home, /tmp paths).",
    properties={
        "local_path": {"type": "string", "description": "Local file path to upload"},
        "remote_path": {"type": "string", "description": "Remote destination path on PS4 (e.g. '/data/pkg/theseus.pkg')"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
    required=["local_path", "remote_path"],
)
def tool_ftp_upload(args: Dict[str, Any]) -> str:
    local_path = str(args["local_path"])
    if not os.path.isfile(local_path):
        raise FileNotFoundError(f"Local file not found: {local_path}")
    remote = _assert_safe_write_path(str(args["remote_path"]))
    port = int(args.get("port", DEFAULT_FTP_PORT))
    ftp = _ftp_connect(_host(args), port, timeout=60.0)
    try:
        _ftp_makedirs(ftp, posixpath.dirname(remote))
        with open(local_path, "rb") as f:
            ftp.storbinary(f"STOR {remote}", f, blocksize=65536)
    finally:
        ftp.quit()
    size = os.path.getsize(local_path)
    return f"Uploaded {local_path} ({size} bytes) -> {_host(args)}:{port}{remote}"


@server.tool(
    name="ps4_ftp_upload_dir",
    description="Recursively upload a local directory to a safe writable directory on the PS4 over GoldHEN FTP.",
    properties={
        "local_dir": {"type": "string", "description": "Local directory to upload"},
        "remote_dir": {"type": "string", "description": "Remote destination directory on PS4 (e.g. '/data/theseus')"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
    required=["local_dir", "remote_dir"],
)
def tool_ftp_upload_dir(args: Dict[str, Any]) -> str:
    local_dir = os.path.abspath(str(args["local_dir"]))
    if not os.path.isdir(local_dir):
        raise FileNotFoundError(f"Local directory not found: {local_dir}")
    remote_root = _assert_safe_write_path(str(args["remote_dir"]))
    port = int(args.get("port", DEFAULT_FTP_PORT))

    file_count = 0
    total_bytes = 0
    ftp = _ftp_connect(_host(args), port, timeout=60.0)
    try:
        _ftp_makedirs(ftp, remote_root)
        for dirpath, dirnames, filenames in os.walk(local_dir):
            dirnames.sort()
            filenames.sort()
            rel = os.path.relpath(dirpath, local_dir)
            rdir = remote_root if rel == "." else posixpath.join(remote_root, rel.replace(os.sep, "/"))
            _ftp_makedirs(ftp, rdir)
            for fn in filenames:
                lp = os.path.join(dirpath, fn)
                rp = posixpath.join(rdir, fn)
                with open(lp, "rb") as f:
                    ftp.storbinary(f"STOR {rp}", f, blocksize=65536)
                file_count += 1
                total_bytes += os.path.getsize(lp)
    finally:
        ftp.quit()
    return f"Uploaded {file_count} files ({total_bytes} bytes) from {local_dir} -> {_host(args)}:{port}{remote_root}"


@server.tool(
    name="ps4_ftp_download",
    description="Download a file from the PS4 over GoldHEN FTP, or return the tail of a text/log file when local_path is omitted.",
    properties={
        "remote_path": {"type": "string", "description": "Remote PS4 file path (e.g. '/data/theseus.log')"},
        "local_path": {"type": "string", "description": "Optional local destination file path; omit to return text content"},
        "tail_lines": {"type": "integer", "description": "When returning text, return only the last N lines (default: 200)"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
    required=["remote_path"],
)
def tool_ftp_download(args: Dict[str, Any]) -> str:
    remote = _norm_path(str(args["remote_path"]))
    port = int(args.get("port", DEFAULT_FTP_PORT))
    local_path = args.get("local_path")
    ftp = _ftp_connect(_host(args), port, timeout=60.0)
    buf = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {remote}", buf.write, blocksize=65536)
    finally:
        ftp.quit()
    data = buf.getvalue()
    if local_path:
        os.makedirs(os.path.dirname(os.path.abspath(str(local_path))), exist_ok=True)
        with open(str(local_path), "wb") as f:
            f.write(data)
        return f"Downloaded {remote} ({len(data)} bytes) -> {local_path}"
    tail = int(args.get("tail_lines", 200))
    lines = data.decode("utf-8", errors="replace").splitlines()
    if tail > 0 and len(lines) > tail:
        lines = lines[-tail:]
    return "\n".join(lines)


@server.tool(
    name="ps4_ftp_mkdir",
    description="Create a directory (and parents) on the PS4 over GoldHEN FTP under safe writable paths.",
    properties={
        "remote_dir": {"type": "string", "description": "Remote directory path (e.g. '/data/pkg')"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
    required=["remote_dir"],
)
def tool_ftp_mkdir(args: Dict[str, Any]) -> str:
    rdir = _assert_safe_write_path(str(args["remote_dir"]))
    port = int(args.get("port", DEFAULT_FTP_PORT))
    ftp = _ftp_connect(_host(args), port)
    try:
        _ftp_makedirs(ftp, rdir)
    finally:
        ftp.quit()
    return f"Created directory {_host(args)}:{port}{rdir}"


@server.tool(
    name="ps4_ftp_delete",
    description="Delete a file on the PS4 over GoldHEN FTP (restricted to safe /data, /mnt/usb*, /user/data, /user/home, /tmp paths).",
    properties={
        "remote_path": {"type": "string", "description": "Remote file path to delete"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
    required=["remote_path"],
)
def tool_ftp_delete(args: Dict[str, Any]) -> str:
    remote = _assert_safe_write_path(str(args["remote_path"]))
    port = int(args.get("port", DEFAULT_FTP_PORT))
    ftp = _ftp_connect(_host(args), port)
    try:
        ftp.delete(remote)
    finally:
        ftp.quit()
    return f"Deleted {_host(args)}:{port}{remote}"


@server.tool(
    name="ps4_deploy_pkg",
    description=(
        "Upload a PS4 .pkg (e.g. theseus.pkg or xbeloader.pkg) to /data/pkg/ over GoldHEN FTP "
        "so it is ready to install via GoldHEN Package Installer."
    ),
    properties={
        "pkg_path": {"type": "string", "description": "Local path to the .pkg file"},
        "remote_dir": {"type": "string", "description": "Destination directory on PS4 (default: /data/pkg)"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"FTP port (default: {DEFAULT_FTP_PORT})"},
    },
    required=["pkg_path"],
)
def tool_deploy_pkg(args: Dict[str, Any]) -> str:
    pkg_path = str(args["pkg_path"])
    if not os.path.isfile(pkg_path):
        raise FileNotFoundError(f"PKG file not found: {pkg_path}")
    remote_dir = _assert_safe_write_path(str(args.get("remote_dir") or "/data/pkg"))
    remote_path = posixpath.join(remote_dir, os.path.basename(pkg_path))
    port = int(args.get("port", DEFAULT_FTP_PORT))

    h = hashlib.md5()
    size = 0
    with open(pkg_path, "rb") as f:
        while True:
            chunk = f.read(1 << 20)
            if not chunk:
                break
            h.update(chunk)
            size += len(chunk)

    ftp = _ftp_connect(_host(args), port, timeout=120.0)
    try:
        _ftp_makedirs(ftp, remote_dir)
        with open(pkg_path, "rb") as f:
            ftp.storbinary(f"STOR {remote_path}", f, blocksize=65536)
    finally:
        ftp.quit()
    return (
        f"Deployed {os.path.basename(pkg_path)} ({size} bytes, md5 {h.hexdigest()[:8]}) -> "
        f"{_host(args)}:{port}{remote_path}. Install via GoldHEN -> Package Installer."
    )


@server.tool(
    name="ps4_klog_capture",
    description="Connect to GoldHEN Klog (TCP port 3232) and capture live PS4 kernel/homebrew logs for a bounded duration or until a pattern matches.",
    properties={
        "duration_seconds": {"type": "number", "description": "Max capture duration in seconds (1..300, default: 15)"},
        "stop_regex": {"type": "string", "description": "Optional regex; stops capture when a line matches"},
        "out_path": {"type": "string", "description": "Optional local file path to save the full log"},
        "max_lines": {"type": "integer", "description": "Max lines returned in tool output (default: 200)"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"Klog TCP port (default: {DEFAULT_KLOG_PORT})"},
    },
)
def tool_klog_capture(args: Dict[str, Any]) -> str:
    host = _host(args)
    port = int(args.get("port", DEFAULT_KLOG_PORT))
    duration = max(1.0, min(300.0, float(args.get("duration_seconds", 15.0))))
    stop_re = re.compile(str(args["stop_regex"])) if args.get("stop_regex") else None
    out_path = args.get("out_path")
    max_lines = int(args.get("max_lines", 200))

    captured: List[str] = []
    partial = ""
    matched = False
    deadline = time.monotonic() + duration

    with socket.create_connection((host, port), timeout=5.0) as s:
        s.settimeout(0.5)
        while time.monotonic() < deadline:
            try:
                data = s.recv(65536)
                if not data:
                    break
            except socket.timeout:
                continue
            partial += data.decode("utf-8", errors="replace")
            while "\n" in partial:
                line, partial = partial.split("\n", 1)
                line = line.rstrip("\r")
                captured.append(line)
                if stop_re and stop_re.search(line):
                    matched = True
                    break
            if matched:
                break
    if partial.strip():
        captured.append(partial.rstrip("\r"))

    if out_path:
        os.makedirs(os.path.dirname(os.path.abspath(str(out_path))), exist_ok=True)
        with open(str(out_path), "w", encoding="utf-8") as f:
            f.write("\n".join(captured) + ("\n" if captured else ""))

    shown = captured[-max_lines:] if max_lines > 0 and len(captured) > max_lines else captured
    hdr = f"[klog {host}:{port}] captured {len(captured)} lines"
    if matched:
        hdr += " (matched stop_regex)"
    if out_path:
        hdr += f" -> {out_path}"
    return hdr + ("\n" + "\n".join(shown) if shown else "\n(no output received)")


@server.tool(
    name="ps4_send_payload",
    description="Send a .bin or .elf payload to the PS4 GoldHEN BinLoader server (TCP port 9090).",
    properties={
        "payload_path": {"type": "string", "description": "Local path to .bin/.elf payload"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"BinLoader TCP port (default: {DEFAULT_BINLOADER_PORT})"},
    },
    required=["payload_path"],
)
def tool_send_payload(args: Dict[str, Any]) -> str:
    payload_path = str(args["payload_path"])
    if not os.path.isfile(payload_path):
        raise FileNotFoundError(f"Payload not found: {payload_path}")
    host = _host(args)
    port = int(args.get("port", DEFAULT_BINLOADER_PORT))
    with open(payload_path, "rb") as f:
        data = f.read()
    with socket.create_connection((host, port), timeout=10.0) as s:
        s.sendall(data)
    return f"Sent payload {payload_path} ({len(data)} bytes) to {host}:{port}"


@server.tool(
    name="ps4_rpi_install",
    description="Serve a local .pkg temporarily over HTTP (with Range support) and ask PS4 Remote Package Installer (port 12800) to install it. Optionally uninstalls an existing title_id first.",
    properties={
        "pkg_path": {"type": "string", "description": "Local path to .pkg file"},
        "uninstall_title_id": {"type": "string", "description": "Optional Title ID (e.g. 'THES00001') to uninstall via RPI before installing"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "rpi_port": {"type": "integer", "description": f"RPI HTTP port on PS4 (default: {DEFAULT_RPI_PORT})"},
        "http_port": {"type": "integer", "description": "Local HTTP port to serve the PKG on (default: 0 = ephemeral)"},
        "serve_timeout_seconds": {"type": "number", "description": "How long to keep the temporary HTTP server alive for PS4 download (default: 180)"},
    },
    required=["pkg_path"],
)
def tool_rpi_install(args: Dict[str, Any]) -> str:
    pkg_path = os.path.abspath(str(args["pkg_path"]))
    if not os.path.isfile(pkg_path):
        raise FileNotFoundError(f"PKG not found: {pkg_path}")
    host = _host(args)
    rpi_port = int(args.get("rpi_port", DEFAULT_RPI_PORT))
    http_port_req = int(args.get("http_port", 0))
    serve_timeout = max(10.0, min(600.0, float(args.get("serve_timeout_seconds", 180.0))))
    uninstall_tid = args.get("uninstall_title_id")

    def _rpi_post(endpoint: str, payload: Dict[str, Any]) -> str:
        body = json.dumps(payload).encode("utf-8")
        req = urllib.request.Request(
            f"http://{host}:{rpi_port}{endpoint}",
            data=body,
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=20.0) as resp:
                return resp.read().decode("utf-8", errors="replace")
        except urllib.error.HTTPError as e:
            err_body = e.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"RPI {endpoint} HTTP {e.code}: {err_body}") from e

    uninstall_note = ""
    if uninstall_tid:
        try:
            u_reply = _rpi_post("/api/uninstall_game", {"title_id": str(uninstall_tid)})
            uninstall_note = f"Uninstall {uninstall_tid}: {u_reply}\n"
        except Exception as e:
            uninstall_note = f"Uninstall {uninstall_tid} skipped/failed: {e}\n"

    pc_ip = _local_ip_for(host, rpi_port)
    pkg_name = os.path.basename(pkg_path)
    pkg_size = os.path.getsize(pkg_path)

    state = {"bytes_sent": 0, "last_activity": time.monotonic(), "got_request": False}
    state_lock = threading.Lock()

    class RangeHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt: str, *largs: Any) -> None:
            pass

        def _touch(self, n: int = 0) -> None:
            with state_lock:
                state["got_request"] = True
                state["bytes_sent"] += n
                state["last_activity"] = time.monotonic()

        def do_HEAD(self) -> None:
            self._touch()
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(pkg_size))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()

        def do_GET(self) -> None:
            self._touch()
            range_hdr = self.headers.get("Range")
            start, end = 0, pkg_size - 1
            status = 200
            if range_hdr and range_hdr.startswith("bytes="):
                spec = range_hdr[6:].split(",")[0].strip()
                s_part, _, e_part = spec.partition("-")
                if s_part:
                    start = int(s_part)
                    if e_part:
                        end = min(int(e_part), pkg_size - 1)
                elif e_part:
                    start = max(0, pkg_size - int(e_part))
                status = 206
            length = max(0, end - start + 1)
            self.send_response(status)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            if status == 206:
                self.send_header("Content-Range", f"bytes {start}-{end}/{pkg_size}")
            self.send_header("Content-Length", str(length))
            self.end_headers()
            with open(pkg_path, "rb") as f:
                f.seek(start)
                rem = length
                while rem > 0:
                    chunk = f.read(min(262144, rem))
                    if not chunk:
                        break
                    try:
                        self.wfile.write(chunk)
                    except (BrokenPipeError, ConnectionResetError):
                        break
                    rem -= len(chunk)
                    self._touch(len(chunk))

    class ThreadingHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
        daemon_threads = True
        allow_reuse_address = True

    httpd = ThreadingHTTPServer(("0.0.0.0", http_port_req), RangeHandler)
    http_port = httpd.server_address[1]
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()

    try:
        pkg_url = f"http://{pc_ip}:{http_port}/{pkg_name}"
        reply = _rpi_post("/api/install", {"type": "direct", "packages": [pkg_url]})
        if '"fail"' in reply:
            # 0x80990015: same version already installed -> pass uninstall_title_id.
            return f"{uninstall_note}RPI install FAILED ({pkg_url}) -> {reply}"
        # Wait for PS4 BGFT to finish fetching the PKG (idle for 5s after full transfer, or timeout).
        deadline = time.monotonic() + serve_timeout
        while time.monotonic() < deadline:
            time.sleep(0.5)
            with state_lock:
                got = state["got_request"]
                sent = state["bytes_sent"]
                idle = time.monotonic() - state["last_activity"]
            if got and sent >= pkg_size and idle >= 3.0:
                break
            # BGFT doesn't always fetch every byte (it can skip ranges it
            # already has), so a long quiet spell also means it is done.
            if got and idle >= 10.0:
                break
        with state_lock:
            sent_final = state["bytes_sent"]
        return f"{uninstall_note}RPI install requested ({pkg_url}, served {sent_final}/{pkg_size} bytes) -> {reply}"
    finally:
        httpd.shutdown()
        httpd.server_close()


def _launcher_cmd(host: str, cmd: str, port: int = DEFAULT_LAUNCHER_PORT, timeout: float = 10.0) -> str:
    with socket.create_connection((host, port), timeout=timeout) as s:
        s.settimeout(timeout)
        s.sendall((cmd.strip() + "\n").encode("utf-8"))
        chunks: List[bytes] = []
        while True:
            try:
                data = s.recv(4096)
            except socket.timeout:
                break
            if not data:
                break
            chunks.append(data)
            if b"\n" in data:
                break
        return b"".join(chunks).decode("utf-8", errors="replace").strip()


@server.tool(
    name="ps4_launch",
    description="Launch or resume an installed PS4 title by Title ID (e.g. 'THES00001' or 'FLTZ00003') via the ps4_launcher_daemon (port 9099).",
    properties={
        "title_id": {"type": "string", "description": "PS4 Title ID (e.g. 'THES00001' for Theseus, 'FLTZ00003' for RPI)"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"Launcher daemon TCP port (default: {DEFAULT_LAUNCHER_PORT})"},
    },
    required=["title_id"],
)
def tool_launch(args: Dict[str, Any]) -> str:
    tid = str(args["title_id"]).strip().upper()
    if not re.fullmatch(r"[A-Z0-9]{9}", tid):
        raise ValueError(f"Invalid PS4 Title ID: {tid!r}")
    return _launcher_cmd(_host(args), f"LAUNCH {tid}", int(args.get("port", DEFAULT_LAUNCHER_PORT)))


@server.tool(
    name="ps4_kill",
    description="Kill a running PS4 app by Title ID, 'BIG', or 'MINI' via the ps4_launcher_daemon (port 9099).",
    properties={
        "target": {"type": "string", "description": "Title ID (e.g. 'THES00001'), 'BIG', or 'MINI'"},
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"Launcher daemon TCP port (default: {DEFAULT_LAUNCHER_PORT})"},
    },
    required=["target"],
)
def tool_kill(args: Dict[str, Any]) -> str:
    target = str(args["target"]).strip().upper()
    return _launcher_cmd(_host(args), f"KILL {target}", int(args.get("port", DEFAULT_LAUNCHER_PORT)))


@server.tool(
    name="ps4_app_status",
    description="Query active BigApp and MiniApp Title IDs via the ps4_launcher_daemon (port 9099).",
    properties={
        "host": {"type": "string", "description": f"PS4 IP address (default: {DEFAULT_HOST})"},
        "port": {"type": "integer", "description": f"Launcher daemon TCP port (default: {DEFAULT_LAUNCHER_PORT})"},
    },
)
def tool_app_status(args: Dict[str, Any]) -> str:
    return _launcher_cmd(_host(args), "STATUS", int(args.get("port", DEFAULT_LAUNCHER_PORT)))


if __name__ == "__main__":
    server.run()
