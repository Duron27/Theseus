# Console MCP Servers (`xbox360-mcp` & `ps4-mcp`)

Zero-dependency Python 3 stdio MCP servers for deploying, inspecting, and debugging on a real **RGH Xbox 360** and a **jailbroken PlayStation 4 (GoldHEN)**.

## Registration (Antigravity CLI / IDE)

Merge [mcp_config.example.json](mcp_config.example.json) into `~/.gemini/config/mcp_config.json`:

```json
{
  "mcpServers": {
    "xbox360": {
      "command": "python3",
      "args": ["/path/to/Theseus-allinone/tools/mcp/xbox360_mcp.py"],
      "env": {
        "XENON_HOST": "192.168.1.65",
        "XENON_FTP_USER": "xboxftp",
        "XENON_FTP_PASS": "xboxftp",
        "XELOADER_ELF": "/path/to/xbeloader/bin/xeloader.elf"
      }
    },
    "ps4": {
      "command": "python3",
      "args": ["/path/to/Theseus-allinone/tools/mcp/ps4_mcp.py"],
      "env": {
        "PS4_HOST": "192.168.1.111",
        "PS4_FTP_PORT": "2121"
      }
    }
  }
}
```

## Xbox 360 (`xbox360_mcp.py`)

Defaults: `192.168.1.65`, openxbdm port `730`, Aurora FTP port `21` (`xboxftp:xboxftp`), UDP net_log port `7371`, writable folder `/Hdd1/Games/OG XboX`.

| Tool | Description |
|---|---|
| `xbox360_status` | Probes openxbdm and Aurora FTP connectivity and running title/threads |
| `xbox360_xbdm_cmd` | Sends a raw openxbdm command (`modules`, `threads`, `xbeinfo running`, etc.) |
| `xbox360_launch` | Launches an XEX via `magicboot` (default `xeloader.xex`) |
| `xbox360_reboot` | Returns to Aurora dashboard via `magicboot` |
| `xbox360_threads` | Lists title threads with hardware thread, priority, and resolved symbol |
| `xbox360_read_mem` | Reads console memory via `getmem` (hex + ASCII dump) |
| `xbox360_screenshot` | Untiles front buffer to PNG (whole frame via `present` symbol, or xbdm fallback) |
| `xbox360_ftp_list` | Lists a console directory over Aurora FTP |
| `xbox360_ftp_download` | Downloads a file or reads tail lines of a text log (`xeloader.log`) |
| `xbox360_ftp_upload` | Uploads a file (write-guarded to `/Hdd1/Games/OG XboX`) |
| `xbox360_push_xeloader` | Pushes `xeloader.xex`, `xeloader.cfg`, and `net_log.txt` |
| `xbox360_netlog_capture` | Captures live UDP `net_log` lines on port `7371` |

## PlayStation 4 (`ps4_mcp.py`)

Defaults: `192.168.1.111`, GoldHEN FTP port `2121`, Klog port `3232`, BinLoader port `9090`, Remote Package Installer port `12800`. FTP writes and deletes are restricted to `/data`, `/mnt/usb*`, `/user/data`, `/user/home`, and `/tmp`.

| Tool | Description |
|---|---|
| `ps4_status` | Probes GoldHEN FTP (`2121`), Klog (`3232`), BinLoader (`9090`), and RPI (`12800`) |
| `ps4_ftp_list` | Lists a directory on the PS4 over GoldHEN FTP |
| `ps4_ftp_upload` | Uploads a file to a safe writable path on the PS4 |
| `ps4_ftp_upload_dir` | Recursively uploads a local directory to the PS4 |
| `ps4_ftp_download` | Downloads a file or returns tail lines of a text/log file |
| `ps4_ftp_mkdir` | Creates a directory under a safe writable PS4 path |
| `ps4_ftp_delete` | Deletes a file under a safe writable PS4 path |
| `ps4_deploy_pkg` | Uploads a `.pkg` to `/data/pkg/` ready for GoldHEN Package Installer |
| `ps4_klog_capture` | Streams live GoldHEN Klog output over TCP port `3232` |
| `ps4_send_payload` | Sends a `.bin`/`.elf` payload to GoldHEN BinLoader (`9090`) |
| `ps4_rpi_install` | Serves a local `.pkg` over HTTP and triggers RPI (`12800`) |

## Self-Test

```sh
python3 tools/mcp/test_mcp.py
```
