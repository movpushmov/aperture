package main

import (
	"errors"
	"fmt"
	"strings"
)

func props(x any) object { o, _ := x.(object); return o }
func list(x any) []any   { items, _ := x.([]any); return items }
func subset(o object, keys ...string) object {
	r := object{}
	for _, k := range keys {
		if v, ok := o[k]; ok && v != nil && v != "" {
			r[k] = v
		}
	}
	return r
}

type snapshot struct {
	revision         string
	raw              []byte
	doc, graph, view object
}

func parseSnapshot(rev string, data []byte, view object) (snapshot, error) {
	p, err := decode(data)
	if err != nil {
		return snapshot{}, err
	}
	active := number(p, "active", -1)
	graphs := list(p["graphs"])
	if active < 0 || active >= len(graphs) || props(graphs[active]) == nil {
		return snapshot{}, errors.New("invalid active graph")
	}
	return snapshot{rev, data, p, props(graphs[active]), view}, nil
}
func (p snapshot) selected() int { return number(p.graph, "selected", 0) }
func (p snapshot) find(id int) object {
	for _, node := range list(p.graph["nodes"]) {
		if item := props(node); number(item, "id", 0) == id {
			return item
		}
	}
	return nil
}
func kindOf(node object) string {
	switch k := str(node, "kind"); k {
	case "builtin":
		return k + "/" + str(node, "command")
	case "plugin", "custom":
		id := str(props(node["definition"]), "id")
		if str(props(node["definition"]), "kind") == "expression" && strings.HasPrefix(id, "mcp.expression.") {
			return "expression"
		}
		if k == "plugin" && str(node, "command") == id {
			return "wasm/" + id
		}
		return "node/" + id
	default:
		return k
	}
}

func (p snapshot) summary() object {
	g := list(p.doc["graphs"])
	graphs := make([]object, 0, len(g))
	for i, v := range g {
		gr := props(v)
		graphs = append(graphs, object{"index": i, "title": gr["title"], "nodes": len(list(gr["nodes"]))})
	}
	info := object{"revision": p.revision, "project": p.doc["title"], "active": p.doc["active"], "graphs": graphs,
		"selected": p.selected(), "nodesTotal": len(list(p.graph["nodes"]))}
	if len(p.view) > 0 {
		info["editor"] = p.view
	}
	return info
}

func (p snapshot) state(args object) (object, error) {
	result := p.summary()
	nodes := list(p.graph["nodes"])
	id := number(args, "id", 0)
	start, limit := number(args, "offset", 0), number(args, "limit", 48)
	details := flagValue(args, "details") || id != 0
	items := make([]object, 0, limit)
	used := map[int]bool{}
	for i, n := range nodes {
		node := props(n)
		key := number(node, "id", 0)
		if id != 0 && id != key || id == 0 && (i < start || i >= start+limit) {
			continue
		}
		used[key] = true
		item := subset(node, "id", "title", "path", "frame", "channels", "view")
		item["kind"] = kindOf(node)
		if str(node, "kind") == "image" && str(node, "command") == "mask" {
			item["mask"] = true
		}
		if str(node, "kind") == "snr" {
			item["slots"] = node["slots"]
		}
		if details {
			item["x"] = node["x"]
			item["y"] = node["y"]
			if k := str(node, "kind"); k != "source" && k != "image" {
				item["settings"] = node["settings"]
				if node["arguments"] != nil {
					item["arguments"] = node["arguments"]
				}
				if id != 0 && node["history"] != nil {
					item["history"] = node["history"]
				}
				if node["definition"] != nil {
					item["definition"] = subset(props(node["definition"]), "id", "name", "kind", "parameter", "parameters", "expression", "mask")
				}
			}
		}
		items = append(items, item)
	}
	if id != 0 && len(items) == 0 {
		return nil, fmt.Errorf("unknown node %d", id)
	}
	edges := []object{}
	for _, v := range list(p.graph["edges"]) {
		edge := props(v)
		if used[number(edge, "from", 0)] || used[number(edge, "to", 0)] {
			edges = append(edges, subset(edge, "from", "to", "port", "output", "input"))
		}
	}
	result["nodes"] = items
	result["edges"] = edges
	if groups := list(p.graph["subgraphs"]); len(groups) > 0 {
		result["subgraphs"] = groups
	}
	if id == 0 && start+limit < len(nodes) {
		result["nextOffset"] = start + limit
	}
	if d := str(args, "draft"); d != "" {
		result["draft"] = d
	}
	return result, nil
}

func catalog(data, args object) object {
	start, limit := number(args, "offset", 0), number(args, "limit", 64)
	query := strings.ToLower(strings.TrimSpace(str(args, "query")))
	matches := 0
	items := []object{}
	for _, x := range list(data["operations"]) {
		op := props(x)
		if !strings.Contains(strings.ToLower(str(op, "kind")+" "+str(op, "title")), query) {
			continue
		}
		matches++
		if matches <= start || len(items) >= limit {
			continue
		}
		if !flagValue(args, "details") {
			op = subset(op, "kind", "title", "ports", "outputs", "masks", "enabled")
		} else {
			defaults := props(op["defaults"])
			values := object{}
			for _, field := range list(op["settings"]) {
				k, _ := field.(string)
				if defaults[k] != nil {
					values[k] = defaults[k]
				}
			}
			op["defaults"] = values
		}
		items = append(items, op)
	}
	result := subset(data, "templates", "plugins", "warnings")
	result["operations"] = items
	result["total"] = matches
	if matches > start+limit {
		result["nextOffset"] = start + limit
	}
	return result
}
