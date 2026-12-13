#!/usr/bin/env python3
"""Minimal MCP (Model Context Protocol) stdio server for 3MS.

Bridges MCP tool calls to the in-app control socket started with
`3ms --control <socket>` (see src/gui/ControlServer.cpp), so AI
agents can launch 3MS, inspect its UI/state, drive playback and
recording, screenshot it, and render projects headlessly.

No third-party dependencies: speaks newline-delimited JSON-RPC 2.0
(MCP revision 2024-11-05) on stdin/stdout. Diagnostics go to stderr.

Configuration via environment:
  3MS_BINARY          Path to the 3ms binary (default: $PATH lookup,
                      then build-host/build/3ms relative to cwd)
  3MS_CONTROL_SOCKET  Socket path to use (default: a temp file)
"""

import base64
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

SERVER_NAME = "3ms-control"
SERVER_VERSION = "0.1.0"
PROTOCOL_VERSION = "2024-11-05"

SOCKET_PATH = os.environ.get(
    "3MS_CONTROL_SOCKET",
    os.path.join(tempfile.gettempdir(), f"3ms-mcp-{os.getpid()}.sock"),
)
_env_binary = os.environ.get("3MS_BINARY", "")

_process = None
_log_file = None


def log(*args):
    print(f"[{SERVER_NAME}]", *args, file=sys.stderr, flush=True)


def find_binary(explicit=""):
    if explicit:
        return explicit
    if _env_binary:
        return _env_binary
    found = shutil.which("3ms")
    if found:
        return found
    candidate = os.path.join(os.getcwd(), "build-host", "build", "3ms")
    return candidate


def control_call(cmd, timeout=30):
    """Send one JSON command to the 3MS control socket."""
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.settimeout(timeout)
    try:
        sock.connect(SOCKET_PATH)
        sock.sendall((json.dumps(cmd) + "\n").encode())
        data = b""
        while b"\n" not in data:
            chunk = sock.recv(1 << 20)
            if not chunk:
                break
            data += chunk
    finally:
        sock.close()
    if not data:
        raise RuntimeError("no response from 3MS control socket")
    reply = json.loads(data.split(b"\n")[0])
    if not reply.get("ok"):
        raise RuntimeError(reply.get("error", "unknown control error"))
    return reply.get("result", {})


def launch(binary="", project="", offscreen=True, extra_args=None):
    global _process, _log_file
    if _process and _process.poll() is None:
        raise RuntimeError("3MS is already running under this server")
    binary = find_binary(binary)
    argv = [binary, "--control", SOCKET_PATH]
    if project:
        argv.append(project)
    if extra_args:
        argv += list(extra_args)
    env = dict(os.environ)
    if offscreen:
        env["QT_QPA_PLATFORM"] = "offscreen"
    if os.path.exists(SOCKET_PATH):
        os.unlink(SOCKET_PATH)
    _log_file = open(os.path.join(tempfile.gettempdir(), "3ms-mcp-3ms.log"), "ab")
    _process = subprocess.Popen(
        argv, env=env, stdin=subprocess.DEVNULL,
        stdout=_log_file, stderr=_log_file, start_new_session=True,
    )
    deadline = time.time() + 30
    last_error = None
    while time.time() < deadline:
        if _process.poll() is not None:
            raise RuntimeError(
                f"3MS exited immediately with code {_process.returncode}; "
                f"see {tempfile.gettempdir()}/3ms-mcp-3ms.log")
        try:
            result = control_call({"cmd": "ping"}, timeout=2)
            return {"launched": binary, "pid": _process.pid, **result}
        except Exception as exc:  # socket not up yet
            last_error = exc
            time.sleep(0.25)
    raise RuntimeError(f"3MS did not answer on the control socket: {last_error}")


def stop():
    global _process
    if not _process or _process.poll() is not None:
        return {"stopped": True, "was_running": False}
    try:
        control_call({"cmd": "quit"}, timeout=3)
    except Exception:
        pass
    try:
        _process.wait(timeout=6)
    except subprocess.TimeoutExpired:
        _process.terminate()
        try:
            _process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            _process.kill()
            _process.wait(timeout=3)
    _process = None
    return {"stopped": True, "was_running": True}


