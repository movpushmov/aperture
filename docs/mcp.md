# Edit an astrophoto with an MCP agent

[По-русски](mcp.ru.md)

Open a project and select a blue image node. Ask your agent to bring out a faint nebula, keep the star colors and compare the result with the original. You can also give it an open-ended request such as “Make this shot look great.” Clients that support MCP prompts can use `improve` with an optional goal.

Aperture provides the editing tools. Your MCP client provides the model and asks for tool permissions. A model with vision can look at the original and the candidate side by side. A text-only client can use measurements, graph parameters and histograms.

## Connect to the editor

1. Install the full application. The server and worker ship with it. Aperture needs no extra runtime, model key or SDK.
2. Click **MCP** in the toolbar or open **Settings → Agents & MCP**. Enable **Allow project access** for this window. The badge turns green.
3. For Codex, use **Copy command** and run it once in a terminal (PowerShell on Windows). For clients using `mcpServers`, choose **Copy JSON** and merge the `aperture` entry into the existing configuration. Keep the other entries.
4. Start a new chat. Try “Use aperture_connection and aperture_state to check the live editor. Show me the selected image with aperture_preview.”

The copied command uses the actual installation path. For a typical Mac installation it looks like this.

```sh
codex mcp add aperture -- '/Applications/Aperture.app/Contents/MacOS/aperture-mcp' --live
```

| Platform | Server path |
| --- | --- |
| macOS | `Aperture.app/Contents/MacOS/aperture-mcp` |
| Windows | `Resources\aperture-mcp.exe` in the directory containing `Aperture.exe` |
| Linux | `/usr/bin/aperture-mcp` for the Debian package or `Resources/aperture-mcp` in the portable archive |

The client launches the server and uses [MCP over stdio](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/stdio). No network port is opened. The editor accepts local messages in a private session directory. The last window to grant access is the active one. Switching access off or closing the window stops new calls to that editor. A file operation already underway may finish. Enable access again after restarting Aperture. Clients can keep the server registration across launches. If you move the app, copy and run the command again. Check the path with `codex mcp get aperture`. To remove the entry, run `codex mcp remove aperture`.

**Only use a trusted client.** Access allows reading frames and projects available to your account, changing unsaved work and creating files. Previews, paths, parameters and measurements are returned to the MCP client. A cloud-based client may send them to its model provider. Use a local model for sensitive data. The editor switch controls the live bridge. It does not sandbox other programs running under your account.

## Watch what the agent does

Ask the agent to call `aperture_connection`. The visible editor reports `"mode":"live"` and `"connected":true`. If access is off, the MCP button turns amber when a client asks to connect. The request contains no project data. Grant access and retry the command. Missed commands are never replayed.

When a project opens or a trial arrives, the MCP settings page returns to the canvas. The toolbar shows progress. Click **MCP** to see the last five activity labels for this window. The preview pane shows the current trial. Drag the divider to compare the two images. Closing a trial hides the comparison. Only committing the draft changes the graph.

To create a new project, call `aperture_create_project` with `{"name":"Veil"}`. You can include source files and combine three mono channels in R, G, B order as follows.

```json
{
  "name": "Veil",
  "sources": ["/absolute/R.fits", "/absolute/G.fits", "/absolute/B.fits"],
  "combine": "rgb"
}
```

For `lrgb`, supply L, R, G, B in that order. Omit `combine` to import separate frames. Import validates the sources before opening the new tab. In live mode, existing projects stay open, including unsaved ones. Read `aperture_state.editor.projects` for the tab titles, dirty flags and zero-based active index. To go back, call `aperture_project` with `{"action":"switch_project","tab":0,"revision":"<revision>"}`. Saving a copy is a separate action.

## Work on a separate project

Use `--headless` instead of `--live` to start empty. Use `--project /absolute/path/field.aproj` to start with an independent copy. A private project lives as long as that server process. Ask the agent to save it to a new file before ending the session. Files you export and changes to the extension or template library persist on disk. Headless sessions run with the file permissions of the local user.

For long integrations, allow enough time in your client's tool timeout. After a disconnection, inspect the current state and any output file before repeating a command.

## Tool reference

