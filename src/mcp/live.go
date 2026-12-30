package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strings"
	"time"
)

// No listener or localhost port. The editor creates a private, per-launch
// mailbox only after the user opts in. Each caller owns its response files.
var sessionName = regexp.MustCompile(`^mcp-[0-9a-f]{32}$`)
var offline = errors.New("Live editor access is off. In the open Aperture window enable Settings → Agents & MCP → Allow project access (Настройки → Агенты и MCP → Разрешить доступ к проекту). Ask the user to enable access, then retry aperture_state here. Do not switch to a detached session or use the CLI to simulate a visible edit.")

func appHome() (string, error) {
	if root := os.Getenv("APERTURE_HOME"); root != "" {
		return filepath.Abs(root)
	}
	if runtime.GOOS == "windows" {
		dir := os.Getenv("LOCALAPPDATA")
		if dir == "" {
			return "", errors.New("missing LOCALAPPDATA")
		}
		return filepath.Join(dir, "Aperture"), nil
	}
	root, err := os.UserHomeDir()
	if err != nil {
		return "", err
	}
	if runtime.GOOS == "darwin" {
		return filepath.Join(root, "Library", "Application Support", "Aperture"), nil
	}
	return filepath.Join(root, ".local", "share", "aperture"), nil
}
func editorDir() (string, error) {
	home, err := appHome()
	if err != nil {
		return "", err
	}
	base := filepath.Join(home, "MCP")
	info, err := os.Lstat(base)
	if err != nil || !info.IsDir() {
		return "", offline
	}
	name, err := readBounded(filepath.Join(base, "current"), 80)
	if err != nil || !sessionName.Match(name) {
		return "", offline
	}
	dir := filepath.Join(base, string(name))
	info, err = os.Lstat(dir)
	if err != nil || !info.IsDir() {
		return "", offline
	}
	if runtime.GOOS != "windows" && info.Mode().Perm()&0077 != 0 {
		return "", errors.New("the editor mailbox is not private. Disable and re-enable MCP")
	}
	return dir, nil
}

func checkView(p snapshot, args object) error {
	ids := list(args["ids"])
	action := str(args, "action")
	allowed := map[string]string{"select": "ids", "compare": "ids split", "stf": "enabled", "fit": "", "clear_compare": "", "recalculate": ""}
	if err := checkFields(args, "action", "revision "+allowed[action]); err != nil {
		return err
	}
	if action == "stf" && args["enabled"] == nil {
		return errors.New("set enabled to true or false")
	}
	if action == "select" && len(ids) == 0 {
		return errors.New("select requires ids")
	}
	if action == "compare" && len(ids) != 2 {
		return errors.New("compare requires two image IDs")
	}
	seen := map[int]bool{}
	for _, value := range ids {
		id := number(object{"id": value}, "id", 0)
		node := p.find(id)
		if node == nil || seen[id] {
			return fmt.Errorf("invalid or duplicate ID %d", id)
		}
		if k := str(node, "kind"); action == "compare" && k != "image" && k != "source" {
			return errors.New("choose source or result images for comparison")
		}
		seen[id] = true
	}
	return nil
}

func (s *session) remote(ctx context.Context, action, revision string, project []byte, args object) (object, []byte, error) {
	dir, err := editorDir()
	if err != nil {
		if errors.Is(err, offline) && revision == "" && ctx.Err() == nil {
			requestAccess()
		}
		return nil, nil, err
	}
	if revision != "" && !strings.HasPrefix(revision, filepath.Base(dir)+":") {
		return nil, nil, conflict
	}
	id, err := token()
	if err != nil {
		return nil, nil, err
	}
	name := func(prefix string) string { return filepath.Join(dir, prefix+"-"+id) }
	for _, p := range []string{"tmp", "in", "out", "data", "before", "snapshot"} {
		defer os.Remove(name(p))
	}
	until := time.Now().Add(12 * time.Second)
	req := subset(args, "graph", "ids", "enabled", "split", "tab", "intent", "width", "height", "beforeWidth", "beforeHeight", "nodeCount")
	req["wire"] = 1
	req["action"] = action
	req["revision"] = revision
	req["expires"] = until.UnixMilli()
	if action == "view" {
		req["view"] = args["action"]
	}
	b, err := json.Marshal(req)
	if err != nil {
		return nil, nil, err
	}
	if before, ok := args["original"].([]byte); ok && action == "trial" {
		if err = os.WriteFile(name("before"), before, 0600); err != nil {
			return nil, nil, err
		}
	}
	if len(project) > 0 {
		if err = os.WriteFile(name("data"), project, 0600); err != nil {
			return nil, nil, err
		}
	}
	if err = os.WriteFile(name("tmp"), b, 0600); err != nil {
		return nil, nil, err
	}
	if ctx.Err() != nil {
		return nil, nil, ctx.Err()
	}
	if err = os.Rename(name("tmp"), name("in")); err != nil {
		return nil, nil, err
	}

	ticker := time.NewTicker(30 * time.Millisecond)
	defer ticker.Stop()
	for n := 0; ; n++ {
		select {
		case <-ctx.Done():
			return nil, nil, ctx.Err()
		case now := <-ticker.C:
			b, err = readBounded(name("out"), 128<<10)
			if errors.Is(err, os.ErrNotExist) {
				if now.After(until) {
					return nil, nil, errors.New("Aperture did not answer in 12 seconds. Check Settings → MCP, close any modal dialog, then read aperture_state before retrying")
				}
				if n%10 == 9 {
					if d, _ := editorDir(); dir != d {
						return nil, nil, offline
					}
				}
				continue
			}
			if err != nil {
				return nil, nil, err
			}
			msg, err := decode(b)
			if err != nil {
				return nil, nil, err
			}
			if issue := str(msg, "error"); issue != "" {
				return nil, nil, errors.New(issue)
			}
			if number(msg, "wire", 0) != 1 || !strings.HasPrefix(str(msg, "revision"), filepath.Base(dir)+":") {
				return nil, nil, errors.New("unexpected Aperture reply. Use the server bundled with the open application")
			}
			var snapshot []byte
			if action == "snapshot" {
				snapshot, err = readBounded(name("snapshot"), maxProject)
			}
			return msg, snapshot, err
		}
	}
}

func (s *session) connection(ctx context.Context) (object, error) {
	if s.headless {
		return resultData(object{"mode": "headless", "connected": false, "message": "Private copy. Changes are not visible in Aperture. For work in the open window use the registered --live server."}), nil
	}
	_, _, err := s.remote(ctx, "status", "", nil, nil)
	if err != nil {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		return resultData(object{"mode": "live", "connected": false, "message": err.Error()}), nil
	}
	return resultData(object{"mode": "live", "connected": true, "message": "Editor responded. Call aperture_state to check the active project."}), nil
}

// Signal a pending connection without asking the editor to run any tool. The
// signal carries no paths, prompts, tool arguments or reusable credentials.
// Never create a profile at startup and never replace an existing file.
func requestAccess() {
	home, err := appHome()
	if err != nil {
		return
	}
	dir := filepath.Join(home, "MCP")
	info, err := os.Lstat(dir)
	if err != nil || !info.IsDir() {
		return
	}
	f, err := os.OpenFile(filepath.Join(dir, "access-request"), os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return
	}
	_, _ = f.WriteString("aperture-live-v1")
	_ = f.Close()
}
