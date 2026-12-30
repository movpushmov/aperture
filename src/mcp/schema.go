package main

import (
	"encoding/json"
	"fmt"
	"math"
	"slices"
	"strings"
)

type tool struct {
	Name        string `json:"name"`
	Description string `json:"description"`
	Schema      object `json:"inputSchema"`
	Annotations object `json:"annotations"`
}

func str(o object, k string) string     { s, _ := o[k].(string); return s }
func flagValue(o object, k string) bool { b, _ := o[k].(bool); return b }
func number(o object, k string, def int) int {
	v, ok := o[k].(json.Number)
	if !ok {
		return def
	}
	n, _ := v.Int64()
	return int(n)
}

func field(kind, note string) object {
	a := object{"type": kind}
	if note != "" {
		a["description"] = note
	}
	return a
}
func text(note string) object           { return field("string", note) }
func options(note, words string) object { s := text(note); s["enum"] = strings.Fields(words); return s }
func integer(low, high int, note string) object {
	s := field("integer", note)
	s["minimum"] = low
	s["maximum"] = high
	return s
}
func fields(props object, required ...string) object {
	s := object{"type": "object", "properties": props, "additionalProperties": false}
	if len(required) > 0 {
		s["required"] = required
	}
	return s
}
func array(item object, max int, note string) object {
	s := field("array", note)
	s["items"] = item
	s["maxItems"] = max
	return s
}
func nodeRef(note string) object {
	return object{"description": note, "anyOf": []object{integer(1, 1000000, ""), text("Positive ID or local alias")}}
}

// Validate the exact subset of JSON Schema used below before constructing
// any internal job. File names and graph references are checked a second
// time by the corresponding Teyra operation.
func validate(v any, s object, path string) error {
	if choices, ok := s["anyOf"].([]object); ok {
		for _, nested := range choices {
			if validate(v, nested, path) == nil {
				return nil
			}
		}
		return fmt.Errorf("%s must be a node ID or alias", path)
	}
	bad := func() error { return fmt.Errorf("%s must be a %s", path, s["type"]) }
	switch s["type"] {
	case "object":
		o, ok := v.(object)
		if !ok {
			return bad()
		}
		required, _ := s["required"].([]string)
		for _, k := range required {
			if _, ok := o[k]; !ok {
				return fmt.Errorf("%s.%s is required", path, k)
			}
		}
		props, _ := s["properties"].(object)
		for k, val := range o {
			prop, ok := props[k].(object)
			if !ok {
				prop, ok = s["additionalProperties"].(object)
			}
			if !ok {
				return fmt.Errorf("unknown field %s.%.80s", path, k)
			}
			if err := validate(val, prop, path+"."+k); err != nil {
				return err
			}
		}
	case "array":
		items, ok := v.([]any)
		if !ok {
			return bad()
		}
		if len(items) > s["maxItems"].(int) {
			return fmt.Errorf("%s exceeds %d items", path, s["maxItems"])
		}
		for i, val := range items {
			if err := validate(val, s["items"].(object), fmt.Sprintf("%s[%d]", path, i)); err != nil {
				return err
			}
		}
	case "boolean":
		if _, ok := v.(bool); !ok {
			return bad()
		}
	case "integer", "number":
		num, ok := v.(json.Number)
		if !ok {
			return bad()
		}
		if s["type"] == "integer" {
			n, err := num.Int64()
			if err != nil {
				return bad()
			}
			if n < int64(s["minimum"].(int)) || n > int64(s["maximum"].(int)) {
				return fmt.Errorf("%s must be between %v and %v", path, s["minimum"], s["maximum"])
			}
		} else if n, err := num.Float64(); err != nil || math.IsInf(n, 0) || math.IsNaN(n) {
			return bad()
		}
	case "string":
		x, ok := v.(string)
		if !ok {
			return bad()
		}
		if len(x) > 131072 || strings.ContainsRune(x, 0) {
			return fmt.Errorf("%s is too long or contains NUL", path)
		}
		if set, ok := s["enum"].([]string); ok && !slices.Contains(set, x) {
			return fmt.Errorf("invalid %s. Choose from %s", path, strings.Join(set, ", "))
		}
	default:
		return fmt.Errorf("unknown schema at %s", path)
	}
	return nil
}

const cliCommands = "gpu images inspect stats quality batch convert pack verify-fits master calibrate register registration normalize stack align-stack preprocess drizzle cosmetic local-normalization debayer crop flip-x flip-y rotate90 rotate180 rotate270 resize background background-neutralization color-calibration histogram curves stretch recipe pixelmath range-mask project graph node plugin"