TOOLS = [
    {
        "name": "launch_3ms",
        "description": "Launch 3MS (offscreen by default) with its control "
                       "socket enabled and wait until it answers ping.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "binary": {"type": "string", "description": "Path to the 3ms binary (optional)"},
                "project": {"type": "string", "description": "Project file to open on launch (optional)"},
                "offscreen": {"type": "boolean", "description": "Run with QT_QPA_PLATFORM=offscreen (default true)", "default": True},
            },
        },
    },
    {
        "name": "stop_3ms",
        "description": "Quit the launched 3MS instance (graceful quit, then terminate/kill if needed).",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "ping",
        "description": "Ping the running 3MS instance via its control socket.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "status",
        "description": "Playback engine status: playing/recording, tempo, position, "
                       "length, sample rate, audio device, CPU load, loudness meter values.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "screenshot",
        "description": "Grab a PNG screenshot of a window (main, songeditor, pianoroll) "
                       "and return it as an image.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "target": {"type": "string", "enum": ["main", "songeditor", "pianoroll"], "default": "main"},
            },
        },
    },
    {
        "name": "ui_tree",
        "description": "Dump the main-window widget tree (class, name, text, geometry, "
                       "visibility) for semantic UI inspection.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "budget": {"type": "integer", "description": "Maximum number of widgets to include", "default": 3000},
            },
        },
    },
    {
        "name": "project_info",
        "description": "Current project: tempo, length, and every track with its clips "
                       "(start/length in ticks, mute state, sample record-arm).",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "play",
        "description": "Start (or toggle pause) song playback.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "stop_playback",
        "description": "Stop playback and finish any recording take.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "record",
        "description": "Start recording audio input onto a sample track (creates/arms a clip automatically).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "track": {"type": "string", "description": "Sample track name to record onto (optional)"},
            },
        },
    },
    {
        "name": "render",
        "description": "Start rendering the open project to a WAV file (async; poll render_status).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "Output WAV path (required)"},
            },
        },
    },
    {
        "name": "render_status",
        "description": "Poll the state/progress of a render started with render.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "config_get",
        "description": "Read one config value (group + key, e.g. audioengine/samplerate).",
        "inputSchema": {
            "type": "object",
            "required": ["group", "key"],
            "properties": {
                "group": {"type": "string"},
                "key": {"type": "string"},
            },
        },
    },
    {
        "name": "config_set",
        "description": "Write one config value; known live-apply keys (audio device settings, "
                       "background artwork, CAVA, tooltips, layer alphas) take effect immediately.",
        "inputSchema": {
            "type": "object",
            "required": ["group", "key", "value"],
            "properties": {
                "group": {"type": "string"},
                "key": {"type": "string"},
                "value": {"type": "string"},
            },
        },
    },
    {
        "name": "activate_window",
        "description": "Activate a workspace tab/subwindow by title substring (e.g. \"Mixer\", \"Piano-Roll\").",
        "inputSchema": {
            "type": "object",
            "required": ["title"],
            "properties": {"title": {"type": "string"}},
        },
    },
    {
        "name": "open_piano_roll",
        "description": "Open the Piano Roll on a MidiClip from the pattern store (by track name, clip index).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "track": {"type": "string", "description": "Pattern-store track name (optional)"},
                "clipIndex": {"type": "integer", "description": "Index among matching MidiClips (default 0)", "default": 0},
            },
        },
    },
    {
        "name": "open_settings",
        "description": "Open the Settings dialog (modal; dismiss with click_button).",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "name": "click_button",
        "description": "Click a button by exact text in any top-level window (e.g. \"Cancel\", \"OK\"). Optional includeHidden/index/geom (\"x,y,w,h\" parent-relative) disambiguate icon-only or hidden buttons.",
        "inputSchema": {
            "type": "object",
            "required": ["text"],
            "properties": {
                "text": {"type": "string"},
                "includeHidden": {"type": "boolean", "default": False},
                "index": {"type": "integer", "default": 0},
                "geom": {"type": "string"},
            },
        },
    },
    {
        "name": "activate_action",
        "description": "Trigger a QAction by text (exact match, else unique substring match) in any visible top-level window, e.g. a menu or toolbar action like \"CarlaRack\".",
        "inputSchema": {
            "type": "object",
            "required": ["text"],
            "properties": {"text": {"type": "string"}},
        },
    },
    {
        "name": "click_tree_item",
        "description": "Select and double-click a tree/list item by text (exact, else substring) in any visible top-level window, expanding parents as needed.",
        "inputSchema": {
            "type": "object",
            "required": ["text"],
            "properties": {"text": {"type": "string"}},
        },
    },
    {
        "name": "click_at",
        "description": "Click at main-window coordinates (same space as screenshots). Optional count (double-click) and button (left/right/middle). Hover is sent first.",
        "inputSchema": {
            "type": "object",
            "required": ["x", "y"],
            "properties": {
                "x": {"type": "integer"},
                "y": {"type": "integer"},
                "count": {"type": "integer", "default": 1},
                "button": {"type": "string", "default": "left"},
            },
        },
    },
    {
        "name": "open_automation",
        "description": "Open an automation clip in the Automation Editor (by track name, clip index).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "track": {"type": "string", "description": "Automation track name (optional)"},
                "clipIndex": {"type": "integer", "description": "Index among matching AutomationClips (default 0)", "default": 0},
            },
        },
    },
    {
        "name": "resize",
        "description": "Resize the main window (useful before screenshots).",
        "inputSchema": {
            "type": "object",
            "required": ["width", "height"],
            "properties": {
                "width": {"type": "integer"},
                "height": {"type": "integer"},
            },
        },
    },
    {
        "name": "add_track",
        "description": "Create a track on the song timeline. For instrument tracks, optionally load an instrument by internal plugin name (e.g. tripleoscillator, lb302, kicker, opulenz).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "type": {"type": "string", "enum": ["instrument", "sample", "automation", "group", "pattern"], "default": "instrument"},
                "name": {"type": "string", "description": "Track name (optional)"},
                "instrument": {"type": "string", "description": "Internal instrument plugin name for instrument tracks (optional)"},
            },
        },
    },
    {
        "name": "add_note",
        "description": "Add a MIDI note to an instrument track, creating its clip at clipPos (ticks, 192/bar) if none starts there. pos/len are ticks within the clip.",
        "inputSchema": {
            "type": "object",
            "required": ["key"],
            "properties": {
                "track": {"type": "string", "description": "Instrument track name (case-insensitive, optional if trackIndex given)"},
                "trackIndex": {"type": "integer", "description": "Zero-based index into song tracks (alternative to track name)"},
                "clipPos": {"type": "integer", "description": "Clip start position in ticks (default 0)", "default": 0},
                "pos": {"type": "integer", "description": "Note position within clip in ticks (default 0)", "default": 0},
                "len": {"type": "integer", "description": "Note length in ticks (default 48 = one beat)", "default": 48},
                "key": {"type": "integer", "description": "MIDI key number 0-127"},
                "vol": {"type": "integer", "description": "Velocity 0-200 (default 100)", "default": 100},
                "pan": {"type": "integer", "description": "Pan -100..100 (default 0)", "default": 0},
            },
        },
    },
    {
        "name": "save_project",
        "description": "Save the current project to a .mmpz/.mmp path.",
        "inputSchema": {
            "type": "object",
            "required": ["path"],
            "properties": {
                "path": {"type": "string"},
            },
        },
    },
    {
        "name": "list_notes",
        "description": "List MIDI notes of an instrument track (optionally only the clip starting at clipPos ticks).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "clipPos": {"type": "integer", "description": "Clip start in ticks; omit for all clips"},
            },
        },
    },
    {
        "name": "remove_note",
        "description": "Remove the note identified by key+pos (ticks within clip) from a clip.",
        "inputSchema": {
            "type": "object",
            "required": ["key"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "clipPos": {"type": "integer", "default": 0},
                "pos": {"type": "integer", "default": 0},
                "key": {"type": "integer"},
            },
        },
    },
    {
        "name": "move_note",
        "description": "Move/edit the note identified by key+pos: optional newKey, newPos, len, vol, pan overrides.",
        "inputSchema": {
            "type": "object",
            "required": ["key", "pos"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "clipPos": {"type": "integer", "default": 0},
                "key": {"type": "integer"},
                "pos": {"type": "integer"},
                "newKey": {"type": "integer"},
                "newPos": {"type": "integer"},
                "len": {"type": "integer"},
                "vol": {"type": "integer"},
                "pan": {"type": "integer"},
            },
        },
    },
    {
        "name": "set_track_volume",
        "description": "Set an instrument/sample track's volume (model units, typically 0-200).",
        "inputSchema": {
            "type": "object",
            "required": ["volume"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "volume": {"type": "number"},
            },
        },
    },
    {
        "name": "set_track_mute",
        "description": "Mute or unmute a track by name or index.",
        "inputSchema": {
            "type": "object",
            "required": ["muted"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "muted": {"type": "boolean"},
            },
        },
    },
    {
        "name": "set_master_volume",
        "description": "Set master volume (0-200, 100 = unity).",
        "inputSchema": {
            "type": "object",
            "required": ["volume"],
            "properties": {"volume": {"type": "integer"}},
        },
    },
    {
        "name": "add_automation",
        "description": "Create/extend an automation clip: target masterVolume, or trackVolume/trackPan of a named track. points are [posTicksWithinClip, value] pairs in model units.",
        "inputSchema": {
            "type": "object",
            "required": ["target", "points"],
            "properties": {
                "target": {"type": "string", "enum": ["masterVolume", "trackVolume", "trackPan"]},
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "clipPos": {"type": "integer", "default": 0},
                "len": {"type": "integer", "description": "Clip length ticks (default: last point pos + 192)"},
                "progression": {"type": "string", "enum": ["linear", "discrete", "bezier", "cubic"], "default": "linear"},
                "points": {"type": "array", "items": {"type": "array"}},
            },
        },
    },
    {
        "name": "list_params",
        "description": "List automatable parameters of a track's instrument (default) or FX chain (scope trackFx/channelFx), with current values and ranges. Use path/name values with set_param.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "scope": {"type": "string", "enum": ["instrument", "trackFx", "channelFx"], "default": "instrument"},
                "effectIndex": {"type": "integer", "description": "Only this effect's params (FX scopes)"},
            },
        },
    },
    {
        "name": "set_param",
        "description": "Set one parameter (matched by full path or display name from list_params) in the given scope.",
        "inputSchema": {
            "type": "object",
            "required": ["param", "value"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "scope": {"type": "string", "enum": ["instrument", "trackFx", "channelFx"], "default": "instrument"},
                "effectIndex": {"type": "integer"},
                "param": {"type": "string"},
                "value": {},
            },
        },
    },
    {
        "name": "add_effect",
        "description": "Add a native effect (internal plugin name, e.g. dynamicsprocessor, eq, delay, flanger, compressor) to a track FX chain (trackFx) or its mixer channel FX chain (channelFx).",
        "inputSchema": {
            "type": "object",
            "required": ["effect"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "scope": {"type": "string", "enum": ["trackFx", "channelFx"], "default": "trackFx"},
                "effect": {"type": "string"},
            },
        },
    },
    {
        "name": "set_instrument",
        "description": "Replace an instrument track's instrument by internal plugin name.",
        "inputSchema": {
            "type": "object",
            "required": ["instrument"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "instrument": {"type": "string"},
            },
        },
    },
    {
        "name": "load_sample",
        "description": "Load a sample file: onto a sample track as a clip at clipPos, or into an AudioFileProcessor instrument track.",
        "inputSchema": {
            "type": "object",
            "required": ["path"],
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "path": {"type": "string"},
                "clipPos": {"type": "integer", "default": 0},
            },
        },
    },
    {
        "name": "set_humanize",
        "description": "Configure timing/volume/pitch humanization on an instrument track (any subset of fields).",
        "inputSchema": {
            "type": "object",
            "properties": {
                "track": {"type": "string"},
                "trackIndex": {"type": "integer"},
                "enabled": {"type": "boolean"},
                "timing": {"type": "number", "description": "Max timing deviation ms"},
                "volume": {"type": "number", "description": "Max volume deviation percent"},
                "pitch": {"type": "number", "description": "Max pitch deviation cents"},
            },
        },
    },
    {
        "name": "open_project",
        "description": "Open a project file (.mmp/.mmpz) in the running instance.",
        "inputSchema": {
            "type": "object",
            "required": ["path"],
            "properties": {"path": {"type": "string"}},
        },
    },
]


