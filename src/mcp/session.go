package main

import (
	"context"
	"errors"
	"fmt"
	"path/filepath"
	"strings"
	"time"
)

var conflict = errors.New("the project or selection changed. Read aperture_state again and review the new revision before editing")

type draft struct {
	id      string
	project snapshot
}
type stack [][]byte

func (s *stack) push(v []byte) {
	*s = append(*s, v)
	total := 0
	for i := len(*s) - 1; i >= 0; i-- {
		total += len((*s)[i])
		if total > 32<<20 || len(*s)-i > 40 {
			(*s)[i] = nil
			*s = (*s)[i+1:]
			break
		}
	}
}
func (s *stack) pop() []byte {
	at := len(*s) - 1
	v := (*s)[at]
	(*s)[at] = nil
	*s = (*s)[:at]
	return v
}

// There is one owner, the serialized tool worker in runProtocol.
// A headless session never writes back to its source .aproj.
type session struct {
	config
	engine
	current    snapshot
	undo, redo stack
	drafts     []draft
}

func (s *session) read(ctx context.Context, intent string) (snapshot, error) {
	if !s.headless {
		msg, raw, err := s.remote(ctx, "snapshot", "", nil, object{"intent": intent})
		if err != nil {
			return snapshot{}, err
		}
		return parseSnapshot(str(msg, "revision"), raw, props(msg["editor"]))
	}
	if s.current.raw == nil {
		req := object{"action": "new", "name": "Aperture"}
		if s.project != "" {
			req = object{"action": "open", "path": s.project}
		}
		next, err := s.job(ctx, nil, req)
		if err != nil {
			return snapshot{}, err
		}
		rev, err := token()
		if err != nil {
			return snapshot{}, err
		}
		s.current, err = parseSnapshot(rev, next.raw, nil)
		if err != nil {
			return snapshot{}, err
		}
	}
	return s.current, nil
}

func (s *session) change(ctx context.Context, base snapshot, action string, next []byte, args object) (object, error) {
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	var p snapshot
	var err error
	if s.headless {
		if action == "view" {
			return nil, errors.New("view controls require an open editor. For headless use an edit with op=select or a preview with stf=true")
		}
		src, dest := &s.undo, &s.redo
		if action == "redo" {
			src, dest = dest, src
		}
		history := action == "undo" || action == "redo"
		if history {
			if len(*src) == 0 {
				return nil, fmt.Errorf("nothing to %s", action)
			}
			next = (*src)[len(*src)-1]
		}
		rev, err := token()
		if err != nil {
			return nil, err
		}
		p, err = parseSnapshot(rev, next, nil)
		if err != nil {
			return nil, err
		}
		if history {
			src.pop()
			dest.push(base.raw)
		} else {
			s.undo.push(base.raw)
			s.redo = nil
		}
		s.current = p
	} else {
		msg, _, callErr := s.remote(ctx, action, base.revision, next, args)
		if callErr != nil {
			return nil, callErr
		}
		if len(next) > 0 {
			p, err = parseSnapshot(str(msg, "revision"), next, props(msg["editor"]))
		} else {
			p, err = s.read(ctx, "")
		}
		if err != nil {
			return nil, err
		}
	}
	s.drafts = nil
	info := p.summary()
	info["mode"] = "live"
	if s.headless {
		info["mode"] = "headless"
	}
	return resultData(info), nil
}

func (s *session) resolveDraft(p snapshot, id string) (snapshot, error) {
	if id == "" {
		return p, nil
	}
	for _, d := range s.drafts {
		if d.id == id {
			if d.project.revision != p.revision {
				return snapshot{}, conflict
			}
			return d.project, nil
		}
	}
	return snapshot{}, errors.New("unknown or expired draft. Use aperture_state and prepare a new trial")
}

