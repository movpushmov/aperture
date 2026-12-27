// Managed installations stay owned by the operating system. The portable ZIP
// updater must never try to replace files registered with MSI or dpkg.
package main

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
)

func packageType(root string) (string, error) {
	if platform == "macOS-arm64" {
		return "zip", nil
	}
	file := filepath.Join(root, "Resources", "Installation")
	entry, err := os.Lstat(file)
	if errors.Is(err, os.ErrNotExist) {
		return "zip", nil
	}
	if err == nil && entry.Mode().IsRegular() && entry.Size() <= 8 {
		body, err := os.ReadFile(file)
		kind := strings.TrimSpace(string(body))
		if err == nil && (kind == "msi" && platform == "Windows-x64" || kind == "deb" && platform == "Linux-x64") {
			return kind, nil
		}
	}
	return "", errors.New(localize("Неизвестный формат установки Aperture", "Unknown Aperture installation format"))
}

func handoffInstaller(pid int, a asset) error {
	home, err := os.UserHomeDir()
	if err != nil {
		return err
	}
	parent := filepath.Join(home, "Downloads")
	if err := os.MkdirAll(parent, 0755); err != nil {
		return err
	}
	dir, err := os.MkdirTemp(parent, "Aperture-")
	if err != nil {
		return err
	}
	keep := false
	defer func() {
		if !keep {
			os.RemoveAll(dir)
		}
	}()
	// The exact, versioned file name and digest have already been selected
	// from this repository and OS. download validates size and hash.
	name := filepath.Join(dir, a.Name)
	if err := download(a, name); err != nil {
		return err
	}
	question := localize("Установщик проверен. Сохраните проект, закройте Апертуру и нажмите OK. Откроется системный установщик.",
		"Installer verified. Save your project and close Aperture, then choose OK to open the system installer.")
	if !message(question+"\n\n"+name, true) {
		return nil
	}
	if err := waitForEditor(pid); err != nil {
		return err
	}
	keep = true // The OS installer can continue reading this file after we exit.
	if err := openInstaller(name); err != nil {
		return errors.New(localize("Откройте скачанный установщик вручную: ", "Open the downloaded installer manually: ") + name)
	}
	return nil
}
