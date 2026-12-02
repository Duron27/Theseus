#!/usr/bin/env python3
"""Self-test for xbox360_mcp.py and ps4_mcp.py (no real consoles required)."""

import json
import os
import socket
import subprocess
import sys
import threading
import time

DIR = os.path.dirname(os.path.abspath(__file__))


def rpc_call(proc: subprocess.Popen, req: dict) -> dict:
    proc.stdin.write((json.dumps(req) + "\n").encode("utf-8"))
    proc.stdin.flush()
    line = proc.stdout.readline()
    assert line, "server exited without responding"
    return json.loads(line.decode("utf-8"))


def test_server_handshake(script: str, expected_name: str, expected_tools: set) -> None:
    proc = subprocess.Popen(
        [sys.executable, os.path.join(DIR, script)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        r = rpc_call(proc, {
            "jsonrpc": "2.0",
            "id": 1,
            "method": "initialize",
            "params": {"protocolVersion": "2025-03-26", "capabilities": {}},
        })
        assert r["result"]["serverInfo"]["name"] == expected_name
        assert r["result"]["protocolVersion"] == "2025-03-26"

        # Notification: must not send a reply.
        proc.stdin.write((json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n").encode("utf-8"))
        proc.stdin.flush()

        r = rpc_call(proc, {"jsonrpc": "2.0", "id": 2, "method": "ping"})
        assert r["result"] == {}

        r = rpc_call(proc, {"jsonrpc": "2.0", "id": 3, "method": "tools/list"})
        names = {t["name"] for t in r["result"]["tools"]}
        assert expected_tools.issubset(names), f"missing tools: {expected_tools - names}"
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)
        assert proc.returncode == 0, proc.stderr.read().decode()


def test_safety_guards() -> None:
    sys.path.insert(0, DIR)
    import xbox360_mcp
    import ps4_mcp

    # Xbox 360: only Hdd1/Games/OG XboX is writable.
    assert xbox360_mcp._assert_writable_path("/Hdd1/Games/OG XboX/xeloader.xex") == "/Hdd1/Games/OG XboX/xeloader.xex"
    for bad in ("/Hdd1/Games/Morrowind Game of the Year/Default.xbe", "/HddX/Compatibility/foo", "/Hdd1/Games/OG XboX/../other"):
        try:
            xbox360_mcp._assert_writable_path(bad)
            raise AssertionError(f"should have blocked {bad}")
        except ValueError:
            pass

    # PS4: system partitions must be blocked; /data and /mnt/usb0 allowed.
    assert ps4_mcp._assert_safe_write_path("/data/pkg/theseus.pkg") == "/data/pkg/theseus.pkg"
    assert ps4_mcp._assert_safe_write_path("/mnt/usb0/theseus.pkg") == "/mnt/usb0/theseus.pkg"
    for bad in ("/system/common/lib/foo", "/preinst/bar", "/data/../system/x"):
        try:
            ps4_mcp._assert_safe_write_path(bad)
            raise AssertionError(f"should have blocked {bad}")
        except ValueError:
            pass


def test_mock_klog_and_xbdm() -> None:
    sys.path.insert(0, DIR)
    import xbox360_mcp
    import ps4_mcp

    # Mock openxbdm server on localhost.
    xbdm_srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    xbdm_srv.bind(("127.0.0.1", 0))
    xbdm_port = xbdm_srv.getsockname()[1]
    xbdm_srv.listen(1)

    def serve_xbdm() -> None:
        conn, _ = xbdm_srv.accept()
        with conn:
            conn.sendall(b"201- connected\r\n")
            data = conn.recv(1024)
            if b"threads" in data:
                conn.sendall(b"202- multiline response follows\r\n1234\r\n.\r\n")
        xbdm_srv.close()

    t1 = threading.Thread(target=serve_xbdm, daemon=True)
    t1.start()
    with xbox360_mcp.XbdmClient("127.0.0.1", port=xbdm_port) as cli:
        res = cli.cmd("threads")
        assert res == ["202- multiline response follows", "1234"], res
    t1.join(timeout=2)

    # Mock GoldHEN Klog TCP server on localhost.
    klog_srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    klog_srv.bind(("127.0.0.1", 0))
    klog_port = klog_srv.getsockname()[1]
    klog_srv.listen(1)

    def serve_klog() -> None:
        conn, _ = klog_srv.accept()
        with conn:
            conn.sendall(b"[theseus] Vulkan init OK\n[theseus] READY\n")
            time.sleep(0.1)
        klog_srv.close()

    t2 = threading.Thread(target=serve_klog, daemon=True)
    t2.start()
    out = ps4_mcp.tool_klog_capture({
        "host": "127.0.0.1",
        "port": klog_port,
        "duration_seconds": 3,
        "stop_regex": "READY",
    })
    assert "matched stop_regex" in out and "[theseus] Vulkan init OK" in out, out
    t2.join(timeout=2)


if __name__ == "__main__":
    test_server_handshake(
        "xbox360_mcp.py",
        "xbox360-mcp",
        {
            "xbox360_status",
            "xbox360_xbdm_cmd",
            "xbox360_launch",
            "xbox360_reboot",
            "xbox360_threads",
            "xbox360_read_mem",
            "xbox360_screenshot",
            "xbox360_ftp_list",
            "xbox360_ftp_download",
            "xbox360_ftp_upload",
            "xbox360_push_xeloader",
            "xbox360_netlog_capture",
        },
    )
    test_server_handshake(
        "ps4_mcp.py",
        "ps4-mcp",
        {
            "ps4_status",
            "ps4_ftp_list",
            "ps4_ftp_upload",
            "ps4_ftp_upload_dir",
            "ps4_ftp_download",
            "ps4_ftp_mkdir",
            "ps4_ftp_delete",
            "ps4_deploy_pkg",
            "ps4_klog_capture",
            "ps4_send_payload",
            "ps4_rpi_install",
        },
    )
    test_safety_guards()
    test_mock_klog_and_xbdm()
    print("ALL MCP SELF-TESTS PASSED")