| Tool | What it does |
| --- | --- |
| `aperture_connection` | Checks the connection mode and whether the live editor is reachable. |
| `aperture_create_project` | Creates and selects a blank project or imports frames and optionally combines mono channels. |
| `aperture_state` | Reads the active graph, selections, subgraphs and revision, including unsaved changes. Supply `id` for settings and node history. |
| `aperture_catalog` | Lists operations, ports, output types, templates, installed nodes and plug-ins. Use `query` and `details: true` to find parameters, modes and defaults. |
| `aperture_measure` | Measures the Float32 frame or region. Includes full statistics, per-channel sampled median, MAD, percentiles, a noise estimate and linked STF levels. |
| `aperture_preview` | Shows a PNG up to 720 pixels on its longest side and a histogram. Add `compareTo` for a before-and-after comparison on the same display scale. |
| `aperture_improve` | Builds a trial branch from actual measurements. Choose `gentle`, `natural` or `detailed`. |
| `aperture_edit` | Applies an ordered list of graph edits atomically. `trial: true` renders a candidate without changing the project. Otherwise the edit takes effect immediately. |
| `aperture_commit` | Applies the exact reviewed draft while the base revision is still current. |
| `aperture_history` | Undoes or redoes a graph edit. The live editor shares its history with the agent. |
| `aperture_project` | Creates or opens a project copy, branches, adds or switches graphs, saves a copy or adds a template. |
| `aperture_export` | Writes a new Float32 FITS, XISF or TIFF, an 8/16-bit PNG or an 8-bit JPEG. |
| `aperture_view` | Selects nodes, frames the graph, controls display STF, recalculates or shows a side-by-side or split comparison in the live editor. |
| `aperture_help` | Gets the command-line syntax for the installed build. |
| `aperture_cli` | Runs a public Aperture command with literal arguments. Includes calibration, registration, integration, drizzle, PSF, quality checks, batch processing, recipes, PixelMath, packages and Teyra/WASM nodes. |

Use `"region": {"x":40,"y":60,"width":120,"height":90}` in preview or measure to inspect a crop at native resolution. Coordinates start at the top left of the full image. Both dimensions must be at most 720. The inspector's display transfer is reported as `scale`. `stf: true` affects the display only.

## Make a reversible change

Read `aperture_state` and copy its opaque `revision`. In this example node 5 is the selected image. Pass the following arguments to `aperture_edit`.

```json
{
  "revision": "<revision>",
  "trial": true,
  "compareTo": 5,
  "steps": [
    {"op": "add", "kind": "denoise", "from": 5, "alias": "clean", "settings": {"value": 0.13, "radius": 1}},
    {"op": "add", "kind": "stretch", "from": "clean", "alias": "hist", "settings": {"value": 0.42}}
  ]
}
```

An operation creates its own output image nodes. In `from` and `inputs`, an alias refers to a result. In `id` and `ids`, it names the operation itself. Use `stars.star_mask` and `stars.background` for the two outputs of `remove-stars` aliased to `stars`. A masked operation can use `"inputs": {"image": 5, "mask": "stars.star_mask"}`. The editor validates the same port and cycle rules for all clients.

Use the returned `draft` to preview, measure, inspect or refine the candidate with another trial. Apply it with `aperture_commit` and that token. Alternatively, start with `aperture_improve` and the current revision. Inspect sky, color, fine structure and star cores before deciding. The suggested processing is an editable starting point.

The server keeps the last three trials in memory. A change to the base revision invalidates old drafts. Review the user's changes before retrying. One committed edit takes one Undo. File exports, opening projects and extension management are separate from graph history.

## Write a node or run a batch

Add a formula to just this project with an edit step such as `{"op":"add","kind":"expression","from":5,"expression":"$T * amount","settings":{"value":0.92}}`. For a compiled node, pass the following arguments to `aperture_cli` with a new absolute output path.

```json
{
  "command": "node",
  "args": ["compile", "@input", "studio.gain", "Gain", "/absolute/gain.anode", "1.25"],
  "inputText": "export native fn process_channel(value: f32, amount: f32): f32 { return value * amount; }"
}
```

The bundled compiler builds and probes the WASM module. You can also supply a source file or wrap an existing WASM binary. See [Node authoring](../APERTURE-NODES.md).

For file processing, call `aperture_help` with a command such as `{"command":"stack"}`. In `aperture_cli` pass each argument separately, with absolute paths and no shell quoting. The temporary `@input` file is also available for JSON in `recipe` and `batch plan`. Installing from Git or a file and enabling, disabling or removing plug-ins require an explicit server launch with `--allow-install`. Review the code and its source before granting that access.
