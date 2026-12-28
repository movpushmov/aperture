package main

import (
	"archive/zip"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
)

type layout struct {
	root, main, marker string
	entries            []string
}

func packageLayout() layout {
	switch platform {
	case "macOS-arm64":
		return layout{"Aperture.app", "Contents/MacOS/Aperture", "Contents/Resources/Aperture.version", nil}
	case "Windows-x64":
		return layout{"Aperture", "Aperture.exe", "Resources/Aperture.version", []string{"Aperture.exe", "aperture-cli.exe", "aperture-update.exe", "teyra_ui_native.dll", "Resources", "README.txt", "LICENSE"}}
	case "Linux-x64":
		return layout{"Aperture", "Aperture", "Resources/Aperture.version", []string{"Aperture", "aperture-cli", "aperture-update", "libteyra_ui_native.so", "Resources", "LICENSE"}}
	}
	panic("unsupported platform")
}
func verify(root, expected string) error {
	l := packageLayout()
	marker, err := os.ReadFile(filepath.Join(root, l.marker))
	if err != nil || strings.TrimSpace(string(marker)) != expected {
		return errors.New(localize("Версия пакета не совпадает с релизом", "The package version does not match the release"))
	}
	required := append([]string{l.main}, l.entries...)
	if l.entries == nil {
		required = append(required, "Contents/Info.plist", "Contents/MacOS/aperture-update")
	}
	for _, item := range required {
		f, err := os.Lstat(filepath.Join(root, item))
		if err != nil || (item == "Resources" && !f.IsDir()) || (item != "Resources" && (!f.Mode().IsRegular() || f.Size() == 0)) {
			return errors.New(localize("Неполная сборка Aperture. Проверьте файл ", "Incomplete Aperture build. Check the file ") + item)
		}
	}
	return nil
}
func unpack(file, dir, expected string) (string, error) {
	reader, err := zip.OpenReader(file)
	if err != nil {
		return "", err
	}
	defer reader.Close()
	root := packageLayout().root
	if len(reader.File) > 30000 {
		return "", errors.New(localize("Слишком много файлов в архиве", "Too many files in the archive"))
	}
	remaining := int64(2 << 30)
	for _, f := range reader.File {
		name := strings.TrimSuffix(f.Name, "/")
		if strings.ContainsAny(name, "\\:\x00") || !filepath.IsLocal(name) || filepath.ToSlash(filepath.Clean(name)) != name ||
			(name != root && !strings.HasPrefix(name, root+"/")) || (!f.Mode().IsRegular() && !f.Mode().IsDir()) {
			return "", errors.New(localize("В архиве обнаружен недопустимый путь", "The archive contains an invalid path"))
		}
		dest := filepath.Join(dir, filepath.FromSlash(name))
		if f.Mode().IsDir() {
			if err := os.MkdirAll(dest, 0755); err != nil {
				return "", err
			}
			continue
		}
		if f.UncompressedSize64 > uint64(remaining) {
			return "", errors.New(localize("Архив слишком велик", "The archive is too large"))
		}
		if err := os.MkdirAll(filepath.Dir(dest), 0755); err != nil {
			return "", err
		}
		if err := extract(f, dest); err != nil {
			return "", err
		}
		remaining -= int64(f.UncompressedSize64)
	}
	path := filepath.Join(dir, root)
	return path, verify(path, expected)
}
func extract(f *zip.File, path string) error {
	in, err := f.Open()
	if err != nil {
		return err
	}
	defer in.Close()
	mode := os.FileMode(0644)
	if f.Mode()&0111 != 0 {
		mode = 0755
	}
	out, err := os.OpenFile(path, os.O_CREATE|os.O_EXCL|os.O_WRONLY, mode)
	if err != nil {
		return err
	}
	n, err := io.Copy(out, io.LimitReader(in, int64(f.UncompressedSize64)+1))
	closeErr := out.Close()
	if err != nil {
		return err
	}
	if uint64(n) != f.UncompressedSize64 {
		return io.ErrUnexpectedEOF
	}
	return closeErr
}

// Keep the old executable reachable under its normal name until the
// replacement is ready. FAT volumes may not support hard links.
func preserveProgram(source, dest string) error {
	if os.Link(source, dest) == nil {
		return nil
	}
	file, err := os.Open(source)
	if err != nil {
		return err
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		return err
	}
	out, err := os.OpenFile(dest, os.O_WRONLY|os.O_CREATE|os.O_EXCL, info.Mode().Perm())
	if err != nil {
		return err
	}
	n, err := io.Copy(out, file)
	if err == nil && n != info.Size() {
		err = io.ErrUnexpectedEOF
	}
	if err == nil {
		err = out.Sync()
	}
	closeErr := out.Close()
	if err == nil {
		err = closeErr
	}
	if err != nil {
		os.Remove(dest)
	}
	return err
}

// Keep a recoverable copy. On portable installations only the top-level
// entries owned by the application move. A user's other files stay in place.
func replace(root, staged, next string, launch func(string) error) (string, error) {
	// The archive was verified before the user was asked to exit. Recheck
	// both trees after that wait, before moving any installed component.
	if err := verify(staged, next); err != nil {
		return "", err
	}
	if err := verify(root, version); err != nil {
		return "", err
	}
	backup, err := os.MkdirTemp(filepath.Dir(root), "Aperture-previous-"+version+"-")
	if err != nil {
		return "", err
	}
	layout := packageLayout()
	var undo []func() error
	rename := func(from, to string) error {
		if err := os.Rename(from, to); err != nil {
			return err
		}
		undo = append(undo, func() error { return os.Rename(to, from) })
		return nil
	}
	rollback := func(reason error) (string, error) {
		// A locked resource must not block independent recovery steps.
		var problems []error
		for i := len(undo) - 1; i >= 0; i-- {
			if err := undo[i](); err != nil {
				problems = append(problems, err)
			}
		}
		if err := verify(root, version); err != nil {
			problems = append(problems, err)
		}
		if len(problems) != 0 {
			return backup, fmt.Errorf(localize("Проверьте резервную копию %s (%w)", "Check the backup at %s (%w)"), backup, errors.Join(append(problems, reason)...))
		}
		os.Remove(backup)
		return "", fmt.Errorf(localize("Исходная версия сохранена. %w", "The original version has been preserved. %w"), reason)
	}
	entries := layout.entries
	if entries == nil {
		if err := rename(root, filepath.Join(backup, filepath.Base(root))); err != nil {
			return rollback(err)
		}
		if err := rename(staged, root); err != nil {
			return rollback(err)
		}
	} else {
		for _, child := range entries {
			if child == layout.main {
				continue
			}
			installed := filepath.Join(root, child)
			if err := rename(installed, filepath.Join(backup, child)); err != nil {
				return rollback(err)
			}
			if err := rename(filepath.Join(staged, child), installed); err != nil {
				return rollback(err)
			}
		}
		installed := filepath.Join(root, layout.main)
		replacement := filepath.Join(staged, layout.main)
		previous := filepath.Join(backup, layout.main)
		if err := preserveProgram(installed, previous); err != nil {
			return rollback(err)
		}
		if err := os.Rename(replacement, installed); err != nil {
			os.Remove(previous)
			return rollback(err)
		}
		undo = append(undo, func() error {
			// Retain the staged copy when possible, but restoring the old
			// GUI always takes precedence over retaining the failed build.
			_ = preserveProgram(installed, replacement)
			return os.Rename(previous, installed)
		})
	}
	if err := verify(root, next); err != nil {
		return rollback(err)
	}
	if err := launch(root); err != nil {
		return rollback(err)
	}
	return backup, nil
}
