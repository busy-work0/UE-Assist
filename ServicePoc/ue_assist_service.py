"""UE Assist - proof of concept, external service (no C++, no install).

Runs with the Python bundled with Unreal:
    "<UE>/Engine/Binaries/ThirdParty/Python3/Win64/python.exe" ue_assist_service.py
then open http://127.0.0.1:8765

It owns the "brain" (llama-server, VRAM margin, plan, validation) and only asks the in-editor bridge
(editor_bridge.py) to execute a validated tool call. Standard library only.
"""

import http.server
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(HERE, "poc_config.json"), encoding="utf-8") as config_file:
    CONFIG = json.load(config_file)

# Empty fields get defaults from the plugin location (<Project>/Plugins/UEAssist/ServicePoc).
PLUGIN_DIR = os.path.dirname(HERE)
if not CONFIG.get("llama_server"):
    for build in ("win64-cuda", "win64-vulkan"):
        candidate = os.path.join(PLUGIN_DIR, "ThirdParty", "llama.cpp", build, "llama-server.exe")
        if os.path.isfile(candidate):
            CONFIG["llama_server"] = candidate
            break
if not CONFIG.get("bridge_state"):
    CONFIG["bridge_state"] = os.path.join(os.path.dirname(os.path.dirname(PLUGIN_DIR)), "Saved", "UE_ASSIST", "poc_bridge.json")
for key, hint in (("llama_server", "Tools/Get-LlamaCpp.ps1, or a llama-server.exe path"), ("model", "a .gguf file path")):
    if not CONFIG.get(key) or not os.path.isfile(CONFIG[key]):
        sys.exit("poc_config.json: '%s' is missing or not found (%s)." % (key, hint))

LLAMA_URL = "http://127.0.0.1:%d" % CONFIG["llama_port"]
SHAPES = ["cube", "sphere", "cylinder", "cone"]
LIMITS = {
    "count": (1, 500, "integer"),
    "center_x": (-100000, 100000, "number"),
    "center_y": (-100000, 100000, "number"),
    "radius": (100, 100000, "number"),
    "min_spacing": (0, 10000, "number"),
    "seed": (0, 1000000, "integer"),
    "scale_min": (0.1, 20, "number"),
    "scale_max": (0.1, 20, "number"),
}
SYSTEM_PROMPT = (
    "You operate Unreal Editor with ONE tool: scatter_shapes. It scatters basic shapes naturally in a disc "
    "(deterministic Poisson-disk placement: same seed, same layout).\n"
    "Reply with one JSON object: {\"summary\": \"...\", \"args\": {...}}.\n"
    "args: shape (cube|sphere|cylinder|cone), count (integer 1-500), center_x, center_y (centimeters), "
    "radius (centimeters, 100-100000), min_spacing (centimeters), seed (integer), scale_min, scale_max (0.1-20, 1 = 1 m shape).\n"
    "Distances are in CENTIMETERS: 1 m = 100, 20 m = 2000. Rocks are spheres, trees are cylinders.\n"
    "Write summary in the user's language."
)


def http_json(url, payload=None, headers=None, timeout=30.0):
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    request = urllib.request.Request(url, data=data, method="POST" if data is not None else "GET",
                                     headers={"Content-Type": "application/json", **(headers or {})})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return json.loads(response.read().decode("utf-8"))


def run_quiet(args):
    flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    return subprocess.run(args, capture_output=True, text=True, timeout=60, creationflags=flags)


