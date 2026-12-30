package main

import (
	"bytes"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"image"
	"image/png"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
)

const maxProject = 8 << 20

type engine struct{ cli, root string }
type output struct {
	raw, pixels   []byte
	data, picture object
}

type captured struct {
	buf       bytes.Buffer
	truncated bool
}

func (b *captured) Len() int       { return b.buf.Len() }
func (b *captured) String() string { return b.buf.String() }
func (b *captured) Write(p []byte) (int, error) {
	const max = 192 << 10
	n := len(p)
	if n > max-b.Len() {
		b.truncated = true
		p = p[:max-b.Len()]
	}
	_, err := b.buf.Write(p)
	return n, err
}

func (e engine) run(ctx context.Context, args ...string) (string, error) {
	cmd := exec.CommandContext(ctx, e.cli, args...)
	// Clients often start in an unrelated working directory. Do not publish
	// relative files into it or resolve an executable from the caller's PATH.
	cmd.Dir = e.root
	configureChild(cmd)
	cmd.WaitDelay = 3 * time.Second
	var stdout, stderr captured
	cmd.Stdout = &stdout
	cmd.Stderr = &stderr
	err := cmd.Run()
	if ctx.Err() != nil {
		return "", ctx.Err()
	}
	out := strings.TrimSpace(stdout.String())
	if msg := strings.TrimSpace(stderr.String()); msg != "" {
		if out != "" {
			out += "\n"
		}
		out += msg
	}
	if stdout.truncated || stderr.truncated {
		out += "\n[Output truncated]"
	}
	if err != nil {
		return "", fmt.Errorf("Aperture %w\n%s", err, out)
	}
	return out, nil
}

func readBounded(path string, max int) ([]byte, error) {
	info, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() || info.Size() > int64(max) {
		return nil, errors.New("unexpected file type or size from Aperture")
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	b, err := io.ReadAll(io.LimitReader(f, int64(max+1)))
	if err == nil && len(b) > max {
		err = errors.New("Aperture file too large")
	}
	return b, err
}

func decode(data []byte) (object, error) {
	d := json.NewDecoder(bytes.NewReader(data))
	d.UseNumber()
	var obj object
	if d.Decode(&obj) != nil || obj == nil || d.Decode(new(any)) != io.EOF {
		return nil, errors.New("invalid Aperture response")
	}
	return obj, nil
}

func pngBlock(dir string, meta object, pixels *[]byte) (object, error) {
	w, h := number(meta, "width", 0), number(meta, "height", 0)
	if w < 1 || h < 1 || w > 720 || h > 720 {
		return nil, errors.New("invalid preview dimensions")
	}
	rgba, err := readBounded(filepath.Join(dir, "preview.rgba"), w*h*4)
	if err != nil || len(rgba) != w*h*4 {
		return nil, errors.New("invalid RGBA preview")
	}
	*pixels = rgba
	img := &image.RGBA{Pix: rgba, Stride: 4 * w, Rect: image.Rect(0, 0, w, h)}
	var buf bytes.Buffer
	if err := png.Encode(&buf, img); err != nil {
		return nil, err
	}
	return object{"type": "image", "mimeType": "image/png", "data": base64.StdEncoding.EncodeToString(buf.Bytes())}, nil
}

// The worker reads one private request and an immutable project snapshot.
// Only a fully validated next project can cross the commit boundary.
func (e engine) job(ctx context.Context, project []byte, req object) (output, error) {
	var out output
	if err := ctx.Err(); err != nil {
		return out, err
	}
	dir, err := os.MkdirTemp(e.root, "job-")
	if err != nil {
		return out, err
	}
	defer os.RemoveAll(dir)
	req["cache"] = filepath.Join(e.root, "cache")
	request, err := json.Marshal(req)
	if err != nil {
		return out, err
	}
	if len(request) > maxLine {
		return out, errors.New("job exceeds 1 MiB. Split the steps into smaller calls")
	}
	if err = os.WriteFile(filepath.Join(dir, "request.json"), request, 0600); err != nil {
		return out, err
	}
	if len(project) > 0 {
		if err = os.WriteFile(filepath.Join(dir, "current.aperture-project"), project, 0600); err != nil {
			return out, err
		}
	}
	if _, err = e.run(ctx, "--aperture-agent", dir); err != nil {
		return out, err
	}
	action := str(req, "action")
	switch action {
	case "new", "open", "edit", "switch", "branch", "new_graph":
		out.raw, err = readBounded(filepath.Join(dir, "next.aperture-project"), maxProject)
	case "save", "library", "export":
	default:
		var b []byte
		b, err = readBounded(filepath.Join(dir, "reply.json"), 8<<20)
		if err == nil {
			out.data, err = decode(b)
		}
		if err == nil && action == "preview" {
			out.picture, err = pngBlock(dir, out.data, &out.pixels)
		}
	}
	return out, err
}
