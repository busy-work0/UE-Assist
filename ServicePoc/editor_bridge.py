"""UE Assist - proof of concept, in-editor bridge (no C++).

Runs inside Unreal through the Python Editor Script Plugin:
    Output Log > Cmd:  py "<project>/Plugins/UEAssist/ServicePoc/editor_bridge.py"

It only executes whitelisted tools, requires a local token (written in Saved/UE_ASSIST/poc_bridge.json),
runs every call on the editor main thread (Slate tick) and wraps writes in one undoable transaction.
"""

import http.server
import json
import math
import os
import random
import re
import secrets

import unreal

HOST = "127.0.0.1"
PORT = 8766
SANDBOX_ROOTS = ["/Game/UEAssist/AI_Sandbox"]
AI_TAG = "UE_ASSIST"
SHAPES = {
    "cube": "/Engine/BasicShapes/Cube.Cube",
    "sphere": "/Engine/BasicShapes/Sphere.Sphere",
    "cylinder": "/Engine/BasicShapes/Cylinder.Cylinder",
    "cone": "/Engine/BasicShapes/Cone.Cone",
}
SCATTER_LIMITS = {
    "count": (1, 500, int),
    "center_x": (-100000, 100000, float),
    "center_y": (-100000, 100000, float),
    "radius": (100, 100000, float),
    "min_spacing": (0, 10000, float),
    "seed": (0, 1000000, int),
    "scale_min": (0.1, 20, float),
    "scale_max": (0.1, 20, float),
}
# Confirmation is decided on the editor side only: a caller can never switch it off.
CONFIRM = os.environ.get("UE_ASSIST_POC_NO_CONFIRM") != "1"
STATE_FILE = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_saved_dir()), "UE_ASSIST", "poc_bridge.json")


def current_level_package():
    world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
    return world.get_path_name().split(".")[0] if world else ""


def inside_sandbox(package):
    lowered = package.lower()
    return any(lowered == root.lower() or lowered.startswith(root.lower() + "/") for root in SANDBOX_ROOTS)


def in_pie():
    return unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).is_in_play_in_editor()


def level_info(_args):
    package = current_level_package()
    ai_actors = [a for a in unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors()
                 if unreal.Name(AI_TAG) in a.tags]
    return {"ok": True, "level": package, "writable": inside_sandbox(package) and not in_pie(),
            "pie": in_pie(), "ai_actors": len(ai_actors), "sandbox_roots": SANDBOX_ROOTS}


def create_sandbox_level(args):
    name = str(args.get("name", ""))
    if not re.fullmatch(r"[A-Za-z0-9_]{1,40}", name):
        return {"ok": False, "message": "Nom de niveau invalide (lettres, chiffres, _)."}
    if in_pie():
        return {"ok": False, "message": "Play In Editor en cours."}
    path = SANDBOX_ROOTS[0] + "/" + name
    created = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).new_level(path)
    return {"ok": bool(created), "message": ("Niveau créé et ouvert : " if created else "Création impossible : ") + path, "level": path}


def validate_scatter(args):
    if not isinstance(args, dict):
        return "Arguments attendus sous forme d'objet."
    unknown = set(args) - set(SCATTER_LIMITS) - {"shape"}
    if unknown:
        return "Argument inconnu : " + ", ".join(sorted(unknown))
    if args.get("shape") not in SHAPES:
        return "shape doit valoir " + ", ".join(SHAPES)
    for key, (low, high, kind) in SCATTER_LIMITS.items():
        value = args.get(key)
        if not isinstance(value, (int, float)) or isinstance(value, bool):
            return key + " manquant ou non numérique."
        if kind is int and value != int(value):
            return key + " doit être un entier."
        if not low <= value <= high:
            return "%s = %s hors limites [%s, %s] (distances en centimètres)." % (key, value, low, high)
    return ""


def poisson_disc(count, radius, min_spacing, seed):
    # Deterministic dart throwing: same seed, same layout.
    rng = random.Random(seed)
    points = []
    for _ in range(count * 30):
        if len(points) >= count:
            break
        distance = radius * math.sqrt(rng.random())
        angle = 2.0 * math.pi * rng.random()
        candidate = (distance * math.cos(angle), distance * math.sin(angle))
        if all((candidate[0] - x) ** 2 + (candidate[1] - y) ** 2 >= min_spacing ** 2 for x, y in points):
            points.append(candidate)
    return points


