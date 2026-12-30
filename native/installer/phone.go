// SPDX-License-Identifier: GPL-3.0-or-later

// Linked into a one-shot child process, never the ArkTS host. The installer
// and the embedded kernel have separate address spaces and TLS runtimes.
package main

import "C"

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"runtime/debug"
	"strings"
	"syscall"
	"unsafe"

	"github.com/blacktop/go-plist"
)

const orchardKernel = "@orchard/embedded"
const orchardDir = "/data/storage/el2/base/haps/entry/files/orchard-runtime/24B156"

var errOrchardFormat = errors.New("awaiting guest newfs_apfs")

func orchardStage(root string) error {
	if err := syncRoot(root); err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(filepath.Dir(root), ".extracted"), []byte("24B156\n"), 0600)
}

func orchardCheck(root string) error {
	for _, name := range []string{"/sbin/launchd", "/sbin/newfs_apfs", "/sbin/fsck", "/sbin/mount", "/usr/lib/dyld",
		"/System/Cryptexes/OS/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e"} {
		if !programExists(root, name) {
			return fmt.Errorf("volume entry missing %s", name)
		}
	}
	// The default iPhone has no identity override (see writeIdentity).
	// Read the preserved tree and the actual OS metadata instead.
	dir := filepath.Join(root, registryDir)
	if _, err := os.Lstat(filepath.Join(dir, identityFile)); !os.IsNotExist(err) {
		return errors.New("unexpected identity override")
	}
	dt, _, err := readDeviceTree(filepath.Join(dir, registryTree))
	if err != nil {
		return err
	}
	m, ok := dt.prop("model")
	if !ok || cstr(m) != phoneModel {
		return errors.New("unexpected firmware device")
	}
	b, err := os.ReadFile(filepath.Join(root, "System/Library/CoreServices/SystemVersion.plist"))
	if err != nil {
		return err
	}
	var version struct {
		ProductVersion      string
		ProductBuildVersion string
	}
	if _, err = plist.Unmarshal(b, &version); err != nil {
		return err
	}
	if version.ProductVersion != "27.2.1" || version.ProductBuildVersion != "24B156" {
		return errors.New("unexpected identity version")
	}
	return nil
}