func settingsSchema() object {
	n := field("number", "")
	area := fields(object{"x": n, "y": n, "w": n, "h": n}, "x", "y", "w", "h")
	point := fields(object{"x": n, "y": n}, "x", "y")
	layer := fields(object{
		"channel": text("See channels in the catalogue, e.g. rgb, r, g, b"),
		"method":  options("", "pchip linear akima cubic"), "points": array(point, 128, "Empty for Hist. Curves require increasing x."),
		"shadows": n, "midtones": n, "highlights": n, "low": n, "high": n, "autoLevels": field("boolean", "Hist RGB only"),
	}, "channel", "points")
	return fields(object{
		"value":  field("number", "Amount, typically 0..1. For Hist/Curves replaces channel maps with the scalar transfer."),
		"radius": field("number", "Pixels 0..64"), "iterations": integer(1, 128, ""), "regularization": n,
		"mode":  text("Surface, registration or reference mode, per operation"),
		"extra": array(n, 31, "Additional installed node parameters in order"),
		"tones": array(layer, 13, "Full replacement for the channel maps"),
		"ghs":   fields(object{"strength": n, "intensity": n, "symmetry": n, "low": n, "high": n, "inverse": field("boolean", ""), "channel": options("", "rgb r g b lum")}),
		"snr":   fields(object{"align": field("boolean", ""), "reference": integer(0, 511, ""), "medianSignal": field("boolean", ""), "threshold": n, "adaptive": field("boolean", ""), "background": area, "signal": area}),
	})
}

func editSchema() object {
	ref := nodeRef("Node ID or earlier alias. In id and ids an alias means its operation.")
	return fields(object{
		"op":         options("", "source replace_source add set connect disconnect remove select rename move duplicate arrange group expand collapse ungroup rename_group rename_graph template"),
		"kind":       text("Exact aperture_catalog kind for add, e.g. denoise, builtin/pixelmath or node/my.id"),
		"expression": text("Project-local PixelMath for kind expression. Use $T, amount (=settings.value), and optionally Mask. Example: $T * amount."),
		"alias":      text("Optional local name for add, source, template or duplicate. Use letters, digits and underscores."),
		"id":         ref, "ids": array(ref, 512, "Selection for group, move, duplicate, remove"),
		"from":     nodeRef("Image ID for add/connect/template. Alias means its result. For remove-stars use alias.star_mask or alias.background."),
		"port":     text("Input for from or disconnect, default image"),
		"inputs":   object{"type": "object", "description": "Map named ports to image IDs/aliases. E.g. {\"r\":1,\"g\":2,\"b\":3} or {\"image\":5,\"mask\":\"m\"}. SNR uses F1, F2, ...", "additionalProperties": nodeRef("Image")},
		"reassign": field("boolean", "Allow connect to replace an occupied input"),
		"name":     text("New title, or shelf name for template"), "group": integer(1, 1000000, "Existing subgraph ID"),
		"settings": settingsSchema(), "arguments": array(text(""), 16, "Positional values for builtin/ processes. Use aperture_catalog with details."),
		"path":  text("Absolute path for source, replace_source or .agraph template"),
		"frame": integer(0, 1000000, "Physical FITS HDU / XISF image index"),
		"dx":    field("number", "Horizontal displacement"), "dy": field("number", "Vertical displacement"),
	}, "op")
}