def scatter_shapes(args):
    error = validate_scatter(args)
    if error:
        return {"ok": False, "message": error}
    package = current_level_package()
    if in_pie():
        return {"ok": False, "message": "Play In Editor en cours : arrête la session avant d'appliquer."}
    if not inside_sandbox(package):
        return {"ok": False, "message": "Écriture bloquée : %s est hors de %s." % (package, ", ".join(SANDBOX_ROOTS))}

    count = int(args["count"])
    if CONFIRM:
        answer = unreal.EditorDialog.show_message(
            "UE Assist (POC)",
            "Placer %d %s dans %s ?\nAnnulable en une fois avec Ctrl+Z." % (count, args["shape"], package),
            unreal.AppMsgType.YES_NO, unreal.AppReturnType.NO)
        if answer != unreal.AppReturnType.YES:
            return {"ok": False, "cancelled": True, "message": "Annulé par l'utilisateur."}

    mesh = unreal.load_asset(SHAPES[args["shape"]])
    points = poisson_disc(count, float(args["radius"]), float(args["min_spacing"]), int(args["seed"]))
    scale_rng = random.Random(int(args["seed"]) + 1)
    low, high = sorted((float(args["scale_min"]), float(args["scale_max"])))
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    placed = 0
    with unreal.ScopedEditorTransaction("UE Assist (POC) : scatter_shapes"):
        for index, (x, y) in enumerate(points):
            scale = scale_rng.uniform(low, high)
            location = unreal.Vector(float(args["center_x"]) + x, float(args["center_y"]) + y, 50.0 * scale)
            actor = actors.spawn_actor_from_class(unreal.StaticMeshActor, location, unreal.Rotator(0.0, 0.0, 0.0))
            if not actor:
                continue
            actor.static_mesh_component.set_static_mesh(mesh)
            actor.set_actor_scale3d(unreal.Vector(scale, scale, scale))
            actor.set_actor_label("AI_POC_%s_%03d" % (args["shape"], index + 1))
            actor.set_folder_path("UE_ASSIST/POC")
            actor.tags = [unreal.Name(AI_TAG)]
            placed += 1
    message = "%d/%d %s placés dans %s (une transaction, Ctrl+Z)." % (placed, count, args["shape"], package)
    if len(points) < count:
        message += " Espacement minimal trop grand pour le rayon."
    unreal.log("[UE Assist POC] " + message)
    return {"ok": placed > 0, "placed": placed, "message": message}


TOOLS = {
    "level_info": level_info,
    "create_sandbox_level": create_sandbox_level,
    "scatter_shapes": scatter_shapes,
}


class BridgeHandler(http.server.BaseHTTPRequestHandler):
    timeout = 2  # a slow client must never freeze the editor

    def log_message(self, *_):
        pass

    def reply(self, status, payload):
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        if self.headers.get("X-UEAssist-Token") != self.server.token:
            self.reply(403, {"ok": False, "message": "Jeton invalide."})
            return
        try:
            length = int(self.headers.get("Content-Length", "0"))
            request = json.loads(self.rfile.read(length) or b"{}")
            tool = TOOLS.get(request.get("tool"))
            if not tool:
                self.reply(404, {"ok": False, "message": "Outil non autorisé : %s" % request.get("tool")})
                return
            self.reply(200, tool(request.get("args") or {}))
        except Exception as error:  # report the error to the service instead of breaking the editor tick
            unreal.log_error("[UE Assist POC] %s" % error)
            self.reply(500, {"ok": False, "message": str(error)})


class Bridge:
    def __init__(self):
        self.server = http.server.HTTPServer((HOST, PORT), BridgeHandler)
        self.server.timeout = 0
        self.server.token = secrets.token_urlsafe(24)
        os.makedirs(os.path.dirname(STATE_FILE), exist_ok=True)
        with open(STATE_FILE, "w", encoding="utf-8") as state:
            json.dump({"url": "http://%s:%d" % (HOST, PORT), "token": self.server.token}, state)
        self.handle = unreal.register_slate_post_tick_callback(self.tick)
        unreal.log("[UE Assist POC] Pont éditeur actif sur http://%s:%d (confirmation %s)." % (HOST, PORT, "active" if CONFIRM else "désactivée"))

    def tick(self, _delta):
        # Requests are served on the main thread, between two editor frames.
        for _ in range(4):
            self.server.handle_request()

    def stop(self):
        unreal.unregister_slate_post_tick_callback(self.handle)
        self.server.server_close()
        if os.path.exists(STATE_FILE):
            os.remove(STATE_FILE)


if "_ue_assist_poc_bridge" in globals() and globals()["_ue_assist_poc_bridge"]:
    globals()["_ue_assist_poc_bridge"].stop()
_ue_assist_poc_bridge = Bridge()