class LlamaServer:
    """Launches llama-server with the same VRAM rule as the C++ plugin."""

    def __init__(self):
        self.process = None
        self.status = "arrêté"

    def healthy(self):
        try:
            return http_json(LLAMA_URL + "/health", timeout=2).get("status") == "ok"
        except (urllib.error.URLError, OSError, ValueError):
            return False

    def margin_mib(self):
        # On Windows llama.cpp only sees its own VRAM: add what Unreal and other apps already use.
        margin = int(CONFIG["unreal_margin_mib"])
        smi = os.path.join(os.environ.get("SystemRoot", "C:/Windows"), "System32", "nvidia-smi.exe")
        if not os.path.exists(smi):
            return margin, "nvidia-smi absent : marge simple"
        try:
            global_free = int(run_quiet([smi, "--query-gpu=memory.free", "--format=csv,noheader,nounits"]).stdout.split()[0])
            listed = run_quiet([CONFIG["llama_server"], "--list-devices"])
            own_view = next(int(line.split("MiB,")[1].split("MiB")[0]) for line in (listed.stdout + listed.stderr).splitlines() if "MiB free" in line)
        except (ValueError, IndexError, StopIteration, OSError, subprocess.SubprocessError):
            return margin, "mesure VRAM impossible : marge simple"
        others = max(0, own_view - global_free)
        return margin + others, "VRAM libre %d Mio, autres applications %d Mio, marge %d Mio" % (global_free, others, margin + others)

    def ensure(self):
        if self.healthy():
            self.status = "prêt"
            return True
        if self.process is None or self.process.poll() is not None:
            fit_target, reason = self.margin_mib()
            args = [CONFIG["llama_server"], "-m", CONFIG["model"], "--host", "127.0.0.1", "--port", str(CONFIG["llama_port"]),
                    "-c", str(CONFIG["context"]), "--fit", "on", "--fit-target", str(fit_target),
                    "-ctk", "q8_0", "-ctv", "q8_0", "-fa", "on", "--no-ui", "--reasoning-budget", "0"]
            flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
            self.process = subprocess.Popen(args, cwd=os.path.dirname(CONFIG["llama_server"]), stdout=subprocess.DEVNULL,
                                            stderr=subprocess.DEVNULL, creationflags=flags)
            self.status = "chargement (" + reason + ")"
            print("[service] llama-server lancé :", reason, flush=True)
        deadline = time.time() + float(CONFIG["load_timeout_s"])
        while time.time() < deadline:
            if self.process.poll() is not None:
                self.status = "échec du lancement"
                return False
            if self.healthy():
                self.status = "prêt"
                return True
            time.sleep(0.5)
        self.status = "chargement trop long"
        return False

    def stop(self):
        if self.process is not None and self.process.poll() is None:
            self.process.terminate()


LLAMA = LlamaServer()


def validate(args):
    if not isinstance(args, dict):
        return "args manquant"
    if args.get("shape") not in SHAPES:
        return "shape doit valoir " + ", ".join(SHAPES)
    for key, (low, high, kind) in LIMITS.items():
        value = args.get(key)
        if not isinstance(value, (int, float)) or isinstance(value, bool):
            return key + " manquant"
        if kind == "integer" and value != int(value):
            return key + " doit être un entier"
        if not low <= value <= high:
            return "%s = %s hors limites [%s, %s] (centimètres)" % (key, value, low, high)
    return ""


def plan_schema():
    properties = {"shape": {"type": "string", "enum": SHAPES}}
    properties.update({key: {"type": kind} for key, (_, _, kind) in LIMITS.items()})
    args = {"type": "object", "additionalProperties": False, "required": list(properties), "properties": properties}
    return {"type": "object", "additionalProperties": False, "required": ["summary", "args"],
            "properties": {"summary": {"type": "string"}, "args": args}}


def ask_model(prompt):
    schema = plan_schema()
    body = {"model": "local", "stream": False, "max_tokens": 400, "temperature": 0.1,
            "chat_template_kwargs": {"enable_thinking": False},
            "response_format": {"type": "json_schema", "json_schema": {"name": "scatter", "schema": schema}, "schema": schema},
            "messages": [{"role": "system", "content": SYSTEM_PROMPT}, {"role": "user", "content": prompt}]}
    started = time.time()
    answer = http_json(LLAMA_URL + "/v1/chat/completions", body, timeout=float(CONFIG["request_timeout_s"]))
    text = answer["choices"][0]["message"].get("content") or ""
    return json.loads(text), round(time.time() - started, 1), answer.get("timings", {}).get("predicted_per_second", 0)


def make_plan(prompt):
    if not LLAMA.ensure():
        return {"ok": False, "message": "llama-server indisponible : " + LLAMA.status}
    plan, seconds, speed = ask_model(prompt)
    error = validate(plan.get("args"))
    if error:
        # One bounded correction with the exact validator message, as in the C++ orchestrator.
        retry = prompt + "\n\nYOUR PREVIOUS ANSWER:\n" + json.dumps(plan) + "\nIT WAS REJECTED: " + error + "\nReturn the corrected JSON."
        plan, extra, speed = ask_model(retry)
        seconds += extra
        error = validate(plan.get("args"))
    return {"ok": not error, "summary": plan.get("summary", ""), "args": plan.get("args"), "error": error,
            "seconds": seconds, "tokens_per_second": round(speed, 1)}


def bridge_call(tool, args):
    try:
        with open(CONFIG["bridge_state"], encoding="utf-8") as state_file:
            state = json.load(state_file)
    except OSError:
        return {"ok": False, "message": "Pont éditeur non démarré (py editor_bridge.py dans Unreal)."}
    try:
        return http_json(state["url"] + "/", {"tool": tool, "args": args}, headers={"X-UEAssist-Token": state["token"]}, timeout=120)
    except urllib.error.HTTPError as error:
        return json.loads(error.read().decode("utf-8") or "{}") or {"ok": False, "message": str(error)}
    except (urllib.error.URLError, OSError) as error:
        return {"ok": False, "message": "Unreal injoignable : %s" % error}


