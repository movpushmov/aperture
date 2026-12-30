package main

import (
	"bufio"
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

const initMsg = `{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}}`

func requestLine(method string, id int, p object) string {
	b, _ := json.Marshal(object{"jsonrpc": "2.0", "id": id, "method": method, "params": p})
	return string(b)
}
func transact(t *testing.T, requests ...string) map[string]object {
	t.Helper()
	var output bytes.Buffer
	runProtocol(context.Background(), strings.NewReader(strings.Join(requests, "\n")+"\n"), &output,
		func(_ context.Context, name string, args object) (object, error) {
			if name == "aperture_measure" {
				return nil, errors.New("missing input")
			}
			return resultData(object{"tool": name, "args": args}), nil
		})
	r := map[string]object{}
	for _, line := range bytes.Split(bytes.TrimSpace(output.Bytes()), []byte("\n")) {
		msg, err := decode(line)
		if err != nil {
			t.Fatal(err)
		}
		if msg["jsonrpc"] != "2.0" {
			t.Fatal(msg)
		}
		id := fmt.Sprint(msg["id"])
		if r[id] != nil {
			t.Fatalf("duplicate reply to %s", id)
		}
		r[id] = msg
	}
	return r
}
func TestDiscoveryAndLegacy(t *testing.T) {
	meta := object{metaPrefix + "protocolVersion": modern, metaPrefix + "clientInfo": object{"name": "test", "version": "1"}, metaPrefix + "clientCapabilities": object{}}
	r := transact(t, requestLine("tools/list", 0, nil), initMsg,
		`{"jsonrpc":"2.0","method":"notifications/initialized"}`, requestLine("ping", 2, object{}),
		requestLine("tools/list", 3, object{}), requestLine("tools/call", 4, object{"name": "aperture_state"}),
		requestLine("prompts/get", 5, object{"name": "improve", "arguments": object{"goal": "Хочу деталей"}}),
		requestLine("tools/call", 6, object{"name": "aperture_measure"}))
	if len(r) != 7 || r["0"]["error"] == nil || props(r["1"]["result"])["protocolVersion"] != legacy {
		t.Fatal("bad handshake")
	}
	if len(list(props(r["3"]["result"])["tools"])) != len(byName) || len(byName) < 15 {
		t.Fatal("tool list")
	}
	if props(props(r["4"]["result"])["structuredContent"])["tool"] != "aperture_state" {
		t.Fatal(r["4"])
	}
	if !strings.Contains(fmt.Sprint(r["5"]), "Хочу деталей") || !flagValue(props(r["6"]["result"]), "isError") {
		t.Fatal("prompt or tool failure")
	}
	modernReply := transact(t, requestLine("server/discover", 1, object{"_meta": meta}), requestLine("tools/call", 2, object{"_meta": meta, "name": "aperture_state"}), requestLine("tools/list", 3, object{"_meta": meta}), requestLine("prompts/list", 4, object{"_meta": meta}))
	for _, id := range []string{"1", "3", "4"} {
		v := props(modernReply[id]["result"])
		if number(v, "ttlMs", -1) < 0 || v["cacheScope"] != "private" {
			t.Fatal("missing cache fields for modern discovery or list")
		}
	}
	if props(modernReply["2"]["result"])["ttlMs"] != nil {
		t.Fatal("must not cache editor data")
	}
	for _, m := range modernReply {
		if props(m["result"])["resultType"] != "complete" {
			t.Fatal(m)
		}
	}
	meta[metaPrefix+"protocolVersion"] = "unknown"
	bad := transact(t, requestLine("server/discover", 1, object{"_meta": meta}))
	if number(props(bad["1"]["error"]), "code", 0) != -32022 {
		t.Fatal(bad)
	}
}
func TestInvalidDataIsRecoverable(t *testing.T) {
	for _, bad := range []string{`{`, `[]`, strings.Repeat("x", maxLine+200), `{"jsonrpc":"2.0","id":null,"method":"ping"}`} {
		r := transact(t, bad, initMsg)
		if len(r) != 2 || r["<nil>"]["error"] == nil || r["1"]["result"] == nil {
			t.Fatal("bad input desynchronized the stream")
		}
	}
	for _, data := range []object{
		{"name": "aperture_cli", "arguments": object{"command": "--aperture-agent"}},
		{"name": "aperture_measure", "arguments": object{"id": 1.5}},
		{"name": "aperture_edit", "arguments": object{"steps": []any{}}},
		{"name": "aperture_edit", "arguments": object{"revision": "test", "steps": []object{{"op": "add", "settings": object{"typo": 42}}}}},
		{"name": "aperture_state", "arguments": object{"dangerous": true}},
	} {
		r := transact(t, initMsg, requestLine("tools/call", 2, data))
		if !flagValue(props(r["2"]["result"]), "isError") {
			t.Fatal(r["2"])
		}
	}
}
func TestCancelWhileWorkerBusy(t *testing.T) {
	rd, wr := io.Pipe()
	defer rd.Close()
	outputR, outputW := io.Pipe()
	defer outputR.Close()
	done := make(chan struct{})
	started := make(chan struct{})
	go func() {
		defer close(done)
		defer outputW.Close()
		runProtocol(context.Background(), rd, outputW, func(ctx context.Context, name string, args object) (object, error) {
			close(started)
			<-ctx.Done()
			return nil, ctx.Err()
		})
	}()
	lines := bufio.NewReader(outputR)
	fmt.Fprintln(wr, initMsg)
	lines.ReadString('\n')
	fmt.Fprintln(wr, requestLine("tools/call", 2, object{"name": "aperture_state"}))
	select {
	case <-started:
	case <-time.After(2 * time.Second):
		t.Fatal("worker did not start")
	}
	fmt.Fprintln(wr, requestLine("ping", 3, object{}))
	reply, _ := lines.ReadString('\n')
	if !strings.Contains(reply, `"id":3`) {
		t.Fatal(reply)
	}
	fmt.Fprintln(wr, `{"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":2}}`)
	wr.Close()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("not cancelled")
	}
}
func TestArgumentsAndBoundaries(t *testing.T) {
	s := &session{}
	for _, cmd := range []string{"plugin", "node", "pack"} {
		for _, verb := range []string{"install", "git", "remove", "disable", "enable"} {
			if _, err := s.command(context.Background(), object{"command": cmd, "args": []any{verb}}); err == nil || !strings.Contains(err.Error(), "allow-install") {
				t.Fatal(cmd, verb)
			}
		}
	}
	for _, op := range []object{{"op": "set", "id": 1}, {"op": "template", "from": "1"}, {"op": "move", "id": 1}, {"op": "remove", "path": "/test"}, {"op": "add", "kind": "stretch", "alias": "1.hijack"}, {"op": "source", "path": "../../test"}} {
		if _, err := prepareStep(op); err == nil {
			t.Fatal(op)
		}
	}
	step, err := prepareStep(object{"op": "add", "kind": "snr", "inputs": object{"F10": 9, "F2": "clean", "F1": "1"}})
	if err != nil || fmt.Sprint(step["links"]) != "[map[port:F1 source:1] map[port:F2 source:clean] map[port:F10 source:9]]" {
		t.Fatal(step, err)
	}
	h := stack{}
	for i := 0; i < 120; i++ {
		h.push([]byte{byte(i)})
	}
	if len(h) != 40 || h.pop()[0] != 119 {
		t.Fatal("bad undo stack")
	}
	var cap captured
	io.Copy(&cap, strings.NewReader(strings.Repeat("a", 1<<20)))
	if cap.Len() != 192<<10 || !cap.truncated {
		t.Fatal("capture limit")
	}
}
func TestMailboxDisabledByDefault(t *testing.T) {
	home := t.TempDir()
	t.Setenv("APERTURE_HOME", home)
	if _, err := editorDir(); !errors.Is(err, offline) {
		t.Fatal(err)
	}
	dir := filepath.Join(home, "MCP")
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	os.WriteFile(filepath.Join(dir, "current"), []byte("../other"), 0600)
	if _, err := editorDir(); !errors.Is(err, offline) {
		t.Fatal(err)
	}
}

