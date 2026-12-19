# VRoidBridge MCP

An MCP (Model Context Protocol) server that drives **VRoid Studio** in the background on Windows.

It starts VRoid Studio, injects a small native DLL into the Unity IL2CPP process, keeps the app rendering without focus, clicks UI elements through the game's own input layer and captures the window. No mouse movement, no window messages, no need to have VRoid in the foreground.

Tested with **VRoid Studio 2.17.1** (Unity 6000.0.62f1, IL2CPP, x64). Other versions may work but the internal class/method layout can change between releases.

## How it works

| Layer | File | Job |
|---|---|---|
| Native bridge | `src/VRoidBridge.cpp` | Injected DLL. Named pipe `\\.\pipe\vroidbridge`. Calls IL2CPP methods: `RunInBackgroundUtil.EnableRunInBackgroundScoped()` and `UserInput.PointerEventEmulator.EmitOnClickEvent(x, y, button)`. |
| Injector | `src/inject.cpp` | `inject.exe <pid> <dll>` – `OpenProcess` + `CreateRemoteThread(LoadLibraryW)`. |
| MCP server | `server.py` | stdio MCP server (FastMCP). Starts VRoid, injects the DLL, translates screenshots + clicks, exposes tools. |

Background rendering is the key trick: VRoid normally pauses when unfocused. Calling `EnableRunInBackgroundScoped` (and keeping the returned scope object alive via a GC handle) sets `Application.runInBackground = true`, so the UI keeps updating and `PrintWindow` returns real frames.

Clicks go through Unity's own pointer emulation instead of `PostMessage`. The MCP tool takes screenshot coordinates (top-left origin) and flips Y because Unity's UI origin is bottom-left.

## Requirements

- Windows 10/11 x64
- VRoid Studio 2.x installed
- Python 3.10+
- Python packages: `mcp`, `pillow`
- To build the C++ parts: Visual Studio 2022 (Community or Build Tools) with the **Desktop development with C++** workload

## Build

```bat
build.bat
```

Outputs `src\VRoidBridge.dll` and `src\inject.exe`. Prebuilt binaries for the tested version (2.17.1) may be present in `src\`; if so you can skip the build.

## Run / register with an MCP client

The server uses stdio. Point your client at Python running `server.py`:

```json
{
  "mcpServers": {
    "vroidbridge": {
      "command": "python",
      "args": ["C:\\path\\to\\VRoidBridge_MCP\\server.py"]
    }
  }
}
```

If VRoid Studio is not in a standard location, set the `VROID_EXE` environment variable to the full path of `VRoidStudio.exe`. Otherwise the server searches `C:\Program Files\VRoidStudio`, `C:\Program Files (x86)\VRoidStudio`, `%LOCALAPPDATA%\Programs\VRoidStudio`, `<repo>\VRoidStudio` and `<repo>\VRoidStudio.exe`.

Do not run two VRoid Studio instances at once; the server targets a single window.

## Tools

| Tool | Arguments | Description |
|---|---|---|
| `vroid_start` | – | Start VRoid Studio if needed, inject the bridge, enable background rendering. |
| `vroid_stop` | – | Kill `VRoidStudio.exe`. |
| `vroid_status` | – | Report window, bridge, background flag and client size. |
| `vroid_ui_click` | `x`, `y`, `button=0` | Click at screenshot coordinates (0,0 top-left). `button`: 0 left, 1 right, 2 middle. |
| `vroid_screenshot` | `path=""` | Save a PNG of the window and return the path (default: next to `server.py`). |
| `vroid_bridge_cmd` | `cmd` | Send a raw pipe command: `PING`, `RUNINBG`, `GETRUNINBG`, `DIAG`, `UICLICK x y button`. |

A typical loop: `vroid_start` → `vroid_screenshot` → look at the image → `vroid_ui_click` → `vroid_screenshot` again.

### Coordinates

`vroid_ui_click` expects **client-area pixel coordinates** matching the screenshot (the window's title bar is not included). The tool checks the bounds against `GetClientRect` and flips Y for Unity before sending `UICLICK`. Coordinates depend on VRoid's window size and UI layout, so always take a fresh screenshot before clicking.

## Known limitations

- `EmitOnClickEvent` only fires for `InputButton` 0 (left) in testing; right/middle are accepted but may not trigger UI.
- The last click in a transition may return `{"ok": false}` / an exception even though the UI action happened; check with a screenshot.
- UI coordinates and class names are version-specific (verified on 2.17.1). A VRoid update can break the bridge until the IL2CPP names are updated.
- A corrupted VRoid installation fails at startup with `globalgamemanagers` / `data.unity3d` errors. Reinstall VRoid if that happens.

## License

MIT – see `LICENSE`.
