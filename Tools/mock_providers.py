#!/usr/bin/env python3
"""Local mock of the providers used by UE Assist (automation test UEAssist.Integration.MockProviders).

Anthropic Messages (SSE), OpenAI-compatible chat completions (SSE), a Meshy-like text-to-3D job
(preview then refine, GLB result) and a generic image job (submit, poll, PNG). Loopback only, no network,
no real key: requests must carry the key "mock-key" so the test also checks that keys are sent.

    python mock_providers.py --port 8765
"""
import argparse
import json
import struct
import sys
import threading
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

KEY = "mock-key"
PLAN = {
    "summary": "Plan du mock : un sol de 20 m et un éclairage de jour.",
    "actions": [
        {"tool": "create_floor", "args": {"size_x": 2000, "size_y": 2000}},
        {"tool": "setup_lighting", "args": {"preset": "day"}},
    ],
}
JOBS = {}
LOCK = threading.Lock()


def png_bytes(width=4, height=4):
    raw = b"".join(b"\x00" + bytes([200, 120, 40, 255]) * width for _ in range(height))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def glb_bytes():
    """glTF 2.0 binary with one 1 m triangle (positions in meters, as glTF expects)."""
    positions = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0)
    indices = struct.pack("<3H", 0, 1, 2) + b"\x00\x00"
    binary = positions + indices
    gltf = {
        "asset": {"version": "2.0", "generator": "ueassist-mock"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": "MockTriangle"}],
        "meshes": [{"name": "MockTriangle", "primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962},
            {"buffer": 0, "byteOffset": 36, "byteLength": 6, "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]},
            {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"},
        ],
    }
    text = json.dumps(gltf, separators=(",", ":")).encode()
    text += b" " * ((4 - len(text) % 4) % 4)
    total = 12 + 8 + len(text) + 8 + len(binary)
    return (struct.pack("<III", 0x46546C67, 2, total)
            + struct.pack("<II", len(text), 0x4E4F534A) + text
            + struct.pack("<II", len(binary), 0x004E4942) + binary)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "UEAssistMock/1.0"

    def log_message(self, fmt, *args):
        sys.stdout.write("%s %s\n" % (self.command, fmt % args))
        sys.stdout.flush()

    # --- helpers -------------------------------------------------------------------------------------
    def body(self):
        length = int(self.headers.get("Content-Length") or 0)
        data = self.rfile.read(length) if length else b""
        try:
            return json.loads(data or b"{}")
        except ValueError:
            return None

    def send_json(self, payload, code=200):
        data = json.dumps(payload).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def send_bytes(self, data, content_type):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def start_sse(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True

    def sse(self, event, payload):
        text = ("event: %s\n" % event if event else "") + "data: %s\n\n" % (payload if isinstance(payload, str) else json.dumps(payload))
        self.wfile.write(text.encode("utf-8"))
        self.wfile.flush()

    def bearer_ok(self):
        return self.headers.get("Authorization", "") == "Bearer " + KEY

    @staticmethod
    def pieces(text, size=12):
        return [text[i:i + size] for i in range(0, len(text), size)]

    # --- routes --------------------------------------------------------------------------------------
    def do_GET(self):
        url = urlparse(self.path)
        if url.path.startswith("/v1/images/jobs/"):
            if not self.bearer_ok():
                return self.send_json({"error": {"message": "bad key"}}, 401)
            job_id = url.path.split("/")[-1]
            with LOCK:
                job = JOBS.get(job_id)
                if job is None:
                    return self.send_json({"error": {"message": "unknown job"}}, 404)
                job["polls"] += 1
                status = "succeeded" if job["polls"] >= 2 else "running"
            payload = {"id": job_id, "status": status}
            if status == "succeeded":
                payload["output"] = {"url": "http://%s/files/%s.png" % (self.headers.get("Host"), job_id)}
            return self.send_json(payload)
        if url.path.startswith("/files/") and url.path.endswith(".png"):
            return self.send_bytes(png_bytes(), "image/png")
        if url.path.startswith("/openapi/v2/text-to-3d/"):
            if not self.bearer_ok():
                return self.send_json({"message": "bad key"}, 401)
            task_id = url.path.split("/")[-1]
            with LOCK:
                job = JOBS.get(task_id)
                if job is None:
                    return self.send_json({"message": "unknown task"}, 404)
                job["polls"] += 1
                status = "SUCCEEDED" if job["polls"] >= 2 else "IN_PROGRESS"
            host = self.headers.get("Host")
            payload = {"id": task_id, "status": status, "progress": 100 if status == "SUCCEEDED" else 40}
            if status == "SUCCEEDED":
                payload["model_urls"] = {"glb": "http://%s/files/%s.glb" % (host, task_id)}
            return self.send_json(payload)
        if url.path.startswith("/files/") and url.path.endswith(".glb"):
            return self.send_bytes(glb_bytes(), "model/gltf-binary")
        return self.send_json({"error": "not found"}, 404)

    def do_POST(self):
        url = urlparse(self.path)
        body = self.body()
        if body is None:
            return self.send_json({"error": {"message": "invalid JSON"}}, 400)

        if url.path == "/v1/messages":
            if self.headers.get("x-api-key") != KEY or not self.headers.get("anthropic-version"):
                return self.send_json({"type": "error", "error": {"type": "authentication_error", "message": "bad key"}}, 401)
            if not body.get("stream") or not body.get("model") or not body.get("messages"):
                return self.send_json({"type": "error", "error": {"type": "invalid_request_error", "message": "stream, model and messages required"}}, 400)
            schema = body.get("output_config", {}).get("format", {}).get("schema")
            text = agent_reply(schema, body["messages"]) or (json.dumps(PLAN) if "output_config" in body else describe_chat(body["messages"], "Bonjour depuis le mock Anthropic."))
            self.start_sse()
            self.sse("message_start", {"type": "message_start", "message": {"id": "msg_mock", "type": "message", "role": "assistant", "model": body["model"],
                                                                            "content": [], "stop_reason": None, "usage": {"input_tokens": 42, "output_tokens": 1}}})
            self.sse("content_block_start", {"type": "content_block_start", "index": 0, "content_block": {"type": "text", "text": ""}})
            for piece in self.pieces(text):
                self.sse("content_block_delta", {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": piece}})
            self.sse("content_block_stop", {"type": "content_block_stop", "index": 0})
            self.sse("message_delta", {"type": "message_delta", "delta": {"stop_reason": "end_turn", "stop_sequence": None}, "usage": {"output_tokens": 30}})
            self.sse("message_stop", {"type": "message_stop"})
            return None

        if url.path == "/v1/chat/completions":
            if not self.bearer_ok():
                return self.send_json({"error": {"message": "bad key"}}, 401)
            schema = body.get("response_format", {}).get("json_schema", {}).get("schema")
            text = agent_reply(schema, body.get("messages", [])) or (json.dumps(PLAN) if "response_format" in body else describe_chat(body.get("messages", []), "Bonjour depuis le mock OpenAI."))
            self.start_sse()
            self.sse(None, {"id": "chat_mock", "object": "chat.completion.chunk", "choices": [{"index": 0, "delta": {"role": "assistant", "content": ""}}]})
            for piece in self.pieces(text):
                self.sse(None, {"id": "chat_mock", "object": "chat.completion.chunk", "choices": [{"index": 0, "delta": {"content": piece}}]})
            self.sse(None, {"id": "chat_mock", "object": "chat.completion.chunk", "choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}]})
            self.sse(None, {"id": "chat_mock", "object": "chat.completion.chunk", "choices": [], "usage": {"prompt_tokens": 40, "completion_tokens": 12}})
            self.sse(None, "[DONE]")
            return None

        if url.path == "/openapi/v2/text-to-3d":
            if not self.bearer_ok():
                return self.send_json({"message": "bad key"}, 401)
            mode = body.get("mode")
            with LOCK:
                if mode == "preview" and body.get("prompt"):
                    task_id = "preview-%d" % (len(JOBS) + 1)
                elif mode == "refine" and body.get("preview_task_id", "").startswith("preview-"):
                    task_id = "refine-%d" % (len(JOBS) + 1)
                else:
                    return self.send_json({"message": "bad request: %s" % json.dumps(body)}, 400)
                JOBS[task_id] = {"polls": 0}
            return self.send_json({"result": task_id}, 202)

        if url.path == "/v1/images/jobs":
            if not self.bearer_ok():
                return self.send_json({"error": {"message": "bad key"}}, 401)
            if not body.get("prompt") or not isinstance(body.get("seed"), (int, float)):
                return self.send_json({"error": {"message": "prompt and numeric seed required"}}, 400)
            with LOCK:
                job_id = "img-%d" % (len(JOBS) + 1)
                JOBS[job_id] = {"polls": 0}
            return self.send_json({"id": job_id})
        return self.send_json({"error": "not found"}, 404)


def agent_reply(schema, messages):
    """Agent step for an agent schema (properties "thought" and "action"), None otherwise: the mock first reads the
    level, then answers once an observation is in the prompt."""
    if not isinstance(schema, dict) or "action" not in schema.get("properties", {}):
        return None
    last = messages[-1].get("content") if messages else ""
    if isinstance(last, list):
        last = " ".join(part.get("text", "") for part in last if isinstance(part, dict))
    if "EARLIER STEPS" in (last or ""):
        step = {"thought": "The level was read.", "action": {"tool": "final_answer", "args": {"answer": "Réponse de l'agent mock après lecture du niveau."}}}
    elif "[write-probe]" in (last or ""):
        # Write test: the tool of the test extension, confirmed in the panel by the test.
        step = {"thought": "Write with the probe.", "action": {"tool": "confirm_probe_write", "args": {}}}
    else:
        step = {"thought": "Read the level first.", "action": {"tool": "get_level_info", "args": {}}}
    return json.dumps(step)


def describe_chat(messages, base):
    """Mock answer that tells what was received: earlier turns of a conversation and attached images."""
    turns = [m for m in messages if m.get("role") in ("user", "assistant")]
    last = turns[-1] if turns else {}
    content = last.get("content")
    has_image = isinstance(content, list) and any(part.get("type") in ("image", "image_url") for part in content)
    text = base
    if len(turns) > 1:
        text += " Suite (%d messages)" % len(turns)
    if has_image:
        text += " image reçue"
    return text


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        # The editor closes its keep-alive connections when it exits: not an error of the mock.
        if isinstance(sys.exc_info()[1], (ConnectionResetError, ConnectionAbortedError, BrokenPipeError)):
            return
        super().handle_error(request, client_address)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    server = Server(("127.0.0.1", args.port), Handler)
    print("mock providers on http://127.0.0.1:%d" % args.port, flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