func TestInactiveEditorOnlyReceivesAnAnonymousSignal(t *testing.T) {
	home := t.TempDir()
	t.Setenv("APERTURE_HOME", home)
	d := filepath.Join(home, "MCP")
	if err := os.Mkdir(d, 0700); err != nil {
		t.Fatal(err)
	}
	s := session{}
	if _, err := s.execute(context.Background(), "aperture_create_project", object{"name": "Private project"}); !errors.Is(err, offline) {
		t.Fatal(err)
	}
	signal := filepath.Join(d, "access-request")
	b, err := os.ReadFile(signal)
	if err != nil || string(b) != "aperture-live-v1" {
		t.Fatal(string(b), err)
	}
	if entries, err := os.ReadDir(d); err != nil || len(entries) != 1 {
		t.Fatal(entries, err)
	}
	if err := os.WriteFile(signal, []byte("leave me"), 0600); err != nil {
		t.Fatal(err)
	}
	reply, err := s.connection(context.Background())
	if err != nil || flagValue(props(reply["structuredContent"]), "connected") {
		t.Fatal(reply, err)
	}
	b, err = os.ReadFile(signal)
	if err != nil || string(b) != "leave me" {
		t.Fatal(string(b), err)
	}
}

func TestCreateProjectValidatesChannelAndPathArguments(t *testing.T) {
	path := filepath.Join(t.TempDir(), "R.fits")
	for _, input := range []object{
		{"combine": "rgb"}, {"sources": []any{path, path}, "combine": "rgb"},
		{"sources": []any{"relative.fits"}},
	} {
		if _, err := sourceSteps(input); err == nil {
			t.Fatal(input)
		}
	}
	steps, err := sourceSteps(object{"combine": "lrgb", "sources": []any{path, path, path, path}})
	if err != nil || len(steps) != 6 || steps[0]["alias"] != "l" || steps[3]["alias"] != "b" || steps[4]["kind"] != "lrgb-combine" || steps[5]["op"] != "arrange" {
		t.Fatal(steps, err)
	}
}
