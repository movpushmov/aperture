package main

import (
	"errors"
	"fmt"
	"path/filepath"
	"regexp"
	"slices"
	"sort"
	"strconv"
	"strings"
)

var localName = regexp.MustCompile(`^[a-zA-Z][a-zA-Z0-9_]{0,39}$`)
var refPattern = regexp.MustCompile(`^([1-9][0-9]{0,6}|[a-zA-Z][a-zA-Z0-9_]{0,39}(\.(op|result|star_mask|background))?)$`)

var editFields = map[string]string{
	"source": "path frame name alias", "replace_source": "id path frame name",
	"add": "kind alias from port inputs name settings arguments expression dx dy",
	"set": "id name settings arguments expression", "select": "id", "rename": "id name",
	"connect": "id from port reassign", "disconnect": "id port",
	"group": "id ids name", "collapse": "group", "expand": "group", "ungroup": "group",
	"rename_group": "group name", "rename_graph": "name", "move": "id ids dx dy",
	"duplicate": "id ids alias dx dy", "remove": "id ids", "arrange": "",
	"template": "path name from alias",
}

func orderedPorts(inputs object) []string {
	names := make([]string, 0, len(inputs))
	for k := range inputs {
		names = append(names, k)
	}
	slices.Sort(names)
	rank := func(k string) int {
		if k == "image" {
			return 0
		}
		if strings.HasPrefix(k, "F") {
			if i, err := strconv.Atoi(k[1:]); err == nil && i > 0 && i <= 512 {
				return i
			}
		}
		if k == "mask" {
			return 514
		}
		return 513
	}
	sort.SliceStable(names, func(i, j int) bool { return rank(names[i]) < rank(names[j]) })
	return names
}

func checkFields(o object, key, allowed string) error {
	keep := strings.Fields(allowed)
	for k := range o {
		if k != key && !slices.Contains(keep, k) {
			return fmt.Errorf("field %.80s is not used by %.80s", k, str(o, key))
		}
	}
	return nil
}

func prepareSteps(steps []any) ([]object, error) {
	if len(steps) == 0 {
		return nil, errors.New("an edit needs at least one step")
	}
	result := make([]object, 0, len(steps))
	for i, x := range steps {
		step, err := prepareStep(props(x))
		if err != nil {
			return nil, fmt.Errorf("step %d: %w", i+1, err)
		}
		result = append(result, step)
	}
	return result, nil
}

func prepareStep(input object) (object, error) {
	op := str(input, "op")
	allowed, ok := editFields[op]
	if !ok {
		return nil, errors.New("unknown edit")
	}
	if err := checkFields(input, "op", allowed); err != nil {
		return nil, err
	}
	if _, ok := input["alias"]; ok && !localName.MatchString(str(input, "alias")) {
		return nil, errors.New("alias must start with a letter and contain up to 40 letters, digits or underscores")
	}
	if _, ok := input["path"]; ok && !filepath.IsAbs(str(input, "path")) {
		return nil, errors.New("use an absolute path")
	}
	if op == "add" {
		if (str(input, "kind") == "expression") != (input["expression"] != nil) {
			return nil, errors.New("kind expression requires an inline expression")
		}
		if str(input, "kind") == "" {
			return nil, errors.New("add requires kind")
		}
		if input["port"] != nil && input["from"] == nil {
			return nil, errors.New("port requires from")
		}
	}
	if op == "set" && len(props(input["settings"])) == 0 && input["arguments"] == nil && input["name"] == nil && input["expression"] == nil {
		return nil, errors.New("set requires settings or arguments")
	}
	if op == "template" && (input["from"] == nil || (input["name"] == nil) == (input["path"] == nil)) {
		return nil, errors.New("template requires from and either name or path")
	}
	if (strings.HasPrefix(op, "rename") || input["name"] != nil) && strings.TrimSpace(str(input, "name")) == "" {
		return nil, errors.New("name is required")
	}
	if op == "move" && input["dx"] == nil && input["dy"] == nil {
		return nil, errors.New("move requires dx or dy")
	}
	if op == "connect" && input["from"] == nil {
		return nil, errors.New("connect requires from")
	}
	out := object{"op": op}
	refs := []string{}
	for k, v := range input {
		switch k {
		case "from", "id":
			ref := fmt.Sprint(v)
			refs = append(refs, ref)
			if k == "from" {
				k = "source"
			}
			out[k] = ref
		case "ids":
			ids := []string{}
			for _, id := range list(v) {
				ids = append(ids, fmt.Sprint(id))
			}
			refs = append(refs, ids...)
			out[k] = ids
		case "inputs":
			inputs := props(v)
			if len(inputs) > 512 {
				return nil, errors.New("too many inputs")
			}
			links := []object{}
			for _, port := range orderedPorts(inputs) {
				if port == "" || len(port) > 64 {
					return nil, errors.New("invalid port")
				}
				ref := fmt.Sprint(inputs[port])
				refs = append(refs, ref)
				links = append(links, object{"port": port, "source": ref})
			}
			out["links"] = links
		default:
			out[k] = v
		}
	}
	for _, ref := range refs {
		if !refPattern.MatchString(ref) {
			return nil, fmt.Errorf("bad node reference %.80s", ref)
		}
	}
	return out, nil
}

// Create and populate a tab in a single worker transaction. The editor
// never sees a half-imported project when a source cannot be opened.
func sourceSteps(args object) ([]object, error) {
	sources := list(args["sources"])
	channels := str(args, "combine")
	if channels != "" && len(sources) != len(channels) {
		return nil, fmt.Errorf("%s needs %d mono files in %s order", channels, len(channels), strings.ToUpper(channels))
	}
	if len(sources) == 0 {
		return nil, nil
	}
	steps := make([]any, 0, len(sources)+2)
	ports := object{}
	for i, path := range sources {
		step := object{"op": "source", "path": path}
		if channels != "" {
			port := channels[i : i+1]
			step["alias"] = port
			ports[port] = port
		}
		steps = append(steps, step)
	}
	if channels != "" {
		steps = append(steps, object{"op": "add", "kind": channels + "-combine", "inputs": ports})
	}
	if len(steps) > 1 {
		steps = append(steps, object{"op": "arrange"})
	}
	return prepareSteps(steps)
}
