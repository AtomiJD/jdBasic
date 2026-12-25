# jdBasic MCP Server

[Docs home](README.md) · [Tour](tour.md) · [Language reference](languages.md) · [Module library](../lib/README.md)

The jdBasic binary doubles as a [Model Context Protocol](https://modelcontextprotocol.io/) server, exposing the persistent jdBasic VM to any MCP-aware client (Claude Code/Desktop, Cursor, Cline, Continue, Zed, Windsurf, custom agents via the official SDKs, ...).

It gives an LLM a fast, local, deterministic sandbox for vectorised array work, APL-style data pipelines, and (optionally) native compilation of jdBasic programs.

---

## Quickstart

### 1. Install jdBasic

Either build from source or grab a pre-built binary from the [releases page](https://github.com/AtomiJD/jdBasic/releases). The "Core" asset is enough for the MCP server.

```bash
# Linux / macOS
MCPSERVER=1 HTTP=1 ./build.sh

# Windows (Developer Command Prompt for VS 2022)
build.bat MCPSERVER HTTP
```

### 2. Wire it into your MCP client

Add an entry to your client's MCP config (`.mcp.json`, `claude_desktop_config.json`, `mcp.json`, etc.):

```json
{
  "mcpServers": {
    "jdbasic": {
      "command": "/absolute/path/to/jdbasic",
      "args": ["--mcp"]
    }
  }
}
```

`jdb_doc` resolves `doc/languages.md` relative to the binary's own directory first, then falls back to the working directory, so a redistributed bundle (which ships `doc/languages.md` next to the EXE) works without any extra config. Set `"cwd"` only if you also want `jdb_load` to resolve relative file paths against a specific folder.

Optional environment:

- `JDBASIC_MCP_LOG=1`: write JSON-RPC traffic to stderr for debugging.

### 3. Try it

In your client, ask the agent to call `jdb_eval` with `code: "PRINT SUM(IOTA(20))"`. You should see `210`.

---

## Transports

`jdbasic --mcp` speaks **stdio** JSON-RPC and works with every MCP client. It is the only transport built into the binary; there is no HTTP command-line option.

An **HTTP** variant exists as a jdBasic program, the demo server in `jdb/demos/mcp_server/server.jdb` (see its [README](../jdb/demos/mcp_server/README.md)). It serves MCP's Streamable HTTP transport on `127.0.0.1:7321` and offers a smaller tool set: in-memory `jdb_save_state` / `jdb_restore_state` in place of the workspace tools, and no `jdb_recompile`, `jdb_reset`, `jdb_stop` / `jdb_status` / `jdb_resume` or `timeout_ms`. Start it from the repo root with `build/jdBasic.exe jdb/demos/mcp_server/server.jdb`, then point the client at it:

```json
{
  "mcpServers": {
    "jdbasic": { "type": "http", "url": "http://127.0.0.1:7321/mcp" }
  }
}
```

It binds to localhost only. Keep it that way unless you put authentication in front; there is no built-in auth and the tools can execute arbitrary code (see *Security* below).

---

## Client setup notes

### Claude Code / Claude Desktop

Drop the snippet from *Quickstart* into the project's `.mcp.json` (Claude Code) or into `claude_desktop_config.json` (Claude Desktop, OS-specific path under `Application Support` / `%APPDATA%`). Restart the client. Tools appear as `mcp__jdbasic__*`.

### ChatGPT Desktop (Mac / Windows)

ChatGPT Desktop ships native MCP stdio support. Settings → *Developer* → *MCP Servers* → add an entry with the same `command` / `args` / `cwd` shape as above. The browser-only ChatGPT (chat.openai.com) does **not** speak MCP stdio; for that you need the HTTP demo server plus a public HTTPS tunnel (Cloudflare Tunnel / ngrok) and your own auth proxy. Treat that as remote code execution and gate it behind a bearer token at minimum.

### Cursor / Cline / Continue / Zed / Windsurf

All five accept the standard MCP server config object. Paths differ (`~/.cursor/mcp.json`, Cline's settings UI, Continue's `~/.continue/config.json`, ...) but the JSON snippet is identical to the Claude one, with the same `command`, `args` and `cwd`.

---

## Tools

All tools share a single persistent VM instance: variables, `FUNC`s, and loaded modules live across calls within one client session.

| Tool | Purpose |
|---|---|
| `echo` | Connectivity smoke test. Returns the input. |
| `jdb_eval` | Execute jdBasic statements; captured stdout is returned and state persists. Optional `result` expression ships a second pure-JSON block; optional `timeout_ms` watchdog (default 30000, 0 = off) parks a runaway chunk without wedging the VM. |
| `jdb_check` | Lint without running. Faster than the `--lint` subprocess. |
| `jdb_load` | Run a `.jdb` file on the VM in the background (so subsequent `jdb_eval` can call its functions). Waits up to `wait_ms` (default 2000) for the first `STOP` or the end and returns the state and what the program printed; later output and a runtime error come with the next `jdb_status`, `jdb_eval` or `jdb_resume`, under `[script output]`. `jdb_resume` waits and reports the same way. |
| `jdb_recompile` | Re-read a `.jdb` from disk and merge its `FUNC`/`SUB` into the live VM, for live-coding while a script is STOPped. |
| `jdb_vars` | List currently-bound variables, each with its shape and a length-capped value preview (`max_chars`). |
| `jdb_funcs` | List user-defined `FUNC` / `SUB` / `ASYNC FUNC` with signatures. |
| `jdb_doc` | Substring lookup against `doc/languages.md`. Authoritative answer for "does jdBasic have function X". |
| `jdb_savews` / `jdb_loadws` | Persist / restore a `<name>.jsws` workspace file in the server's working directory: the user globals plus the source of every successful `jdb_eval` call this session, so `FUNC`/`SUB` defined through `jdb_eval` come back. Functions that came from `jdb_load` or `jdb_recompile` are not saved and are undefined after `jdb_loadws`; load the file again. `jdb_loadws` resets the VM first. |
| `jdb_reset` | Clear the VM to a clean slate (the `CLEARWS` equivalent); workspace files on disk are untouched. |
| `jdb_stop` / `jdb_status` / `jdb_resume` | Pause a running script, report VM state (`running` / `stopped` / `idle`), and continue after a `STOP`. The reader thread fast-paths `jdb_stop`/`jdb_status` so they answer even while another call is busy. |
| `jdb_run_native` | Run any shell command line in a child process and return combined stdout+stderr with the exit code. Despite the name it does not compile anything; to test a native build, pass e.g. `build/jdBasic.exe -c prog.jdb` and then the produced `.exe`. Optional `timeout_ms` (default 120000, 0 = wait forever); on timeout the call returns an error but the process may keep running. It gives the client a full shell on the host. |
| `jdb_nodes` | The running programs on the [Node Bus](NodeBus.md): node `name@host`, IP, PID, scope and the topics each one publishes. The server joins as node `mcp` on first use, in the lan scope when `JDB_NODE_KEY` is set. Answers while a script runs. Builds with `NET`. |
| `jdb_peek` | The next value of a Node Bus topic (a retained topic answers at once): publisher, sequence number and the value, long arrays summarised. Optional `timeout_ms` (default 2000). Builds with `NET`. |

### Your own tools: `--tools` and `--tools-only`

`jdbasic --mcp --tools <dir>` adds one tool for every `.json` file in
`<dir>`. Each file names the tool and a jdBasic `FUNC` that answers it:

```json
{
  "name": "run_recipe",
  "description": "Run one recipe as a dry run and return its output.",
  "inputSchema": {"type": "object", "properties": {"id": {"type": "string"}}},
  "handler": "RunRecipe",
  "module": "C:/tools/ai_tools.jdb"
}
```

The server runs each `module` once at start, and again after `jdb_reset`
and `jdb_loadws`, which clear the VM. A call runs the `handler`
with the call's `arguments` as a JSON string; the handler parses it with
`JSON.PARSE` and returns the answer: a string, or a map with

| Key | What |
|---|---|
| `text` | The text of the answer. |
| `images` | An array of paths of PNG or JPG files, each at most 3750000 bytes, all together 15000000. The client gets them as pictures it can look at, after the text. |
| `error` | `TRUE` marks the call as failed. |

A map with another key is an error. What the handler prints comes before its
text. An error the handler raises is the answer of a failed call, and so is
the reason why its module did not load.

```basic
FUNC Look(args$)
    DIM a = JSON.PARSE(args$)
    SCENE.SNAPSHOT(JDB.GLOBAL_GET(a{"scene"}), JDB.GLOBAL_GET(a{"camera"}), "look.png", 640, 360)
    RETURN {"text": "the scene " + a{"scene"}, "images": ["look.png"]}
ENDFUNC
```

A handler runs on the same thread as `jdb_eval` and sees the same globals,
so it can draw a scene that `jdb_eval` built. A global made after the module
was loaded is read with `JDB.GLOBAL_GET(name$)`. While a program of
`jdb_load` runs, a call answers `VM busy`, like `jdb_eval`. `IMPORT` in a
module looks in the working directory of the server and in the library, not
beside the module.

With `--tools` the built-in tools of the table above stay available,
so a client can still run any code through `jdb_eval` or
`jdb_run_native`. `jdbasic --mcp --tools-only <dir>` offers the tools
of `<dir>` and nothing else; `tools/list` shows only them and a call to
any other name is refused. Use it whenever an agent should reach your
automations only through the tools you wrote.

### Optional builtin namespaces (build-flag gated)

`jdb_eval` exposes whatever the binary was built with; gate on `OS.FEATURE(name$)`:

- `SQLITE` (`SQL.*`): an embedded SQLite engine, statically linked (no DLL/install). Query a `.db` straight from the VM.
- `UIA` (`UIA.*`): Windows UI Automation, the controls of any window as text and actions on them. Windows only.
- `PYTHON` (`PYTHON$` / `PY.EVAL` / `PY.SET` / `PY.GET` / `PY.DIR$` / `PY.HELP$`): an embedded CPython interpreter with one persistent namespace, so you can reach numpy/scipy/etc. for what jdBasic can't do natively, handing arrays back and forth with zero subprocess cost. Values convert recursively (list↔array, dict↔map, numpy/`array.array`→native array). The **first** heavy import (e.g. `numpy`) in a cold process can exceed the default 30 s `timeout_ms`; raise it on that first call, after which it stays warm.

### Why the persistent VM matters

Most code-execution MCP servers spawn a fresh interpreter per call. jdBasic does not; `jdb_eval` reuses the same VM, so:

- Heavy data stays in memory between turns (no re-loading a CSV every call).
- Function definitions accumulate: define once, call many times.
- The agent can iterate on a hot dataset without paying startup cost on every step.

### Why `jdb_doc` matters

Models hallucinate language-specific builtins constantly. `jdb_doc` lets the agent check a name in one tool call before it hits `jdb_eval`. It is a case-insensitive substring match on the entry and heading lines of `doc/languages.md` and returns up to 8 hits, so query a full name: `MAP.EXISTS` returns that entry, while `MAP` alone returns the first 8 lines that contain those letters anywhere (the `Map` type, `FOR EACH`, `IMPORT` via `LLMAPI`, ...) and may never reach the `MAP.*` functions.

---

## Distribution

### Release tracks

The MCP server build does **not** require LLVM. Native compilation does. Ship two assets:

| Asset | Build flags | Size | Dependencies |
|---|---|---|---|
| `jdbasic-core-<os>-<arch>` | `MCPSERVER=1 HTTP=1` | ~8 MB | OpenSSL (system) |
| `jdbasic-full-<os>-<arch>` | `MCPSERVER=1 HTTP=1 GFX=1 IMGUI=1 NATIVEC=1` | ~25 MB + libs | OpenSSL, SDL3, LLVM-18, `libjdbrt.so` |

Most MCP users only need Core. Full is for users who want to compile native `.exe`s (`jdbasic -c`, for example through `jdb_run_native`) or use the GFX/IMGUI built-ins inside `jdb_eval`.

### LLVM specifically

The Full build links **dynamically** against `libLLVM-18.so` (~100 MB system library). Three options:

1. **System install** (recommended): Linux `apt install llvm-18`, macOS `brew install llvm@18`, Windows official LLVM 18 installer. Smallest download, easy update path.
2. **Sidecar bundle**: ship `libLLVM-18.so` in the release tarball next to `jdbasic`. Adds ~100 MB but needs no setup by the user.
3. **Static link**: possible but produces a 200+ MB binary. Not recommended.

Generated native `.exe`s never link LLVM; they only need `libjdbrt.so` shipped alongside them.

### Where to list it

- GitHub Releases: primary distribution.
- [`modelcontextprotocol/servers`](https://github.com/modelcontextprotocol/servers): the main community list. Open a PR with a one-line entry.
- [Smithery](https://smithery.ai), [Glama](https://glama.ai/mcp/servers): MCP registries, for discoverability.

---

## Security

`jdb_eval` and `jdb_run_native` execute arbitrary code on the host: `jdb_run_native` passes its `command` straight to the system shell, and the VM behind `jdb_eval` exposes:

- Filesystem read/write (`OPEN`, `KILL`, `MKDIR`, ...)
- Process spawn (`OS.EXEC`, `SHELL`)
- Network I/O (`HTTP.GET`, sockets)
- Native FFI (`DECLARE FUNC`)

`--tools-only <dir>` (see *Your own tools*) removes both from the
server, so only the handlers you wrote can run.

This is intentional, because it is a developer tool. **Do not expose the HTTP demo server to the public internet**, and treat the stdio server as you would treat a local shell. Run it under your own user, not as root.

---

## Troubleshooting

- **Client shows "tool not found"**: confirm `jdbasic --version` lists `MCP` in its features. If not, the binary was built without `MCPSERVER=1`.
- **`jdbasic -c` fails inside `jdb_run_native`**: the binary has no native backend (Core build, no `NATIVEC`). Switch to Full. `jdb_run_native` itself works in every build.
- **Hung calls**: set `JDBASIC_MCP_LOG=1` and check stderr; long-running `jdb_eval` calls may be a slow user program (e.g. an infinite `DO LOOP`). The first `import numpy` (or another big package) in a `PYTHON` build can take tens of seconds on a cold process while the OS / antivirus scans its native modules. Raise `timeout_ms` on that first call; later imports are instant.