PAGE = """<!doctype html><html lang="fr"><head><meta charset="utf-8"><title>UE Assist - POC</title>
<style>body{font-family:system-ui,sans-serif;max-width:760px;margin:24px auto;padding:0 16px;background:#1b1d22;color:#e6e6e6}
textarea{width:100%;height:80px;background:#111;color:#eee;border:1px solid #444;padding:8px}button{margin:8px 8px 8px 0;padding:8px 14px}
pre{background:#111;padding:10px;white-space:pre-wrap;border:1px solid #333}.muted{color:#999;font-size:13px}</style></head><body>
<h2>UE Assist &mdash; preuve de concept sans C++</h2>
<p class="muted" id="status">...</p>
<textarea id="prompt">Disperse 25 rochers dans un rayon de 20 m autour du centre, espacés d'au moins 1,5 m.</textarea><br>
<button onclick="plan()">Proposer</button><button id="apply" onclick="apply()" disabled>Appliquer dans Unreal</button>
<button onclick="level()">Créer un niveau sandbox</button>
<pre id="out">Le plan s'affiche ici avant toute modification.</pre>
<script>
let current=null;
async function call(path,body){const r=await fetch(path,{method:body?'POST':'GET',headers:{'Content-Type':'application/json'},body:body?JSON.stringify(body):undefined});return r.json();}
async function refresh(){const s=await call('/api/status');document.getElementById('status').textContent='Modèle : '+s.llama+' | Unreal : '+(s.editor.level||s.editor.message)+(s.editor.ok?(s.editor.writable?' (écriture autorisée)':' (hors sandbox : lecture seule)'):'');}
async function plan(){const out=document.getElementById('out');out.textContent='Génération du plan (le premier appel charge le modèle)...';
 const p=await call('/api/plan',{prompt:document.getElementById('prompt').value});current=p.ok?p.args:null;document.getElementById('apply').disabled=!p.ok;
 out.textContent=p.ok?(p.summary+'\\n\\nscatter_shapes '+JSON.stringify(p.args,null,1)+'\\n\\n'+p.seconds+' s, '+p.tokens_per_second+' tok/s'):('Refusé : '+(p.error||p.message));refresh();}
async function apply(){const r=await call('/api/apply',{args:current});document.getElementById('out').textContent+='\\n\\n[Unreal] '+r.message;refresh();}
async function level(){const r=await call('/api/create_level',{name:'AI_Sandbox_POC'});document.getElementById('out').textContent='[Unreal] '+r.message;refresh();}
refresh();
</script></body></html>"""


class ServiceHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def reply(self, payload, content_type="application/json; charset=utf-8"):
        data = payload.encode("utf-8") if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def body(self):
        return json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))) or b"{}")

    def do_GET(self):
        if self.path == "/":
            self.reply(PAGE, "text/html; charset=utf-8")
        elif self.path == "/api/status":
            self.reply({"llama": LLAMA.status if LLAMA.process else ("prêt" if LLAMA.healthy() else "non chargé"), "editor": bridge_call("level_info", {})})
        else:
            self.send_error(404)

    def do_POST(self):
        # The page is served from this origin; refuse cross-site requests (another website calling localhost).
        origin = self.headers.get("Origin")
        if origin and origin != "http://127.0.0.1:%d" % CONFIG["service_port"]:
            self.send_error(403)
            return
        try:
            if self.path == "/api/plan":
                self.reply(make_plan(self.body().get("prompt", "")))
            elif self.path == "/api/apply":
                args = self.body().get("args")
                error = validate(args)
                self.reply({"ok": False, "message": error} if error else bridge_call("scatter_shapes", args))
            elif self.path == "/api/create_level":
                self.reply(bridge_call("create_sandbox_level", {"name": self.body().get("name", "AI_Sandbox_POC")}))
            else:
                self.send_error(404)
        except Exception as error:
            self.reply({"ok": False, "message": str(error)})


if __name__ == "__main__":
    server = http.server.ThreadingHTTPServer(("127.0.0.1", CONFIG["service_port"]), ServiceHandler)
    print("[service] UE Assist POC sur http://127.0.0.1:%d" % CONFIG["service_port"], flush=True)
    try:
        server.serve_forever()
    finally:
        LLAMA.stop()