func (s *session) execute(ctx context.Context, name string, args object) (reply object, err error) {
	action := strings.TrimPrefix(name, "aperture_")
	intent := action
	switch {
	case action == "edit" && flagValue(args, "trial"):
		intent = "trial"
	case action == "project":
		intent = str(args, "action")
	case action == "create_project":
		intent = "new"
	}
	// The editor reports in-progress work while the CLI is running. Never
	// turn an already completed export into a retry if its notice is lost.
	revision := ""
	if !s.headless {
		defer func() {
			if revision == "" || ctx.Err() != nil {
				return
			}
			end := ""
			if err != nil {
				end = "failed"
			} else {
				switch intent {
				case "export", "save", "library", "cli", "measure", "preview":
					end = intent + "_done"
				}
			}
			if end == "" {
				return
			}
			short, stop := context.WithTimeout(ctx, time.Second)
			defer stop()
			_, _, _ = s.remote(short, "status", revision, nil, object{"intent": end})
		}()
	}
	switch action {
	case "connection":
		return s.connection(ctx)
	case "help":
		return s.help(ctx, str(args, "command"))
	case "catalog", "cli":
		if !s.headless {
			msg, _, checkErr := s.remote(ctx, "status", "", nil, object{"intent": intent})
			if checkErr != nil {
				return nil, checkErr
			}
			revision = str(msg, "revision")
		}
		if action == "cli" {
			return s.command(ctx, args)
		}
		out, err := s.job(ctx, nil, object{"action": "catalog"})
		if err != nil {
			return nil, err
		}
		return resultData(catalog(out.data, args)), nil
	}
	base, err := s.read(ctx, intent)
	if err != nil {
		return nil, err
	}
	revision = base.revision
	if _, ok := args["revision"]; ok && str(args, "revision") != base.revision {
		return nil, conflict
	}
	if _, ok := args["draft"]; ok && str(args, "draft") == "" {
		return nil, errors.New("empty draft token")
	}
	p, err := s.resolveDraft(base, str(args, "draft"))
	if err != nil {
		return nil, err
	}
	switch action {
	case "state":
		state, err := p.state(args)
		if err != nil {
			return nil, err
		}
		state["mode"] = "live"
		if s.headless {
			state["mode"] = "headless"
			state["canUndo"] = len(s.undo) > 0
			state["canRedo"] = len(s.redo) > 0
		}
		state["allowInstall"] = s.allowInstall
		return resultData(state), nil
	case "commit":
		if str(args, "draft") == "" {
			return nil, errors.New("required draft token missing")
		}
		return s.change(ctx, base, "edit", p.raw, nil)
	case "edit":
		return s.edit(ctx, base, p, args, nil)
	case "improve":
		return s.improve(ctx, p, args)
	case "measure":
		req := subset(args, "id", "lane", "region")
		req["action"] = "measure"
		out, err := s.job(ctx, p.raw, req)
		if err != nil {
			return nil, err
		}
		out.data["revision"] = p.revision
		out.data["id"] = number(args, "id", p.selected())
		if args["region"] != nil {
			out.data["region"] = args["region"]
		}
		return resultData(out.data), nil
	case "preview":
		return s.preview(ctx, base, p, args, nil)
	case "export":
		return s.export(ctx, p, args)
	case "history":
		return s.change(ctx, p, str(args, "action"), nil, nil)
	case "create_project":
		req := subset(args, "name", "revision", "sources", "combine")
		req["action"] = "new"
		return s.manage(ctx, p, req)
	case "project":
		return s.manage(ctx, p, args)
	case "view":
		if err := checkView(p, args); err != nil {
			return nil, err
		}
		return s.change(ctx, p, "view", nil, args)
	}
	return nil, errors.New("unknown Aperture tool")
}

func (s *session) manage(ctx context.Context, p snapshot, args object) (object, error) {
	action := str(args, "action")
	req := object{"action": action}
	allowed := map[string]string{"open": "path", "save": "path history", "switch": "graph", "new": "name sources combine", "switch_project": "tab", "new_graph": "name", "branch": "name", "library": ""}
	if err := checkFields(args, "action", "revision "+allowed[action]); err != nil {
		return nil, err
	}
	switch action {
	case "switch_project":
		at := number(args, "tab", -1)
		if s.headless {
			return nil, errors.New("switch_project requires an open editor")
		}
		if at < 0 || at >= len(list(props(p.view["projects"])["titles"])) {
			return nil, errors.New("choose a tab from aperture_state.editor.projects.titles")
		}
		return s.change(ctx, p, action, nil, subset(args, "tab"))
	case "open", "save":
		path := str(args, "path")
		if !filepath.IsAbs(path) {
			return nil, errors.New("an absolute project path is required")
		}
		req["path"] = path
		if action == "save" && args["history"] != nil {
			req["history"] = args["history"]
		}
	case "new", "new_graph", "branch":
		name := strings.TrimSpace(str(args, "name"))
		if name == "" {
			return nil, errors.New("a name is required")
		}
		req["name"] = name
		if action == "new" {
			steps, err := sourceSteps(args)
			if err != nil {
				return nil, err
			}
			if len(steps) > 0 {
				req["edits"] = steps
			}
		}
	case "switch":
		if args["graph"] == nil {
			return nil, errors.New("a graph index is required")
		}
		req["graph"] = args["graph"]
	}
	out, err := s.job(ctx, p.raw, req)
	if err != nil {
		return nil, err
	}
	if action == "new" && req["edits"] != nil {
		created, err := parseSnapshot(p.revision, out.raw, nil)
		if err != nil {
			return nil, err
		}
		if len(list(created.graph["nodes"])) == 0 {
			return nil, errors.New("the installed worker does not support importing files on project creation. Update the full application")
		}
	}
	if action == "save" || action == "library" {
		return resultData(object{"saved": true, "revision": p.revision, "destination": str(args, "path"), "action": action}), nil
	}
	return s.change(ctx, p, action, out.raw, subset(req, "graph"))
}

func (s *session) export(ctx context.Context, p snapshot, args object) (object, error) {
	path := str(args, "path")
	if !filepath.IsAbs(path) {
		return nil, errors.New("an absolute output path is required")
	}
	format := map[string]string{".fit": "FITS", ".fits": "FITS", ".xisf": "XISF", ".tiff": "TIFF", ".tif": "TIFF", ".jpg": "JPEG", ".jpeg": "JPEG", ".png": "PNG"}[strings.ToLower(filepath.Ext(path))]
	if format == "" {
		return nil, errors.New("unsupported export extension")
	}
	depth := number(args, "depth", 16)
	if args["depth"] != nil && (format != "PNG" || depth != 8 && depth != 16) {
		return nil, errors.New("depth applies to PNG only and must be 8 or 16")
	}
	if args["space"] != nil && (format == "FITS" || format == "XISF") {
		return nil, errors.New("FITS and XISF preserve the original channels. Omit space")
	}
	req := subset(args, "id", "lane", "path", "space")
	req["action"] = "export"
	req["format"] = format
	req["depth"] = depth
	_, err := s.job(ctx, p.raw, req)
	if err != nil {
		return nil, err
	}
	if format == "JPEG" {
		depth = 8
	} else if format != "PNG" {
		depth = 32
	}
	return resultData(object{"path": path, "format": format, "depth": depth, "id": number(args, "id", p.selected()), "revision": p.revision}), nil
}
