# 3MS MCP control server

Lets MCP-capable AI agents drive a running 3MS instance: launch it
(offscreen by default), inspect engine/project/UI state, play and
record, screenshot windows, change live-applied settings, and render
projects — all through the in-app control socket
(`3ms --control <socket>`, see `src/gui/ControlServer.cpp`).

No dependencies beyond Python 3 (the server speaks raw MCP
JSON-RPC over stdio). Diagnostics go to stderr; the driven 3MS
instance logs to `$TMPDIR/3ms-mcp-3ms.log`.

## Client configuration

Example for MCP clients that take a JSON server list:

```json
{
  "mcpServers": {
    "3ms": {
      "command": "python3",
      "args": ["/absolute/path/to/3ms/buildtools/mcp/3ms_mcp.py"],
      "env": {
        "3MS_BINARY": "/absolute/path/to/3ms/build-host/build/3ms"
      }
    }
  }
}
```

Environment variables:

- `3MS_BINARY` — binary to launch (default: `3ms` on `$PATH`, else
  `build-host/build/3ms` relative to the client's working directory)
- `3MS_CONTROL_SOCKET` — control socket path (default:
  `$TMPDIR/3ms-mcp-<pid>.sock`)

## Tools

`launch_3ms` / `stop_3ms` manage the instance lifecycle;
`ping`, `status`, `project_info`, `ui_tree`, `screenshot` inspect
it; `play`, `stop_playback`, `record`, `render($path)` +
`render_status`, `config_get`/`config_set` (live-apply keys take
effect immediately), and `open_project` drive it.

## Safety

The control socket is opt-in (`--control` flag or
`$3MS_CONTROL_SOCKET`) and owner-accessible only, but anyone who
can connect to it fully controls the application — treat it like a
debug shell for your own user account. Don't enable it in shared
or production sessions.