// fwprep data seeds SetupDone again at boot. A guest migrator can
// reset that one bit even after all setup steps on our virtual device.
// Preserve the other preferences, ownership metadata and existing disk.
func orchardBootPreferences(root string) error {
	path := filepath.Join(root, "private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist")
	st, err := os.Lstat(path)
	if err != nil {
		return err
	}
	if !st.Mode().IsRegular() || st.Size() > 1<<20 {
		return errors.New("invalid virtual phone preferences")
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	var prefs map[string]any
	if _, err = plist.Unmarshal(data, &prefs); err != nil {
		return err
	}
	if !orchardNeedsSetupRefresh(prefs) {
		return nil
	}
	fmt.Println("step refresh-setup")
	return mergePlist(path, map[string]any{"SetupDone": true})
}

func orchardInputs(dir string, probe bool) error {
	for _, m := range firmwares[phoneDevice].members() {
		name := filepath.Base(m.name)
		if probe && name == systemImage {
			continue
		}
		path := filepath.Join(dir, name)
		file, err := os.Lstat(path)
		if os.IsNotExist(err) {
			tmp := path + ".partial"
			file, err = os.Lstat(tmp)
			if err == nil && file.Mode().IsRegular() && uint64(file.Size()) == m.size {
				if err = os.Rename(tmp, path); err != nil {
					return err
				}
			}
		}
		if err != nil {
			return err
		}
		if !file.Mode().IsRegular() || uint64(file.Size()) != m.size {
			return fmt.Errorf("incomplete volume %s", name)
		}
	}
	dt, _, err := readDeviceTree(filepath.Join(dir, deviceTree))
	if err != nil {
		return err
	}
	model, ok := dt.prop("model")
	if !ok || cstr(model) != phoneDevice {
		return errors.New("unexpected firmware device")
	}
	fmt.Println("step device-tree-ok")
	return nil
}

func orchardInstall(probe bool) error {
	dest := filepath.Join(orchardDir, "system")
	stage := filepath.Join(orchardDir, ".staging")
	root := filepath.Join(stage, "root")
	firmware := filepath.Join(orchardDir, "firmware")
	if _, err := os.Lstat(dest); err == nil {
		fmt.Println("step installed")
		return orchardCheck(filepath.Join(dest, "root"))
	} else if !os.IsNotExist(err) {
		return err
	}
	if err := os.MkdirAll(stage, 0700); err != nil {
		return err
	}
	if info, err := os.Lstat(stage); err != nil || !info.IsDir() {
		return syscall.ENOTDIR
	}
	if _, err := os.Lstat(filepath.Join(stage, ".extracted")); os.IsNotExist(err) {
		fmt.Println("step inputs")
		if err := orchardInputs(firmware, probe); err != nil {
			return err
		}
		if probe {
			fmt.Println("step cryptex-open")
			image, err := openImage(filepath.Join(firmware, cryptexImage))
			if err != nil {
				return err
			}
			defer image.Close()
			// Test the original fwprep volume reader without extracting a second tree.
			header := make([]byte, 4096)
			if _, err := image.source.ReadAt(header, 0); err != nil {
				return err
			}
			fmt.Println("step cryptex-reader-ok")
			return nil
		}
		if err := install([]string{"-device", phoneDevice, "-native-ios-cache", "-keep", "-firmware", firmware,
			"-root", root, "-ikernel", orchardKernel}); err != nil {
			return err
		}
	} else if err != nil {
		return err
	}
	fmt.Println("step volume-check")
	if err := orchardCheck(root); err != nil {
		return err
	}
	if probe {
		return nil
	}
	fmt.Println("step guest-assets")
	if err := orchardGuests(root); err != nil {
		return err
	}
	fmt.Println("step data")
	if err := prepareData(root, orchardKernel, false, "no"); err != nil {
		return err
	}
	if err := checkDiskHeader(filepath.Join(stage, "disks", "disk0s1")); err != nil {
		return err
	}
	if err := markSystemAndData(root); err != nil {
		return err
	}
	if err := os.Rename(stage, dest); err != nil {
		return err
	}
	fmt.Println("step installed")
	return nil
}

// Only report stable categories or paths in the guest volume. Network
// diagnostics, URLs and firmware metadata must stay out of debug reports.
func orchardFailure(err error) {
	var errno syscall.Errno
	var path *os.PathError
	var code int
	if errors.As(err, &errno) {
		code = int(errno)
	}
	if errors.As(err, &path) && strings.HasPrefix(path.Path, orchardDir+"/") && !strings.HasSuffix(path.Path, ".key") {
		fmt.Printf("failure op=%s path=%q errno=%d\n", path.Op, strings.TrimPrefix(path.Path, orchardDir), code)
		return
	}
	for _, kind := range []string{"unexpected firmware device", "unexpected identity", "volume entry missing",
		"incomplete volume", "lookup", "no such host", "certificate", "context deadline", "timeout", "connection refused",
		"network is unreachable", "status code", "system volume", "registry", "shared cache", "cryptex", "APFS", "data volume"} {
		if strings.Contains(err.Error(), kind) {
			if strings.HasPrefix(err.Error(), "volume entry missing ") {
				fmt.Println("failure", err)
				return
			}
			fmt.Printf("failure kind=%s errno=%d\n", kind, code)
			return
		}
	}
	fmt.Printf("failure type=%T errno=%d\n", err, code)
}

// The disposable worker receives a duplicated picker fd and two bounded
// buffers. Never send guest names, user text or picker URIs to diagnostic logs.
//
//export OrchardShare
func OrchardShare(action, input C.int, argument, reply *C.char, capacity C.int) C.int {
	if argument == nil || reply == nil || capacity != 65536 || action < 0 || action > 6 {
		return 1
	}
	runtime.GOMAXPROCS(2)
	debug.SetMemoryLimit(64 << 20)
	syscall.Umask(0022)
	dir := filepath.Join(orchardDir, "system/root")
	var f *os.File
	if input >= 0 {
		f = os.NewFile(uintptr(input), "document")
		if f == nil {
			return 1
		}
		defer f.Close()
	}
	var free int64
	if action == 1 || action == 4 {
		var st syscall.Statfs_t
		if err := syscall.Statfs(dir, &st); err != nil {
			return 1
		}
		free = int64(st.Bavail)*int64(st.Bsize) - (256 << 20)
	}
	result := shareRequest(dir, int(action), f, C.GoString(argument), free)
	if len(result) >= int(capacity) || len(result) == 0 {
		return 1
	}
	dst := unsafe.Slice((*byte)(unsafe.Pointer(reply)), int(capacity))
	copy(dst, result)
	dst[len(result)] = 0
	return 0
}

//export OrchardPrepare
func OrchardPrepare(mode, input C.int, zone *C.char) C.int {
	if workers > 4 {
		workers = 4
	}
	runtime.GOMAXPROCS(4)
	installLinks()
	debug.SetMemoryLimit(768 << 20)
	syscall.Umask(0022)
	fmt.Println("step go-runtime")
	if mode == 4 {
		if !orchardHelpers {
			return 64
		}
		f := os.NewFile(uintptr(input), "selected.ipa")
		if f == nil {
			return 65
		}
		defer f.Close()
		dir := filepath.Join(orchardDir, "system/root")
		var stat syscall.Statfs_t
		if err := syscall.Statfs(dir, &stat); err != nil {
			return 66
		}
		free := uint64(stat.Bavail) * uint64(stat.Bsize)
		const reserve = 256 << 20
		if free < reserve {
			return 67
		}
		id, err := ipaStage(dir, f, free-reserve)
		switch {
		case err == nil:
			fmt.Println("ipa-job", id)
			return 0
		case errors.Is(err, errIPAFormat):
			return 68
		case errors.Is(err, errIPAPath):
			return 69
		case errors.Is(err, errIPASize), errors.Is(err, syscall.ENOSPC):
			return 67
		default:
			var e syscall.Errno
			errors.As(err, &e)
			fmt.Printf("ipa-error type=%T errno=%d\n", err, e)
			return 70
		}
	}
	if mode == 2 || mode == 3 || mode == 5 {
		orchardVideo = mode == 5
		if mode == 5 {
			if err := orchardGraphics(filepath.Join(orchardDir, "system/root")); err != nil {
				orchardFailure(err)
				return 1
			}
		}
		if err := orchardServices(mode != 2, C.GoString(zone)); err != nil {
			orchardFailure(err)
			return 1
		}
		return 0
	}
	if err := orchardInstall(mode != 0); err != nil {
		if errors.Is(err, errOrchardFormat) {
			fmt.Println("step newfs")
			return 42
		}
		orchardFailure(err)
		return 1
	}
	return 0
}
