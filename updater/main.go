package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"time"
)

func run(pid int) error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	root := filepath.Dir(exe)
	if platform == "macOS-arm64" {
		root = filepath.Dir(filepath.Dir(root))
	}
	if err := verify(root, version); err != nil {
		return err
	}
	kind, err := packageType(root)
	if err != nil {
		return err
	}
	next, asset, err := latest(updateExtension(kind))
	if err != nil {
		return err
	}
	if next == "" {
		message(localize("Установлена последняя версия Апертура ", "You are running the latest version of Aperture, ")+version+".", false)
		return nil
	}
	question := fmt.Sprintf(localize("Доступна Апертура %s. Установлена версия %s. Скачать обновление с GitHub (%d МБ)?", "Aperture %s is available. You have %s. Download the update from GitHub (%d MB)?"), next, version, (asset.Size+1048575)/1048576)
	if !message(question, true) {
		return nil
	}
	if kind != "zip" {
		return handoffInstaller(pid, asset)
	}
	work, err := os.MkdirTemp(filepath.Dir(root), ".aperture-update-")
	if err != nil {
		return errors.New(localize("Для обновления переместите приложение в папку, доступную для записи.", "Move the application to a writable folder to update it."))
	}
	clean := true
	defer func() {
		if clean {
			os.RemoveAll(work)
		}
	}()
	archive := filepath.Join(work, "update.zip")
	if err := download(asset, archive); err != nil {
		return err
	}
	path, err := unpack(archive, work, next)
	if err != nil {
		return err
	}
	if err := checkPackage(path); err != nil {
		return err
	}
	if !message(localize("Архив проверен. Сохраните проект и закройте все окна Апертуры. Нажмите ОК, чтобы установить ", "Archive verified. Save your work and close all Aperture windows. Click OK to install version ")+next+localize(" и заново открыть приложение. Предыдущая версия останется рядом.", " and reopen the app. The previous version will remain next to it."), true) {
		return nil
	}
	if err := waitForEditor(pid); err != nil {
		return err
	}
	backup, err := replace(root, path, next, launch)
	if err != nil && backup != "" {
		clean = false
	}
	return err
}

func waitForEditor(pid int) error {
	deadline := time.Now().Add(15 * time.Minute)
	for alive(pid) {
		if time.Now().After(deadline) {
			return errors.New(localize("Апертура ещё открыта. Обновление отменено.", "Aperture is still open. Update canceled."))
		}
		time.Sleep(400 * time.Millisecond)
	}
	return nil
}

// The editor passes its resolved display language, including a manual override.
var english bool

func localize(ru, en string) string {
	if english {
		return en
	}
	return ru
}

func updateTitle() string {
	return localize("Апертура · Обновление", "Aperture · Update")
}

func main() {
	if len(os.Args) != 2 && len(os.Args) != 3 {
		return
	}
	if os.Args[1] == "--version" {
		fmt.Println(version, platform, repository)
		return
	}
	if len(os.Args) == 3 {
		if os.Args[2] != "en" && os.Args[2] != "ru" {
			return
		}
		english = os.Args[2] == "en"
	}
	pid, err := strconv.Atoi(os.Args[1])
	if err != nil || pid < 2 {
		return
	}
	if err := run(pid); err != nil {
		message(localize("Обновление не выполнено. ", "Update failed. ")+err.Error(), false)
		os.Exit(1)
	}
}
