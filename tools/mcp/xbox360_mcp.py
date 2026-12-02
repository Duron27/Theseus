#!/usr/bin/env python3
"""MCP server for an RGH Xbox 360 running Aurora + openxbdm.

Environment variables:
  XENON_HOST        Console IP address (default: 192.168.1.65)
  XENON_XBDM_PORT   openxbdm TCP port (default: 730)
  XENON_FTP_PORT    Aurora FTP port (default: 21)
  XENON_FTP_USER    FTP username (default: xboxftp)
  XENON_FTP_PASS    FTP password (default: xboxftp)
  XENON_WORK_DIR    Writable console folder (default: /Hdd1/Games/OG XboX)
  XENON_NETLOG_PORT UDP log port for xsdk net_log (default: 7371)
  XELOADER_ELF      Path to xeloader.elf for symbol resolution / whole-frame screenshots
  XSDK_NM           Path to powerpc-xsdk-elf-gcc-nm (default: ~/xsdk-gcc/bin/powerpc-xsdk-elf-gcc-nm)
"""

import bisect
import ftplib
import hashlib
import io
import os
import posixpath
import re
import socket
import subprocess
import sys
import time
from typing import Any, Dict, List, Optional, Tuple

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_stdio import McpServer, image_and_text_result, text_result

DEFAULT_HOST = os.environ.get("XENON_HOST", "192.168.1.65")
DEFAULT_XBDM_PORT = int(os.environ.get("XENON_XBDM_PORT", "730"))
DEFAULT_FTP_PORT = int(os.environ.get("XENON_FTP_PORT", "21"))
DEFAULT_FTP_USER = os.environ.get("XENON_FTP_USER", "xboxftp")
DEFAULT_FTP_PASS = os.environ.get("XENON_FTP_PASS", "xboxftp")
DEFAULT_WORK_DIR = os.environ.get("XENON_WORK_DIR", "/Hdd1/Games/OG XboX")
DEFAULT_NETLOG_PORT = int(os.environ.get("XENON_NETLOG_PORT", "7371"))
DEFAULT_XBDM_DIR = r"Hdd:\Games\OG XboX"
DEFAULT_NM = os.environ.get(
    "XSDK_NM", os.path.expanduser("~/xsdk-gcc/bin/powerpc-xsdk-elf-gcc-nm")
)


def _host(args: Dict[str, Any]) -> str:
    return str(args.get("host") or DEFAULT_HOST)


def _norm_ftp_path(path: str) -> str:
    p = path.replace("\\", "/")
    if not p.startswith("/"):
        p = "/" + p
    return posixpath.normpath(p)


def _assert_writable_path(path: str) -> str:
    norm = _norm_ftp_path(path)
    work = _norm_ftp_path(DEFAULT_WORK_DIR)
    if norm.lower() != work.lower() and not norm.lower().startswith(work.lower() + "/"):
        raise ValueError(
            f"Refusing write/delete outside Xbox 360 work folder ({work}): {norm}"
        )
    return norm


def _local_ip_for(target_host: str) -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((target_host, 730))
        return s.getsockname()[0]
    finally:
        s.close()


class XbdmClient:
    def __init__(self, host: str = DEFAULT_HOST, port: int = DEFAULT_XBDM_PORT, timeout: float = 5.0):
        self.sock = socket.create_connection((host, port), timeout)
        self.sock.settimeout(timeout)
        self.buf = b""
        self.banner = self.line()

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def __enter__(self) -> "XbdmClient":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def line(self) -> str:
        while b"\r\n" not in self.buf:
            data = self.sock.recv(65536)
            if not data:
                raise EOFError("openxbdm connection closed")
            self.buf += data
        l, self.buf = self.buf.split(b"\r\n", 1)
        return l.decode("utf-8", errors="replace")

    def cmd(self, text: str) -> List[str]:
        self.sock.sendall(text.encode("utf-8") + b"\r\n")
        first = self.line()
        lines = [first]
        if first.startswith("202"):
            while True:
                l = self.line()
                if l == ".":
                    break
                lines.append(l)
        return lines

    def getmem(self, addr: int, length: int) -> bytes:
        out = bytearray()
        for a in range(addr, addr + length, 0x10000):
            n = min(0x10000, addr + length - a)
            self.sock.sendall(f"getmem addr=0x{a:X} length=0x{n:X}\r\n".encode("ascii"))
            first = self.line()
            if not first.startswith("202"):
                raise RuntimeError(f"getmem refused at 0x{a:X}: {first}")
            hexs = []
            while True:
                l = self.line()
                if l == ".":
                    break
                hexs.append(l)
            h = "".join(hexs)
            if "?" in h:
                raise RuntimeError(f"unreadable memory at 0x{a:X}")
            out += bytes.fromhex(h)
        return bytes(out)


