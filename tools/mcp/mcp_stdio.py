"""Minimal, zero-dependency Python 3 stdlib MCP server over stdio (JSON-RPC 2.0).

Supports MCP protocol versions 2025-03-26 and 2024-11-05 (initialize,
notifications/initialized, ping, tools/list, tools/call).
"""

import base64
import json
import sys
import traceback
from dataclasses import dataclass, field
from typing import Any, Callable, Dict, List, Optional


SUPPORTED_PROTOCOL_VERSIONS = ("2025-03-26", "2024-11-05")


@dataclass
class Tool:
    name: str
    description: str
    input_schema: Dict[str, Any]
    handler: Callable[[Dict[str, Any]], Any]


def text_result(text: str, is_error: bool = False) -> Dict[str, Any]:
    res: Dict[str, Any] = {
        "content": [{"type": "text", "text": text}],
    }
    if is_error:
        res["isError"] = True
    return res


def image_and_text_result(png_bytes: bytes, text: str) -> Dict[str, Any]:
    return {
        "content": [
            {"type": "text", "text": text},
            {
                "type": "image",
                "data": base64.b64encode(png_bytes).decode("ascii"),
                "mimeType": "image/png",
            },
        ]
    }


class McpServer:
    def __init__(self, name: str, version: str = "1.0.0", instructions: str = ""):
        self.name = name
        self.version = version
        self.instructions = instructions
        self._tools: Dict[str, Tool] = {}

    def tool(
        self,
        name: str,
        description: str,
        properties: Optional[Dict[str, Any]] = None,
        required: Optional[List[str]] = None,
    ) -> Callable[[Callable[[Dict[str, Any]], Any]], Callable[[Dict[str, Any]], Any]]:
        schema: Dict[str, Any] = {
            "type": "object",
            "properties": properties or {},
        }
        if required:
            schema["required"] = required

        def decorator(fn: Callable[[Dict[str, Any]], Any]) -> Callable[[Dict[str, Any]], Any]:
            self._tools[name] = Tool(
                name=name,
                description=description,
                input_schema=schema,
                handler=fn,
            )
            return fn

        return decorator

    def _handle_request(self, req: Dict[str, Any]) -> Optional[Dict[str, Any]]:
        method = req.get("method")
        req_id = req.get("id")
        params = req.get("params") or {}

        # Notifications have no id and must not receive a response.
        is_notification = "id" not in req or req_id is None

        try:
            if method == "initialize":
                client_ver = params.get("protocolVersion", SUPPORTED_PROTOCOL_VERSIONS[0])
                proto = (
                    client_ver
                    if client_ver in SUPPORTED_PROTOCOL_VERSIONS
                    else SUPPORTED_PROTOCOL_VERSIONS[0]
                )
                result: Dict[str, Any] = {
                    "protocolVersion": proto,
                    "capabilities": {"tools": {}},
                    "serverInfo": {"name": self.name, "version": self.version},
                }
                if self.instructions:
                    result["instructions"] = self.instructions
                return {"jsonrpc": "2.0", "id": req_id, "result": result}

            if method in ("notifications/initialized", "initialized", "notifications/cancelled"):
                return None

            if method == "ping":
                return {"jsonrpc": "2.0", "id": req_id, "result": {}}

            if method == "tools/list":
                tools = [
                    {
                        "name": t.name,
                        "description": t.description,
                        "inputSchema": t.input_schema,
                    }
                    for t in self._tools.values()
                ]
                return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": tools}}

            if method == "tools/call":
                tname = params.get("name", "")
                args = params.get("arguments") or {}
                t = self._tools.get(tname)
                if not t:
                    return {
                        "jsonrpc": "2.0",
                        "id": req_id,
                        "error": {"code": -32602, "message": f"Unknown tool: {tname}"},
                    }
                try:
                    out = t.handler(args)
                    if isinstance(out, dict) and "content" in out:
                        res = out
                    elif isinstance(out, str):
                        res = text_result(out)
                    else:
                        res = text_result(json.dumps(out, indent=2))
                except Exception as exc:
                    res = text_result(f"Error: {exc}", is_error=True)
                return {"jsonrpc": "2.0", "id": req_id, "result": res}

            if is_notification:
                return None
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "error": {"code": -32601, "message": f"Method not found: {method}"},
            }
        except Exception as exc:
            if is_notification:
                return None
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "error": {
                    "code": -32603,
                    "message": f"Internal error: {exc}",
                    "data": traceback.format_exc(),
                },
            }

    def run(self) -> None:
        stdin = sys.stdin.buffer
        stdout = sys.stdout.buffer
        while True:
            line = stdin.readline()
            if not line:
                break
            line = line.strip()
            if not line:
                continue
            try:
                req = json.loads(line.decode("utf-8"))
            except Exception as exc:
                resp = {
                    "jsonrpc": "2.0",
                    "id": None,
                    "error": {"code": -32700, "message": f"Parse error: {exc}"},
                }
                stdout.write((json.dumps(resp) + "\n").encode("utf-8"))
                stdout.flush()
                continue

            resp = self._handle_request(req)
            if resp is not None:
                stdout.write((json.dumps(resp) + "\n").encode("utf-8"))
                stdout.flush()
