#!/usr/bin/env python3
"""Start an sQLux instance and expose it over MCP stdio."""

import argparse
import base64
import json
import os
import re
import socket
import struct
import subprocess
import sys
import zlib

VERSIONS = ("2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05")
MODIFIERS = {"alt": 1, "ctrl": 2, "shift": 4}
KEY, MEMORY, SCREEN_MEMORY, SCREEN_IMAGE = range(1, 5)


def tool(name, description, properties, required=()):
    return {
        "name": name,
        "description": description,
        "inputSchema": {
            "type": "object",
            "properties": properties,
            "required": list(required),
            "additionalProperties": False,
        },
    }


TOOLS = [
    tool(
        "press_key",
        "Press and release a mapped SDL key in sQLux. Names include F1, Return, "
        "Space, Left and A. Supply Shift explicitly for uppercase letters. "
        "Join keys with '+' (for example Left+Space) to hold them together.",
        {
            "key": {"type": "string", "minLength": 1, "maxLength": 63},
            "modifiers": {
                "type": "array", "items": {"enum": list(MODIFIERS)},
                "uniqueItems": True, "maxItems": 3,
            },
            "hold_ms": {"type": "integer", "minimum": 20, "maximum": 1000, "default": 100},
        },
        ("key",),
    ),
    tool(
        "read_memory",
        "Read raw bytes from the emulated QL backing memory, including RAM and ROM. "
        "Accepts a decimal integer or hex string address. Returns base64.",
        {
            "address": {"oneOf": [
                {"type": "integer", "minimum": 0, "maximum": 0xFFFFFF},
                {"type": "string", "pattern": "^0[xX][0-9a-fA-F]{1,6}$"},
            ]},
            "length": {"type": "integer", "minimum": 1, "maximum": 65536},
        },
        ("address", "length"),
    ),
    tool(
        "read_screen_memory",
        "Read the active QL screen buffer, including its address, dimensions, "
        "stride, current display mode and blanking state. Returns base64.",
        {},
    ),
    tool(
        "capture_screen",
        "Return the most recent completed QL video frame as a PNG at native resolution.",
        {},
    ),
]


def receive(channel, length):
    data = bytearray(length)
    remaining = memoryview(data)
    while remaining:
        count = channel.recv_into(remaining)
        if not count:
            raise ConnectionError("sQLux closed the connection")
        remaining = remaining[count:]
    return data


class Emulator:
    def __init__(self, command, cwd):
        self.channel, child = socket.socketpair()
        try:
            with child:
                self.process = subprocess.Popen(
                    command,
                    cwd=cwd,
                    env={**os.environ, "SQLUX_MCP_FD": str(child.fileno())},
                    pass_fds=(child.fileno(),),
                    stdin=subprocess.DEVNULL,
                    stdout=sys.stderr,
                )
        except OSError:
            self.channel.close()
            raise
        self.channel.settimeout(15)

    def close(self):
        self.channel.close()
        try:
            self.process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            self.process.terminate()
            try:
                self.process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()

    def request(self, operation, a=0, b=0, key=b""):
        try:
            self.channel.sendall(struct.pack("!III64s", operation, a, b, key))
            status, length = struct.unpack("!II", receive(self.channel, 8))
            if length > 64 * 1024 * 1024 + 24:
                raise ConnectionError("Invalid response from sQLux")
            data = receive(self.channel, length)
        except OSError as error:
            self.channel.close()
            raise ValueError(f"sQLux connection failed: {error}") from error
        if status == 1:
            raise ValueError("Unknown or unsupported key" if operation == KEY
                             else "Memory range is outside the emulated backing store")
        if status:
            raise ValueError("Capture unavailable. The emulator may still be starting.")
        return data


def encode(data):
    return base64.b64encode(data).decode("ascii")


def png_chunk(name, data):
    return (struct.pack("!I", len(data)) + name + data
            + struct.pack("!I", zlib.crc32(name + data)))