def _ftp_connect(host: str, port: int = DEFAULT_FTP_PORT, timeout: float = 10.0) -> ftplib.FTP:
    ftp = ftplib.FTP()
    ftp.connect(host, port, timeout=timeout)
    ftp.login(DEFAULT_FTP_USER, DEFAULT_FTP_PASS)
    ftp.set_pasv(True)
    return ftp


def _ftp_makedirs(ftp: ftplib.FTP, remote_dir: str) -> None:
    parts = [p for p in _norm_ftp_path(remote_dir).split("/") if p]
    cur = ""
    for p in parts:
        cur += "/" + p
        try:
            ftp.mkd(cur)
        except ftplib.error_perm:
            pass


def _load_elf_symbols(elf_path: str) -> Optional[Tuple[List[int], List[str]]]:
    if not elf_path or not os.path.isfile(elf_path) or not os.path.isfile(DEFAULT_NM):
        return None
    out = subprocess.run([DEFAULT_NM, "-n", "-C", elf_path], capture_output=True, text=True).stdout
    addrs: List[int] = []
    names: List[str] = []
    for l in out.splitlines():
        m = re.match(r"([0-9a-f]{8}) [tTwW] (.*)", l)
        if m:
            addrs.append(int(m.group(1), 16))
            names.append(m.group(2))
    return addrs, names


def _sym_name(syms: Optional[Tuple[List[int], List[str]]], addr: int) -> str:
    if not addr:
        return "?"
    if addr < 0x82000000:
        return f"kernel/xam 0x{addr:08X}"
    if not syms:
        return f"0x{addr:08X}"
    addrs, names = syms
    i = bisect.bisect_right(addrs, addr) - 1
    return names[i] if i >= 0 else f"0x{addr:08X}"


def _untile_360(fb: bytes, w: int, h: int) -> bytes:
    import numpy as np
    from PIL import Image

    aw = (w + 31) & ~31
    y, x = np.mgrid[0:h, 0:w]
    lb = 2
    macro = ((x >> 5) + (y >> 5) * (aw >> 5)) << (lb + 7)
    micro = ((x & 7) + ((y & 0xE) << 2)) << lb
    off = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4)
    off = (
        ((off & ~0x1FF) << 3)
        + ((y & 16) << 7)
        + ((off & 0x1C0) << 2)
        + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)
        + (off & 0x3F)
    )
    raw = np.frombuffer(fb, dtype=np.uint8)
    off = np.clip(off, 0, len(raw) - 4)
    rgb = np.stack([raw[off + 2], raw[off + 1], raw[off]], axis=-1).astype(np.uint8)
    buf = io.BytesIO()
    Image.fromarray(rgb, "RGB").save(buf, format="PNG")
    return buf.getvalue()


