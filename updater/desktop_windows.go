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

func openInstaller(path string) error {
	engine := filepath.Join(os.Getenv("SystemRoot"), "System32", "msiexec.exe")
	if !filepath.IsAbs(engine) {
		return os.ErrNotExist
	}
	return exec.Command(engine, "/i", path).Start()
}