def screenshot(data):
    width, height = struct.unpack_from("!II", data)
    stride = width * 4
    pixels = memoryview(data)[8:]
    compressor = zlib.compressobj()
    rows = bytearray()
    for offset in range(0, stride * height, stride):
        rows.extend(compressor.compress(b"\0"))
        rows.extend(compressor.compress(pixels[offset:offset + stride]))
    rows.extend(compressor.flush())
    return (b"\x89PNG\r\n\x1a\n"
            + png_chunk(b"IHDR", struct.pack("!IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + png_chunk(b"IDAT", rows) + png_chunk(b"IEND", b""))


def integer(value, minimum, maximum, label):
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError(f"{label} must be an integer from {minimum} to {maximum}")
    return value


def text_result(value, error=False):
    return {"content": [{"type": "text", "text": value}], "isError": error}


def call_tool(emulator, name, args):
    schema = next(definition["inputSchema"] for definition in TOOLS
                  if definition["name"] == name)
    if (not isinstance(args, dict) or args.keys() - schema["properties"].keys()
            or set(schema["required"]) - args.keys()):
        raise ValueError("Invalid tool arguments")

    if name == "press_key":
        key = args["key"]
        if not isinstance(key, str) or not key or "\0" in key or len(key.encode()) > 63:
            raise ValueError("key must be a nonempty SDL key name of up to 63 UTF-8 bytes")
        mods = args.get("modifiers", [])
        if (not isinstance(mods, list) or
                any(not isinstance(mod, str) or mod not in MODIFIERS for mod in mods)
                or len(set(mods)) != len(mods)):
            raise ValueError("modifiers must contain unique alt, ctrl or shift entries")
        duration = integer(args.get("hold_ms", 100), 20, 1000, "hold_ms")
        emulator.request(KEY, duration, sum(MODIFIERS[mod] for mod in mods), key.encode())
        return text_result(f"Pressed and released {key}")

    if name == "read_memory":
        address = args["address"]
        if isinstance(address, str) and re.fullmatch(r"0[xX][0-9a-fA-F]{1,6}", address):
            address = int(address, 16)
        address = integer(address, 0, 0xFFFFFF, "address")
        length = integer(args["length"], 1, 65536, "length")
        data = emulator.request(MEMORY, address, length)
        result = {"address": address, "length": length, "data": encode(data)}
    elif name == "read_screen_memory":
        data = emulator.request(SCREEN_MEMORY)
        address, width, height, stride, mode, blank = struct.unpack_from("!6I", data)
        result = {
            "address": address, "width": width, "height": height, "stride": stride,
            "mode": mode, "blank": bool(blank), "length": len(data) - 24,
            "data": encode(data[24:]),
        }
    else:
        data = encode(screenshot(emulator.request(SCREEN_IMAGE)))
        return {"content": [{"type": "image", "mimeType": "image/png", "data": data}]}

    result["encoding"] = "base64"
    return {**text_result(json.dumps(result)), "structuredContent": result}


def dispatch(emulator, request):
    if not isinstance(request, dict) or request.get("jsonrpc") != "2.0":
        return rpc_error(None, -32600, "Invalid request")
    method = request.get("method")
    if not isinstance(method, str):
        return rpc_error(request.get("id"), -32600, "Invalid request")
    if "id" not in request:
        return None

    request_id = request["id"]
    params = request.get("params", {})
    if not isinstance(params, dict):
        return rpc_error(request_id, -32602, "Invalid params")
    if method == "initialize":
        version = params.get("protocolVersion")
        result = {
            "protocolVersion": version if version in VERSIONS else VERSIONS[0],
            "capabilities": {"tools": {}},
            "serverInfo": {"name": "sQLux", "version": "1.0.0"},
        }
    elif method == "ping":
        result = {}
    elif method == "tools/list":
        result = {"tools": TOOLS}
    elif method == "tools/call":
        name = params.get("name")
        if not any(name == definition["name"] for definition in TOOLS):
            return rpc_error(request_id, -32602, "Unknown tool")
        try:
            result = call_tool(emulator, name, params.get("arguments", {}))
        except ValueError as error:
            result = text_result(str(error), error=True)
    else:
        return rpc_error(request_id, -32601, "Method not found")
    return {"jsonrpc": "2.0", "id": request_id, "result": result}


def rpc_error(request_id, code, message):
    return {"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cwd", help="working directory for sQLux")
    parser.add_argument("command", nargs=argparse.REMAINDER, help="sQLux executable and arguments")
    args = parser.parse_args()
    command = args.command or ["sqlux"]
    try:
        emulator = Emulator(command, args.cwd)
    except OSError as error:
        parser.exit(1, f"Could not launch sQLux: {error}\n")

    try:
        for line in sys.stdin.buffer:
            try:
                request = json.loads(line)
            except (ValueError, UnicodeError):
                response = rpc_error(None, -32700, "Parse error")
            else:
                response = dispatch(emulator, request)
            if response is not None:
                print(json.dumps(response), flush=True)
    except BrokenPipeError:
        pass
    finally:
        emulator.close()


if __name__ == "__main__":
    main()
