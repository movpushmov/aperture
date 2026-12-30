package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
)

func (s *session) help(ctx context.Context, command string) (object, error) {
	usage, err := s.run(ctx, "--help")
	if err != nil {
		return nil, err
	}
	if command == "" || command == "plugin" {
		plugins, err := s.run(ctx, "plugin", "--help")
		if err != nil {
			return nil, err
		}
		usage += "\n" + plugins + "\n  aperture-cli plugin git REPOSITORY [COMMIT]"
	}
	usage = strings.ReplaceAll(usage, "yasip-cli ", "aperture-cli ")
	if command != "" {
		selected := []string{}
		include := false
		for _, line := range strings.Split(usage, "\n") {
			words := strings.Fields(line)
			if len(words) >= 2 && words[0] == "aperture-cli" {
				include = slices.Contains(strings.Split(words[1], "|"), command)
			}
			if strings.TrimSpace(line) == "Stack options:" {
				include = slices.Contains(strings.Fields("stack drizzle align-stack preprocess"), command)
			}
			if include || strings.Contains(line, "View options:") {
				selected = append(selected, line)
			}
		}
		usage = strings.Join(selected, "\n")
	}
	return resultData(object{"usage": usage, "commands": strings.Fields(cliCommands), "allowInstall": s.allowInstall}), nil
}

func (s *session) command(ctx context.Context, params object) (object, error) {
	command := str(params, "command")
	if !slices.Contains(strings.Fields(cliCommands), command) {
		return nil, errors.New("unknown public command")
	}
	argv := []string{command}
	for _, v := range list(params["args"]) {
		arg, ok := v.(string)
		if !ok {
			return nil, errors.New("expected a literal string argument")
		}
		argv = append(argv, arg)
	}
	if len(argv) > 1 && !s.allowInstall && slices.Contains([]string{"plugin", "node", "pack"}, command) &&
		slices.Contains([]string{"git", "install", "enable", "disable", "remove"}, argv[1]) {
		return nil, fmt.Errorf("%s %s changes installed code. This requires explicit permission and starting aperture-mcp with --allow-install", command, argv[1])
	}
	if _, ok := params["inputText"]; ok {
		suffix := ".json"
		at := len(argv) - 1
		switch {
		case command == "node" && len(argv) >= 6 && argv[1] == "compile":
			at = 2
			suffix = ".te"
			if !filepath.IsAbs(argv[5]) {
				return nil, errors.New("choose an absolute .anode output path")
			}
		case command == "recipe" && len(argv) >= 4:
		case command == "batch" && len(argv) == 4 && argv[1] == "plan":
		default:
			return nil, errors.New("inputText is available for node compile, batch plan and recipe only")
		}
		if argv[at] != "@input" {
			return nil, errors.New("put @input at the input file position")
		}
		tmp, err := os.MkdirTemp(s.root, "input-")
		if err != nil {
			return nil, err
		}
		defer os.RemoveAll(tmp)
		argv[at] = filepath.Join(tmp, "input"+suffix)
		if err = os.WriteFile(argv[at], []byte(str(params, "inputText")), 0600); err != nil {
			return nil, err
		}
	}
	out, err := s.run(ctx, argv...)
	if err != nil {
		return nil, err
	}
	return resultData(object{"command": command, "output": out}), nil
}
