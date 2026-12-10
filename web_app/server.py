import json
import urllib.error
import urllib.request
from pathlib import Path

from flask import Flask, jsonify, render_template, request

app = Flask(__name__)

DATA_FILE = Path(__file__).with_name("data.json")
DEFAULT_DATA = {
    "esp32_url": "http://doorlock.local",
    "auto_open_enabled": True,
    "detect_mode": "authorized",
    "cooldown_seconds": 5,
    "faces": [],
}


def load_data() -> dict:
    """Load persisted dashboard settings and enrolled faces from disk."""
    if not DATA_FILE.exists():
        return dict(DEFAULT_DATA, faces=[])

    try:
        raw = json.loads(DATA_FILE.read_text(encoding="utf-8"))
        if not isinstance(raw, dict):
            return dict(DEFAULT_DATA, faces=[])
    except (OSError, json.JSONDecodeError):
        return dict(DEFAULT_DATA, faces=[])

    merged = dict(DEFAULT_DATA, **raw)
    if not isinstance(merged.get("faces"), list):
        merged["faces"] = []
    return merged


def save_data(data: dict) -> None:
    """Persist dashboard settings and enrolled faces to disk."""
    DATA_FILE.write_text(json.dumps(data, indent=2), encoding="utf-8")


def normalize_esp32_url(raw_url: str) -> str:
    """Normalize an IP or hostname into an HTTP base URL without trailing slash."""
    cleaned = (raw_url or "").strip().rstrip("/")
    if not cleaned:
        return DEFAULT_DATA["esp32_url"]
    if not cleaned.startswith(("http://", "https://")):
        cleaned = f"http://{cleaned}"
    return cleaned


def call_esp32(path: str, method: str = "GET") -> tuple[int, dict]:
    """Forward a control or status request to the configured ESP32 endpoint."""
    base_url = normalize_esp32_url(load_data().get("esp32_url", ""))
    target_url = f"{base_url}{path}"
    req = urllib.request.Request(target_url, method=method)

    try:
        with urllib.request.urlopen(req, timeout=2.5) as resp:
            body = resp.read().decode("utf-8")
            payload = json.loads(body) if body else {}
            payload["connected"] = True
            payload["esp32Url"] = base_url
            return 200, payload
    except (urllib.error.URLError, urllib.error.HTTPError, TimeoutError, json.JSONDecodeError, ValueError) as exc:
        return 502, {
            "connected": False,
            "esp32Url": base_url,
            "error": str(exc),
        }


@app.get("/")
def index():
    """Serve the webcam face-detection and door-lock dashboard."""
    return render_template("index.html")


@app.get("/api/config")
def get_config():
    """Return current settings and enrolled face descriptors."""
    return jsonify(load_data())


@app.post("/api/config")
def update_config():
    """Validate and save ESP32 URL and face auto-open settings."""
    payload = request.get_json(silent=True) or {}
    data = load_data()

    if "esp32_url" in payload:
        data["esp32_url"] = normalize_esp32_url(str(payload["esp32_url"]))
    if "auto_open_enabled" in payload:
        data["auto_open_enabled"] = bool(payload["auto_open_enabled"])
    if payload.get("detect_mode") in ("authorized", "any"):
        data["detect_mode"] = payload["detect_mode"]
    if "cooldown_seconds" in payload:
        try:
            data["cooldown_seconds"] = max(1, min(120, int(payload["cooldown_seconds"])))
        except (TypeError, ValueError):
            return jsonify({"error": "Invalid cooldown_seconds"}), 400

    save_data(data)
    return jsonify(data)


@app.post("/api/faces")
def enroll_face():
    """Save an enrolled face name and its 128-D face descriptor."""
    payload = request.get_json(silent=True) or {}
    name = str(payload.get("name", "")).strip()
    descriptor = payload.get("descriptor")

    if not name:
        return jsonify({"error": "Name is required"}), 400
    if not isinstance(descriptor, list) or len(descriptor) != 128:
        return jsonify({"error": "Valid 128-length face descriptor is required"}), 400

    try:
        clean_descriptor = [float(v) for v in descriptor]
    except (TypeError, ValueError):
        return jsonify({"error": "Descriptor values must be numbers"}), 400

    data = load_data()
    data["faces"].append({"name": name, "descriptor": clean_descriptor})
    save_data(data)
    return jsonify({"faces": data["faces"]}), 201


@app.delete("/api/faces/<int:face_index>")
def delete_face(face_index: int):
    """Delete an enrolled face entry by list index."""
    data = load_data()
    if face_index < 0 or face_index >= len(data["faces"]):
        return jsonify({"error": "Face not found"}), 404

    data["faces"].pop(face_index)
    save_data(data)
    return jsonify({"faces": data["faces"]})


@app.get("/api/esp32/status")
def esp32_status():
    """Poll live lock state from the ESP32; always returns JSON for the UI."""
    _, payload = call_esp32("/status", method="GET")
    return jsonify(payload), 200


@app.post("/api/esp32/open")
def esp32_open():
    """Trigger the ESP32 /open endpoint to unlock the door for 15 seconds."""
    status_code, payload = call_esp32("/open", method="POST")
    return jsonify(payload), status_code


@app.post("/api/esp32/close")
def esp32_close():
    """Trigger the ESP32 /close endpoint to lock the door immediately."""
    status_code, payload = call_esp32("/close", method="POST")
    return jsonify(payload), status_code


if __name__ == "__main__":
    print("Starting eSSL Door Lock Webcam Dashboard at http://localhost:5000")
    app.run(host="127.0.0.1", port=5000, debug=False)
