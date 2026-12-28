package main

import (
	"os"
	"os/exec"
	"path/filepath"
	"syscall"
	"unsafe"
)

func alive(pid int) bool {
	handle, err := syscall.OpenProcess(syscall.SYNCHRONIZE, false, uint32(pid))
	if err != nil {
		return err != syscall.Errno(87)
	}
	defer syscall.CloseHandle(handle)
	state, err := syscall.WaitForSingleObject(handle, 0)
	return err != nil || state != syscall.WAIT_OBJECT_0
}
func message(text string, ask bool) bool {
	title, _ := syscall.UTF16PtrFromString(updateTitle())
	body, err := syscall.UTF16PtrFromString(text)
	if err != nil {
		return false
	}
	flags := uintptr(0x10040)
	if ask {
		flags |= 1
	}
	result, _, _ := syscall.NewLazyDLL("user32.dll").NewProc("MessageBoxW").Call(0, uintptr(unsafe.Pointer(body)), uintptr(unsafe.Pointer(title)), flags)
	return result == 1
}
func launch(root string) error {
	return exec.Command(filepath.Join(root, "Aperture.exe")).Start()
}
func checkPackage(path string) error { return nil }

// Let the shell show the normal Windows elevation prompt. Do not wait
// for setup here: this updater must exit before MSI replaces it.
func openInstaller(path string) error {
	if !filepath.IsAbs(path) || filepath.Ext(path) != ".exe" {
		return os.ErrInvalid
	}
	name, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	result, _, _ := syscall.NewLazyDLL("shell32.dll").NewProc("ShellExecuteW").Call(
		0, 0, uintptr(unsafe.Pointer(name)), 0, 0, 1)
	if result <= 32 {
		return os.ErrInvalid
	}
	return nil
}