def _capture_screenshot(host: str, elf_path: Optional[str]) -> Tuple[bytes, int, int, str]:
    # Attempt whole-frame untile via xsdk `present` struct if ELF + nm exist.
    if elf_path and os.path.isfile(elf_path) and os.path.isfile(DEFAULT_NM):
        try:
            sym = subprocess.run([DEFAULT_NM, elf_path], capture_output=True, text=True).stdout
            m = re.search(r"^([0-9a-f]{8}) [bBdD] present$", sym, re.M)
            if m:
                with XbdmClient(host, timeout=10.0) as x:
                    p_addr, p_count, p_w, p_h, p_shown, shown_sz, p_flipped = (
                        16, 32, 40, 44, 136, 60, 384
                    )
                    st = x.getmem(int(m.group(1), 16), p_flipped + 4)
                    u32 = lambda o: int.from_bytes(st[o : o + 4], "big")
                    count, w, h, flipped = u32(p_count), u32(p_w), u32(p_h), u32(p_flipped)
                    if 1 <= count <= 4 and 0 < w <= 1920 and 0 < h <= 1080:
                        virt = [u32(4 * i) for i in range(count)]
                        phys = [u32(p_addr + 4 * i) for i in range(count)]
                        idx = count - 1
                        if flipped:
                            shown = u32(p_shown + shown_sz * ((flipped - 1) % 4))
                            idx = phys.index(shown) if shown in phys else (flipped - 1) % count
                        hp = (h + 31) & ~31
                        fb = x.getmem(virt[idx], ((w + 31) & ~31) * hp * 4)
                        png = _untile_360(fb, w, h)
                        return png, w, h, f"whole frame (buffer {idx}/{count}, flip {flipped})"
        except Exception:
            pass

    # Fallback: xbdm screenshot command.
    with XbdmClient(host, timeout=15.0) as x:
        x.sock.sendall(b"screenshot\r\n")
        first = x.line()
        if not first.startswith("203"):
            raise RuntimeError(f"xbdm screenshot failed: {first}")
        hdr = {k: int(v, 16) for k, v in re.findall(r"(\w+)=0x([0-9a-fA-F]+)", x.line())}
        size = hdr["framebuffersize"]
        w = 1280
        h = (size // (w * 4) // 32) * 32
        while len(x.buf) < size:
            d = x.sock.recv(1 << 20)
            if not d:
                break
            x.buf += d
        png = _untile_360(x.buf[:size], w, h)
        return png, w, h, "xbdm screenshot (top rows only)"


server = McpServer(
    name="xbox360-mcp",
    version="1.0.0",
    instructions=(
        f"Controls an RGH Xbox 360 at {DEFAULT_HOST} over openxbdm (port {DEFAULT_XBDM_PORT}), "
        f"Aurora FTP (port {DEFAULT_FTP_PORT}), and xsdk UDP net_log (port {DEFAULT_NETLOG_PORT}). "
        f"FTP writes are restricted to {DEFAULT_WORK_DIR}."
    ),
)


@server.tool(
    name="xbox360_status",
    description="Check connectivity to the Xbox 360 (openxbdm port 730 and Aurora FTP port 21) and query active threads.",
    properties={
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
)
def tool_status(args: Dict[str, Any]) -> Dict[str, Any]:
    host = _host(args)
    status: Dict[str, Any] = {"host": host, "xbdm": {}, "ftp": {}}
    try:
        with XbdmClient(host, timeout=3.0) as x:
            threads = x.cmd("threads")
            xbe = x.cmd("xbeinfo running")
            status["xbdm"] = {
                "reachable": True,
                "banner": x.banner,
                "thread_count": max(0, len(threads) - 1),
                "xbeinfo": xbe,
            }
    except Exception as exc:
        status["xbdm"] = {"reachable": False, "error": str(exc)}

    try:
        ftp = _ftp_connect(host, timeout=3.0)
        try:
            welcome = ftp.getwelcome()
        finally:
            ftp.quit()
        status["ftp"] = {"reachable": True, "welcome": welcome}
    except Exception as exc:
        status["ftp"] = {"reachable": False, "error": str(exc)}
    return status


@server.tool(
    name="xbox360_xbdm_cmd",
    description="Send a raw openxbdm command (port 730) to the Xbox 360 and return the response lines.",
    properties={
        "command": {"type": "string", "description": "openxbdm command (e.g. 'modules', 'threads', 'xbeinfo running')"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
    required=["command"],
)
def tool_xbdm_cmd(args: Dict[str, Any]) -> str:
    with XbdmClient(_host(args)) as x:
        return "\n".join(x.cmd(str(args["command"])))


@server.tool(
    name="xbox360_launch",
    description="Launch an XEX on the Xbox 360 via openxbdm magicboot.",
    properties={
        "xex": {"type": "string", "description": "XEX filename under Hdd:\\Games\\OG XboX (default: xeloader.xex)"},
        "directory": {"type": "string", "description": f"Working directory on console (default: {DEFAULT_XBDM_DIR})"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
)
def tool_launch(args: Dict[str, Any]) -> str:
    xex = str(args.get("xex") or "xeloader.xex")
    directory = str(args.get("directory") or DEFAULT_XBDM_DIR).rstrip("\\")
    title = xex if ":" in xex else f"{directory}\\{xex}"
    with XbdmClient(_host(args)) as x:
        return "\n".join(x.cmd(f'magicboot title="{title}" directory="{directory}\\"'))


@server.tool(
    name="xbox360_reboot",
    description="Return the Xbox 360 to the dashboard (Aurora) via openxbdm magicboot.",
    properties={
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
)
def tool_reboot(args: Dict[str, Any]) -> str:
    with XbdmClient(_host(args)) as x:
        return "\n".join(x.cmd("magicboot"))


@server.tool(
    name="xbox360_threads",
    description="List active title threads on the Xbox 360 (ID, hardware thread, priority, start address/symbol).",
    properties={
        "elf_path": {"type": "string", "description": "Optional xeloader.elf path for symbol resolution"},
        "all_threads": {"type": "boolean", "description": "Include system/kernel threads (< 0x82000000), default false"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
)
def tool_threads(args: Dict[str, Any]) -> str:
    elf = args.get("elf_path") or os.environ.get("XELOADER_ELF", "")
    show_all = bool(args.get("all_threads", False))
    syms = _load_elf_symbols(str(elf))
    lines = []
    with XbdmClient(_host(args)) as x:
        tids = [int(t) & 0xFFFFFFFF for t in x.cmd("threads")[1:]]
        for t in tids:
            raw = x.cmd(f"threadinfo thread=0x{t:X}")[1:]
            kv = {k: int(v, 16) for l in raw for k, v in re.findall(r"(\w+)=0[xq]([0-9a-fA-F]+)", l)}
            start = kv.get("start", 0)
            if not show_all and start < 0x82000000:
                continue
            lines.append(
                f"0x{t:08X}  hw={kv.get('proc', -1)}  prio={kv.get('priority', -1):2d}  "
                f"start={_sym_name(syms, start)} (0x{start:08X})"
            )
    return "\n".join(lines) if lines else "No matching threads."


@server.tool(
    name="xbox360_read_mem",
    description="Read memory from the Xbox 360 via openxbdm getmem and return a hex+ASCII dump (max 4096 bytes).",
    properties={
        "address": {"type": "string", "description": "Hex or decimal address (e.g. '0x82000000')"},
        "length": {"type": "integer", "description": "Number of bytes to read (1..4096, default 256)"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
    required=["address"],
)
def tool_read_mem(args: Dict[str, Any]) -> str:
    addr = int(str(args["address"]), 0)
    length = max(1, min(4096, int(args.get("length", 256))))
    with XbdmClient(_host(args)) as x:
        data = x.getmem(addr, length)
    rows = []
    for off in range(0, len(data), 16):
        chunk = data[off : off + 16]
        hex_part = " ".join(f"{b:02X}" for b in chunk)
        asc_part = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        rows.append(f"{addr + off:08X}: {hex_part:<47}  |{asc_part}|")
    return "\n".join(rows)


@server.tool(
    name="xbox360_screenshot",
    description="Capture the Xbox 360 front buffer over openxbdm, untile to PNG, optionally save to disk, and return the image.",
    properties={
        "out_path": {"type": "string", "description": "Optional local PNG path to save the screenshot"},
        "elf_path": {"type": "string", "description": "Optional xeloader.elf path for full-frame untiled capture"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
)
def tool_screenshot(args: Dict[str, Any]) -> Dict[str, Any]:
    elf = args.get("elf_path") or os.environ.get("XELOADER_ELF", "")
    png, w, h, how = _capture_screenshot(_host(args), str(elf) if elf else None)
    out_path = args.get("out_path")
    saved = ""
    if out_path:
        os.makedirs(os.path.dirname(os.path.abspath(str(out_path))), exist_ok=True)
        with open(str(out_path), "wb") as f:
            f.write(png)
        saved = f" -> {out_path}"
    return image_and_text_result(png, f"Xbox 360 screenshot {w}x{h} ({how}){saved}")


@server.tool(
    name="xbox360_ftp_list",
    description="List files in a directory on the Xbox 360 via Aurora FTP (read-only allowed anywhere).",
    properties={
        "remote_dir": {"type": "string", "description": f"Remote directory (default: {DEFAULT_WORK_DIR})"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
)
def tool_ftp_list(args: Dict[str, Any]) -> str:
    remote_dir = _norm_ftp_path(str(args.get("remote_dir") or DEFAULT_WORK_DIR))
    ftp = _ftp_connect(_host(args))
    lines: List[str] = []
    try:
        ftp.cwd(remote_dir)
        ftp.retrlines("LIST", lines.append)
    finally:
        ftp.quit()
    return "\n".join(lines) if lines else f"(empty: {remote_dir})"


@server.tool(
    name="xbox360_ftp_download",
    description="Download a file from the Xbox 360 over Aurora FTP (or read tail lines of a text log like xeloader.log).",
    properties={
        "remote_path": {"type": "string", "description": "Remote file path (e.g. '/Hdd1/Games/OG XboX/xeloader.log')"},
        "local_path": {"type": "string", "description": "Optional local destination path; if omitted, returns text content"},
        "tail_lines": {"type": "integer", "description": "When returning text, return only the last N lines (default 200)"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
    required=["remote_path"],
)
def tool_ftp_download(args: Dict[str, Any]) -> str:
    remote = _norm_ftp_path(str(args["remote_path"]))
    local_path = args.get("local_path")
    ftp = _ftp_connect(_host(args))
    buf = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {remote}", buf.write)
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
    name="xbox360_ftp_upload",
    description=f"Upload a local file to the Xbox 360 over Aurora FTP (restricted to {DEFAULT_WORK_DIR}).",
    properties={
        "local_path": {"type": "string", "description": "Local file to upload"},
        "remote_path": {"type": "string", "description": f"Remote destination under {DEFAULT_WORK_DIR}"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
    required=["local_path", "remote_path"],
)
def tool_ftp_upload(args: Dict[str, Any]) -> str:
    local_path = str(args["local_path"])
    if not os.path.isfile(local_path):
        raise FileNotFoundError(f"Local file not found: {local_path}")
    remote = _assert_writable_path(str(args["remote_path"]))
    ftp = _ftp_connect(_host(args))
    try:
        _ftp_makedirs(ftp, posixpath.dirname(remote))
        with open(local_path, "rb") as f:
            ftp.storbinary(f"STOR {remote}", f)
    finally:
        ftp.quit()
    size = os.path.getsize(local_path)
    return f"Uploaded {local_path} ({size} bytes) -> {remote}"


@server.tool(
    name="xbox360_push_xeloader",
    description=(
        "Upload xeloader.xex, xeloader.cfg, and net_log.txt to the Xbox 360 work folder. "
        "Does not auto-reboot by default to avoid black-screen launches."
    ),
    properties={
        "xex_path": {"type": "string", "description": "Local path to xbeloader-interp.xex / xeloader.xex"},
        "game_xbe": {"type": "string", "description": "Console XBE path (e.g. 'hdd:\\Games\\Morrowind Game of the Year\\Default.xbe')"},
        "env": {"type": "string", "description": "Extra space-separated KEY=VALUE env vars for xeloader.cfg"},
        "seconds": {"type": "integer", "description": "RECOMP_EXIT_AFTER timeout in seconds (default: 160)"},
        "netlog_port": {"type": "integer", "description": f"UDP port for net_log.txt (default: {DEFAULT_NETLOG_PORT})"},
        "host": {"type": "string", "description": f"Console IP (default: {DEFAULT_HOST})"},
    },
    required=["xex_path", "game_xbe"],
)
def tool_push_xeloader(args: Dict[str, Any]) -> str:
    host = _host(args)
    xex_path = str(args["xex_path"])
    if not os.path.isfile(xex_path):
        raise FileNotFoundError(f"XEX not found: {xex_path}")
    game_xbe = str(args["game_xbe"])
    seconds = int(args.get("seconds", 160))
    extra_env = str(args.get("env") or "").split()
    netlog_port = int(args.get("netlog_port", DEFAULT_NETLOG_PORT))

    base_env = [
        "RECOMP_XBOX_ROOT=game:",
        "RECOMP_FB_WINDOW=1",
        "RECOMP_VULKAN=1",
        "RECOMP_PB_EXEC=1",
        "RECOMP_VK_SCALE=1",
        "RECOMP_FXAA=0",
        "RECOMP_USB=1",
        "RECOMP_GUEST_CPUS=one",
        f"RECOMP_EXIT_AFTER={seconds}",
    ] + extra_env
    cfg_bytes = (
        "# xeloader: the XBE to run, then KEY=VALUE options\r\n"
        + game_xbe + "\r\n"
        + "\r\n".join(base_env) + "\r\n"
    ).encode("utf-8")

    pc_ip = _local_ip_for(host)
    netlog_bytes = f"{pc_ip} {netlog_port}\r\n".encode("ascii")

    with open(xex_path, "rb") as f:
        xex_bytes = f.read()
    md5 = hashlib.md5(xex_bytes).hexdigest()[:8]

    work = _norm_ftp_path(DEFAULT_WORK_DIR)
    ftp = _ftp_connect(host)
    try:
        _ftp_makedirs(ftp, work)
        ftp.storbinary(f"STOR {work}/xeloader.xex", io.BytesIO(xex_bytes))
        ftp.storbinary(f"STOR {work}/xeloader.cfg", io.BytesIO(cfg_bytes))
        ftp.storbinary(f"STOR {work}/net_log.txt", io.BytesIO(netlog_bytes))
    finally:
        ftp.quit()

    return (
        f"Pushed xeloader.xex (md5 {md5}, {len(xex_bytes)} bytes), xeloader.cfg ({game_xbe}), "
        f"and net_log.txt ({pc_ip}:{netlog_port}) to {host}:{work}. "
        "Launch with xbox360_launch."
    )


@server.tool(
    name="xbox360_netlog_capture",
    description="Listen on UDP port 7371 for live Xbox 360 xsdk net_log output for a bounded duration or until a pattern matches.",
    properties={
        "duration_seconds": {"type": "number", "description": "Maximum capture time in seconds (1..300, default 15)"},
        "port": {"type": "integer", "description": f"UDP port to bind (default: {DEFAULT_NETLOG_PORT})"},
        "stop_regex": {"type": "string", "description": "Optional regex; stops capture as soon as a line matches"},
        "out_path": {"type": "string", "description": "Optional local file path to save the full captured log"},
        "max_lines": {"type": "integer", "description": "Max lines returned in tool output (default 200)"},
    },
)
def tool_netlog_capture(args: Dict[str, Any]) -> str:
    duration = max(1.0, min(300.0, float(args.get("duration_seconds", 15.0))))
    port = int(args.get("port", DEFAULT_NETLOG_PORT))
    stop_re = re.compile(str(args["stop_regex"])) if args.get("stop_regex") else None
    out_path = args.get("out_path")
    max_lines = int(args.get("max_lines", 200))

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", port))
    sock.settimeout(0.5)

    captured: List[str] = []
    deadline = time.monotonic() + duration
    matched = False
    try:
        while time.monotonic() < deadline:
            try:
                data, _addr = sock.recvfrom(65535)
            except socket.timeout:
                continue
            text = data.decode("utf-8", errors="replace")
            for line in text.splitlines():
                captured.append(line)
                if stop_re and stop_re.search(line):
                    matched = True
                    break
            if matched:
                break
    finally:
        sock.close()

    if out_path:
        os.makedirs(os.path.dirname(os.path.abspath(str(out_path))), exist_ok=True)
        with open(str(out_path), "w", encoding="utf-8") as f:
            f.write("\n".join(captured) + ("\n" if captured else ""))

    shown = captured[-max_lines:] if max_lines > 0 and len(captured) > max_lines else captured
    hdr = f"[net_log UDP :{port}] captured {len(captured)} lines"
    if matched:
        hdr += " (matched stop_regex)"
    if out_path:
        hdr += f" -> {out_path}"
    return hdr + ("\n" + "\n".join(shown) if shown else "\n(no packets received)")


if __name__ == "__main__":
    server.run()
