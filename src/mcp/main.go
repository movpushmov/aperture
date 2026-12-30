package main

import (
	"context"
	"crypto/rand"
	"encoding/hex"
	"errors"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"runtime"
	"syscall"
)

type config struct {
	headless, allowInstall bool
	project                string
}

func main() {
	var cfg config
	var live, printVersion bool
	flag.BoolVar(&live, "live", false, "control an open editor that enabled Settings → MCP (default)")
	flag.BoolVar(&cfg.headless, "headless", false, "start a private in-memory session, without an open editor")
	flag.StringVar(&cfg.project, "project", "", "open an absolute project path in a private headless session")
	flag.BoolVar(&cfg.allowInstall, "allow-install", false, "also allow changing the extension registry and Git installs")
	flag.BoolVar(&printVersion, "version", false, "print the Aperture version and exit")
	flag.Parse()
	if printVersion {
		fmt.Println(version)
		return
	}
	if cfg.project != "" {
		cfg.headless = true
	}
	if flag.NArg() != 0 || live && cfg.headless || cfg.project != "" && !filepath.IsAbs(cfg.project) {
		flag.Usage()
		os.Exit(2)
	}
	if err := serve(cfg); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func serve(cfg config) error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	exe, err = filepath.EvalSymlinks(exe)
	if err != nil {
		return err
	}
	// Existing portable updaters atomically replace Resources and a
	// fixed set of executables. Bundle the new server under Resources so
	// that an upgrade from an older release installs it, too.
	bin := filepath.Dir(exe)
	if filepath.Base(bin) == "Resources" {
		bin = filepath.Dir(bin)
	}
	cli := filepath.Join(bin, "aperture-cli")
	if runtime.GOOS == "windows" {
		cli += ".exe"
	}
	if stat, err := os.Stat(cli); err != nil || !stat.Mode().IsRegular() {
		return errors.New("aperture-cli is missing from this installation. Reinstall the complete Aperture package.")
	}
	temp, err := os.MkdirTemp("", "aperture-mcp-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(temp)
	root, err := filepath.Abs(temp)
	if err != nil {
		return err
	}
	root, err = filepath.EvalSymlinks(root)
	if err != nil {
		return err
	}
	if err = os.Mkdir(filepath.Join(root, "cache"), 0700); err != nil {
		return err
	}
	s := &session{config: cfg, engine: engine{cli, root}}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	// A CLI may close the pipe at any time, even during integration.
	go func() { <-ctx.Done(); os.Stdin.Close() }()
	runProtocol(ctx, os.Stdin, os.Stdout, s.execute)
	return nil
}

func token() (string, error) {
	var id [16]byte
	if _, err := rand.Read(id[:]); err != nil {
		return "", err
	}
	return hex.EncodeToString(id[:]), nil
}
