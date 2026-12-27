//go:build darwin || linux

package main

import (
	"errors"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"syscall"
)

func alive(pid int) bool { return syscall.Kill(pid, 0) != syscall.ESRCH }
func message(text string, ask bool) bool {
	if runtime.GOOS == "darwin" {
		fragment := `buttons {"OK"} default button "OK"`
		if ask {
			cancel := localize("Отмена", "Cancel")
			fragment = `buttons {"` + cancel + `","OK"} default button "OK" cancel button "` + cancel + `"`
		}
		script := "on run argv\nactivate\ndisplay dialog (item 1 of argv) with title \"" + updateTitle() + "\" " + fragment + "\nend run"
		return exec.Command("/usr/bin/osascript", "-e", script, "--", text).Run() == nil
	}
	mode := "--info"
	if ask {
		mode = "--question"
	}
	return exec.Command("/usr/bin/zenity", mode, "--no-markup", "--title="+updateTitle(), "--text="+text).Run() == nil
}
func launch(root string) error {
	if runtime.GOOS == "darwin" {
		return exec.Command("/usr/bin/open", root).Run()
	}
	return exec.Command(filepath.Join(root, "Aperture")).Start()
}
func openInstaller(path string) error {
	return exec.Command("/usr/bin/xdg-open", path).Start()
}

func checkPackage(path string) error {
	if runtime.GOOS != "darwin" {
		return nil
	}
	if !strings.HasSuffix(path, ".app") || exec.Command("/usr/bin/codesign", "--verify", "--deep", "--strict", path).Run() != nil {
		return errors.New(localize("Нарушена подпись приложения", "Application signature verification failed"))
	}
	return nil
}