def text_content(obj):
    return {"type": "text", "text": json.dumps(obj, indent=2)}


def call_tool(name, arguments):
    arguments = arguments or {}
    if name == "launch_3ms":
        return [text_content(launch(
            binary=arguments.get("binary", ""),
            project=arguments.get("project", ""),
            offscreen=arguments.get("offscreen", True),
        ))]
    if name == "stop_3ms":
        return [text_content(stop())]
    if name == "ping":
        return [text_content(control_call({"cmd": "ping"}))]
    if name == "status":
        return [text_content(control_call({"cmd": "status"}))]
    if name == "screenshot":
        result = control_call({"cmd": "screenshot", "target": arguments.get("target", "main")})
        with open(result["path"], "rb") as fh:
            data = base64.b64encode(fh.read()).decode()
        return [
            {"type": "image", "data": data, "mimeType": "image/png"},
            text_content(result),
        ]
    if name == "ui_tree":
        return [text_content(control_call(
            {"cmd": "ui_tree", "budget": arguments.get("budget", 3000)}))]
    if name == "project_info":
        return [text_content(control_call({"cmd": "project_info"}))]
    if name == "play":
        return [text_content(control_call({"cmd": "play"}))]
    if name == "stop_playback":
        return [text_content(control_call({"cmd": "stop"}))]
    if name == "record":
        cmd = {"cmd": "record"}
        if arguments.get("track"):
            cmd["track"] = arguments["track"]
        return [text_content(control_call(cmd))]
    if name == "render":
        return [text_content(control_call({"cmd": "render", "path": arguments.get("path", "")}))]
    if name == "render_status":
        return [text_content(control_call({"cmd": "render_status"}))]
    if name == "config_get":
        return [text_content(control_call(
            {"cmd": "config_get", "group": arguments.get("group", ""), "key": arguments.get("key", "")}))]
    if name == "config_set":
        return [text_content(control_call({
            "cmd": "config_set",
            "group": arguments.get("group", ""),
            "key": arguments.get("key", ""),
            "value": arguments.get("value", ""),
        }))]
    if name == "activate_window":
        return [text_content(control_call({"cmd": "activate_window", "title": arguments.get("title", "")}))]
    if name == "open_piano_roll":
        return [text_content(control_call({"cmd": "open_piano_roll", "track": arguments.get("track", ""), "clipIndex": arguments.get("clipIndex", 0)}))]
    if name == "open_settings":
        return [text_content(control_call({"cmd": "open_settings"}))]
    if name == "click_button":
        click_params = {"cmd": "click_button", "text": arguments.get("text", "")}
        for opt in ("includeHidden", "index", "geom"):
            if opt in arguments:
                click_params[opt] = arguments[opt]
        return [text_content(control_call(click_params))]
    if name == "activate_action":
        return [text_content(control_call({"cmd": "activate_action", "text": arguments.get("text", "")}))]
    if name == "click_tree_item":
        return [text_content(control_call({"cmd": "click_tree_item", "text": arguments.get("text", "")}))]
    if name == "click_at":
        return [text_content(control_call({"cmd": "click_at", "x": arguments.get("x", 0), "y": arguments.get("y", 0), "count": arguments.get("count", 1), "button": arguments.get("button", "left")}))]
    if name == "open_automation":
        return [text_content(control_call({"cmd": "open_automation", "track": arguments.get("track", ""), "clipIndex": arguments.get("clipIndex", 0)}))]
    if name == "resize":
        return [text_content(control_call(
            {"cmd": "resize", "width": arguments.get("width", 0), "height": arguments.get("height", 0)}))]
    if name == "add_track":
        cmd = {"cmd": "add_track", "type": arguments.get("type", "instrument")}
        if arguments.get("name"):
            cmd["name"] = arguments["name"]
        if arguments.get("instrument"):
            cmd["instrument"] = arguments["instrument"]
        return [text_content(control_call(cmd))]
    if name == "add_note":
        cmd = {"cmd": "add_note", "key": arguments.get("key", 0)}
        for opt in ("track", "trackIndex", "clipPos", "pos", "len", "vol", "pan"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "save_project":
        return [text_content(control_call({"cmd": "save_project", "path": arguments.get("path", "")}))]
    if name == "list_notes":
        cmd = {"cmd": "list_notes"}
        for opt in ("track", "trackIndex", "clipPos"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "remove_note":
        cmd = {"cmd": "remove_note", "key": arguments.get("key", 0)}
        for opt in ("track", "trackIndex", "clipPos", "pos"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "move_note":
        cmd = {"cmd": "move_note", "key": arguments.get("key", 0), "pos": arguments.get("pos", 0)}
        for opt in ("track", "trackIndex", "clipPos", "newKey", "newPos", "len", "vol", "pan"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "set_track_volume":
        cmd = {"cmd": "set_track_volume", "volume": arguments.get("volume", 100)}
        for opt in ("track", "trackIndex"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "set_track_mute":
        cmd = {"cmd": "set_track_mute", "muted": arguments.get("muted", True)}
        for opt in ("track", "trackIndex"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "set_master_volume":
        return [text_content(control_call({"cmd": "set_master_volume", "volume": arguments.get("volume", 100)}))]
    if name == "add_automation":
        cmd = {"cmd": "add_automation", "target": arguments.get("target", ""), "points": arguments.get("points", [])}
        for opt in ("track", "trackIndex", "clipPos", "len", "progression"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "list_params":
        cmd = {"cmd": "list_params"}
        for opt in ("track", "trackIndex", "scope", "effectIndex"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "set_param":
        cmd = {"cmd": "set_param", "param": arguments.get("param", ""), "value": arguments.get("value")}
        for opt in ("track", "trackIndex", "scope", "effectIndex"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "add_effect":
        cmd = {"cmd": "add_effect", "effect": arguments.get("effect", ""), "scope": arguments.get("scope", "trackFx")}
        for opt in ("track", "trackIndex"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "set_instrument":
        cmd = {"cmd": "set_instrument", "instrument": arguments.get("instrument", "")}
        for opt in ("track", "trackIndex"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "load_sample":
        cmd = {"cmd": "load_sample", "path": arguments.get("path", "")}
        for opt in ("track", "trackIndex", "clipPos"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "set_humanize":
        cmd = {"cmd": "set_humanize"}
        for opt in ("track", "trackIndex", "enabled", "timing", "volume", "pitch"):
            if opt in arguments:
                cmd[opt] = arguments[opt]
        return [text_content(control_call(cmd))]
    if name == "open_project":
        return [text_content(control_call({"cmd": "open_project", "path": arguments.get("path", "")}))]
    raise RuntimeError(f"unknown tool: {name}")


def handle(request):
    method = request.get("method", "")
    req_id = request.get("id")
    params = request.get("params") or {}

    def result(payload):
        return {"jsonrpc": "2.0", "id": req_id, "result": payload}

    def error(code, message):
        return {"jsonrpc": "2.0", "id": req_id, "error": {"code": code, "message": message}}

    if method == "initialize":
        return result({
            "protocolVersion": PROTOCOL_VERSION,
            "capabilities": {"tools": {}},
            "serverInfo": {"name": SERVER_NAME, "version": SERVER_VERSION},
        })
    if method == "ping":
        return result({})
    if method == "tools/list":
        return result({"tools": TOOLS})
    if method == "tools/call":
        try:
            content = call_tool(params.get("name", ""), params.get("arguments"))
            return result({"content": content, "isError": False})
        except Exception as exc:
            log("tool error:", params.get("name"), exc)
            return result({
                "content": [{"type": "text", "text": str(exc)}],
                "isError": True,
            })
    if req_id is None:
        return None  # notification, no reply
    return error(-32601, f"method not found: {method}")


def main():
    log("listening on stdio, socket:", SOCKET_PATH)
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            request = json.loads(line)
        except json.JSONDecodeError:
            continue
        reply = handle(request)
        if reply is not None:
            sys.stdout.write(json.dumps(reply) + "\n")
            sys.stdout.flush()
    stop()


if __name__ == "__main__":
    main()