func definitions() []tool {
	rev := text("Exact revision returned by aperture_state. Re-read after any change.")
	node := integer(1, 1000000, "Node ID, defaults to the selected result")
	lane := integer(0, 1, "Zero-based output on an operation. Prefer an image ID.")
	draft := text("Optional trial token returned by aperture_edit or aperture_improve")
	region := fields(object{
		"x": integer(0, 100000000, ""), "y": integer(0, 100000000, ""),
		"width": integer(1, 720, ""), "height": integer(1, 720, ""),
	}, "x", "y", "width", "height")
	region["description"] = "Optional full-resolution crop in display pixels. The origin is the top left of the full image."
	read := func(name, description string, s object) tool {
		return tool{"aperture_" + name, description, s, object{"readOnlyHint": true, "openWorldHint": false}}
	}
	write := func(name, description string, s object) tool {
		return tool{"aperture_" + name, description, s, object{"readOnlyHint": false, "destructiveHint": name != "create_project", "idempotentHint": false, "openWorldHint": name == "cli"}}
	}
	projectSources := array(text("Absolute path to the first image of a FITS or XISF file"), 126, "Optional source images. For a channel combination give the files in channel order.")
	combine := options("Optional combination of 3 mono files (R,G,B) or 4 (L,R,G,B). Omit to leave separate.", "rgb lrgb")
	return []tool{
		read("connection", "Check whether Aperture is connected to the visible editor, offline or headless, without reading a project. Follow the returned instructions if disconnected.", fields(object{})),
		write("create_project", "Create and select a new Aperture project in the live window. Other projects, including unsaved ones, remain open. Provide a name for a blank project or include sources and optionally combine mono channels. This does not save a file.", fields(object{
			"name": text("Project name, up to 120 characters"), "revision": rev, "sources": projectSources, "combine": combine,
		}, "name")),
		read("state", "Start here. Inspect the open editor (including unsaved work) or headless project, revision, sources, selections, operations, results and external connections. In live mode editor.projects lists open tabs and the active one. Use id for parameters and history.", fields(object{
			"id": node, "draft": draft, "offset": integer(0, 512, ""), "limit": integer(1, 128, "Default 48 nodes"), "details": field("boolean", "Include settings and positions"),
		})),
		read("catalog", "Discover all graph tools, available inputs and outputs, templates, installed nodes and WASM plug-ins from this copy of Aperture. Filter by kind or name and use details for parameter defaults.", fields(object{"query": text("Substring, e.g. mask or builtin/"), "details": field("boolean", ""), "offset": integer(0, 4096, ""), "limit": integer(1, 128, "Default 64")})),
		read("measure", "Full Float32 statistics and bounded per-channel median, MAD, 1st/99th percentiles and estimated STF. Use before and after an edit. Counts below zero and above one refer to samples.", fields(object{"id": node, "lane": lane, "draft": draft, "region": region})),
		read("preview", "See the rendered PNG and histogram. Optionally compare an original image to a draft on the same scale. STF stretches only the display. To compare with export set stf=false.", fields(object{"id": node, "lane": lane, "draft": draft, "region": region, "stf": field("boolean", "Default false"), "compareTo": integer(1, 1000000, "Original image ID to show first and use as the display reference")})),
		read("improve", "Build a conservative first draft from the actual image statistics. Returns before and after previews without changing the project. Review the result before committing, or adjust the suggested steps in aperture_edit.", fields(object{"revision": rev, "id": node, "style": options("Default natural", "gentle natural detailed")}, "revision")),
		write("edit", "Apply atomic edits to the active graph. Set trial=true for a preview and a draft token, leaving the original untouched. Example steps [{\"op\":\"add\",\"kind\":\"denoise\",\"from\":5,\"alias\":\"clean\",\"settings\":{\"value\":0.15}},{\"op\":\"add\",\"kind\":\"stretch\",\"from\":\"clean\"}]. An operation creates its output images automatically.", fields(object{
			"revision": rev, "draft": text("Optional prior draft to refine in another trial"), "steps": array(editSchema(), 128, "Ordered graph operations"), "trial": field("boolean", "Do not commit. Return a preview of the selected output."), "compareTo": integer(1, 1000000, "Original image for a trial comparison"),
		}, "revision", "steps")),
		write("commit", "Apply the reviewed draft in one Undo step, if the original project is unchanged.", fields(object{"draft": text("Draft token")}, "draft")),
		write("history", "Undo or redo a graph edit.", fields(object{"revision": rev, "action": options("", "undo redo")}, "revision", "action")),
		write("project", "Open an .aproj or .aperture-project, create a project, switch open projects with switch_project and tab, branch/add/switch graphs, save a new project copy or .agraph, or store a template. Never overwrites files.", fields(object{"revision": rev, "action": options("", "new open branch new_graph switch switch_project save library"), "tab": integer(0, 31, "Live only. Zero-based project tab from editor.projects.titles"), "sources": projectSources, "combine": combine, "name": text("Title for new, branch, new_graph"), "path": text("Absolute path for open or save"), "graph": integer(0, 31, "Zero-based graph index for switch"), "history": field("boolean", "Keep history in .aproj, default true")}, "action", "revision")),
		write("export", "Export a new FITS, XISF, TIFF (Float32), PNG or JPEG file from a result. Display-only STF is excluded.", fields(object{"revision": rev, "id": node, "lane": lane, "path": text("New absolute output path with extension"), "depth": integer(8, 16, "PNG only, 8 or 16"), "space": text("sRGB, Display P3 or Adobe RGB (1998)")}, "revision", "path")),
		write("view", "Control the live editor selection, frame the graph, set display STF, show a side by side or split comparison, or recalculate.", fields(object{"revision": rev, "action": options("", "select fit stf compare clear_compare recalculate"), "ids": array(node, 512, "Select one or more IDs, or two for compare"), "enabled": field("boolean", "Required for stf"), "split": field("boolean", "Split comparison")}, "revision", "action")),
		read("help", "Read the exact syntax for all Aperture file-processing commands and their options. Optionally filter by command.", fields(object{"command": options("", cliCommands)})),
		write("cli", "Run one public Aperture command with literal arguments. Use aperture_help, absolute paths, and new outputs. Includes FITS/XISF tools, calibration, alignment, integration, PSF, drizzle, batch jobs, projects, recipes, PixelMath, Teyra/WASM nodes and packs. No shell. Managing plug-ins and Git installs requires --allow-install.", fields(object{"command": options("", cliCommands), "inputText": text("Optional inline Teyra (node compile) or JSON (batch plan or recipe). Put @input in args instead of the source file. Example args: [\"compile\",\"@input\",\"studio.gain\",\"Gain\",\"/absolute/gain.anode\",\"1.2\"]."), "args": array(text("One argument"), 8192, "Exclude the command name. Each item is a single argument, including paths with spaces.")}, "command")),
	}
}

var tools = definitions()
var byName = func() map[string]tool {
	m := map[string]tool{}
	for _, t := range tools {
		m[t.Name] = t
	}
	return m
}()
