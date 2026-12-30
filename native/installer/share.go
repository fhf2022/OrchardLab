// SPDX-License-Identifier: GPL-3.0-or-later
// The local Files root follows iDroid's IosFileTree. Never export the mobile
// home or accept a subpath from a picker or a guest directory entry.
package main

import (
	"crypto/rand"
	"errors"
	"fmt"
	"io"
	"os"
	"regexp"
	"sort"
	"strings"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/blacktop/go-plist"
)

const (
	shareMeta            = ".com.apple.mobile_container_manager.metadata.plist"
	shareID              = "group.com.apple.FileProvider.LocalStorage"
	shareFolder          = "OrchardLab"
	shareStorage         = "File Provider Storage"
	shareLimit     int64 = 4 << 30
	shareTextLimit       = 16384
	shareListLimit       = 200
)

var shareUUID = regexp.MustCompile("^[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}$")
var errSharePath = errors.New("unexpected entry in Files")

func shareLeaf(name string) bool {
	return name != "" && len(name) <= 255 && !strings.HasPrefix(name, ".") &&
		utf8.ValidString(name) && !strings.ContainsAny(name, "/\\:") &&
		strings.IndexFunc(name, func(r rune) bool { return unicode.IsControl(r) || unicode.In(r, unicode.Cf, unicode.Zl, unicode.Zp) }) < 0
}

// Each new root narrows traversal. Recheck identity on the open handle in
// case another guest changed the entry between Lstat and OpenRoot/OpenFile.
func shareChild(dir *os.Root, name string) (*os.Root, error) {
	st, err := dir.Lstat(name)
	if err != nil {
		return nil, err
	}
	if !st.IsDir() {
		return nil, errSharePath
	}
	sub, err := dir.OpenRoot(name)
	if err != nil {
		return nil, err
	}
	if actual, err := sub.Stat("."); err != nil || !os.SameFile(actual, st) {
		sub.Close()
		return nil, errSharePath
	}
	return sub, nil
}

func shareOpen(dir *os.Root, name string) (*os.File, error) {
	st, err := dir.Lstat(name)
	if err != nil || !st.Mode().IsRegular() {
		return nil, errSharePath
	}
	f, err := dir.OpenFile(name, os.O_RDONLY|shareReadFlags, 0)
	if err != nil {
		return nil, err
	}
	if actual, err := f.Stat(); err != nil || !actual.Mode().IsRegular() || !os.SameFile(st, actual) || !shareSingleLink(f, actual) {
		f.Close()
		return nil, errSharePath
	}
	return f, nil
}

func shareDecode(group *os.Root, name string, max int64, out any) bool {
	f, err := shareOpen(group, name)
	if err != nil {
		return false
	}
	defer f.Close()
	data, err := io.ReadAll(io.LimitReader(f, max+1))
	if err != nil || len(data) == 0 || int64(len(data)) > max {
		return false
	}
	_, err = plist.Unmarshal(data, out)
	return err == nil
}

func shareGroupMatches(group *os.Root) bool {
	var meta map[string]any
	return shareDecode(group, shareMeta, 65536, &meta) && meta["MCMMetadataIdentifier"] == shareID
}

// Do not create an app group or pick between duplicate registrations. The
// container manager must already have registered the unique local provider.
func shareLocalGroup(volume string) (*os.Root, error) {
	parent, err := openSharePath(volume, "private", "var", "mobile", "Containers", "Shared", "AppGroup")
	if err != nil {
		return nil, err
	}
	defer parent.Close()
	entries, err := shareEntries(parent)
	if err != nil {
		return nil, err
	}
	var local *os.Root
	for _, entry := range entries {
		if !entry.IsDir() || !shareUUID.MatchString(entry.Name()) {
			continue
		}
		group, err := shareChild(parent, entry.Name())
		if err != nil {
			continue
		}
		if !shareGroupMatches(group) {
			group.Close()
			continue
		}
		if local != nil {
			local.Close()
			group.Close()
			return nil, errSharePath
		}
		local = group
	}
	if local == nil {
		return nil, os.ErrNotExist
	}
	return local, nil
}

func shareEntries(dir *os.Root) ([]os.DirEntry, error) {
	f, err := dir.Open(".")
	if err != nil {
		return nil, err
	}
	defer f.Close()
	entries, err := f.ReadDir(4097)
	if err != nil && !errors.Is(err, io.EOF) {
		return nil, err
	}
	if len(entries) > 4096 {
		return nil, errSharePath
	}
	return entries, nil
}

func shareList(dir *os.Root) string {
	entries, err := shareEntries(dir)
	if err != nil {
		return "read"
	}
	names := []string{}
	for _, e := range entries {
		if e.IsDir() || !shareLeaf(e.Name()) {
			continue
		}
		f, err := shareOpen(dir, e.Name())
		if err != nil {
			continue
		}
		f.Close()
		names = append(names, e.Name())
		if len(names) > shareListLimit {
			return "many"
		}
	}
	sort.Strings(names)
	if len(names) == 0 {
		return "ok"
	}
	return "ok\n" + strings.Join(names, "\n")
}

func shareCopy(dst *os.File, src io.Reader, size int64) bool {
	n, err := io.CopyBuffer(dst, io.LimitReader(src, size+1), make([]byte, 128<<10))
	return err == nil && n == size && dst.Sync() == nil
}

func shareImport(dir *os.Root, name string, src io.Reader, size int64, free int64) string {
	if !shareLeaf(name) {
		return "name"
	}
	if size < 0 || size > shareLimit || size > free {
		return "space"
	}
	if _, err := dir.Lstat(name); err == nil {
		return "exists"
	} else if !os.IsNotExist(err) {
		return "write"
	}
	var token [16]byte
	rand.Read(token[:])
	tmp := fmt.Sprintf(".orchard-%x.part", token[:])
	f, err := dir.OpenFile(tmp, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0644)
	if err != nil {
		return "write"
	}
	defer dir.Remove(tmp)
	complete := shareCopy(f, src, size)
	st, err := f.Stat()
	closed := f.Close()
	if !complete || err != nil || closed != nil {
		return "write"
	}
	// Publish only whole files, with no possibility of replacing a user's file.
	if now, err := dir.Lstat(tmp); err != nil || !os.SameFile(st, now) {
		return "write"
	}
	if err := sharePublish(dir, tmp, name); err != nil {
		if os.IsExist(err) {
			return "exists"
		}
		return "write"
	}
	return "ok\n" + name
}

func shareExport(dir *os.Root, name string, dst *os.File, preview bool) string {
	if !shareLeaf(name) {
		return "name"
	}
	f, err := shareOpen(dir, name)
	if err != nil {
		return "read"
	}
	defer f.Close()
	st, err := f.Stat()
	if err != nil {
		return "read"
	}
	if preview {
		if !strings.HasSuffix(strings.ToLower(name), ".txt") || st.Size() > shareTextLimit {
			return "text"
		}
		data, err := io.ReadAll(io.LimitReader(f, shareTextLimit+1))
		if err != nil || len(data) > shareTextLimit || !utf8.Valid(data) || strings.ContainsRune(string(data), 0) {
			return "text"
		}
		return "ok\n" + string(data)
	}
	if st.Size() > shareLimit {
		return "space"
	}
	if dst == nil {
		return "write"
	}
	out, err := dst.Stat()
	if err != nil || !out.Mode().IsRegular() || out.Size() != 0 || os.SameFile(out, st) {
		return "exists"
	}
	if _, err := dst.Seek(0, io.SeekStart); err != nil {
		return "write"
	}
	if !shareCopy(dst, f, st.Size()) {
		_ = dst.Truncate(0)
		return "write"
	}
	return "ok"
}

func shareTransfer(volume string, action int, file *os.File, arg string, free int64) string {
	if action < 0 || action > 5 || (action == 5 && (file != nil || arg != "")) {
		return "input"
	}
	group, err := shareLocalGroup(volume)
	if os.IsNotExist(err) {
		return "setup"
	}
	if err != nil {
		return "folder"
	}
	defer group.Close()
	// Only the explicit Prepare action may initialize the registered
	// provider's storage. Listing or copying never implicitly creates it.
	if action == 5 {
		if !shareGroupMatches(group) {
			return "folder"
		}
		if err := group.Mkdir(shareStorage, 0755); err != nil && !os.IsExist(err) {
			return "folder"
		}
	}
	storage, err := shareChild(group, shareStorage)
	if os.IsNotExist(err) {
		return "unprepared"
	}
	if err != nil {
		return "folder"
	}
	defer storage.Close()
	return shareInFolder(storage, action, file, arg, free)
}

func shareInFolder(storage *os.Root, action int, file *os.File, arg string, free int64) string {
	if action == 1 || action == 4 || action == 5 {
		if err := storage.Mkdir(shareFolder, 0755); err != nil && !os.IsExist(err) {
			return "folder"
		}
	}
	dir, err := shareChild(storage, shareFolder)
	if os.IsNotExist(err) && action == 0 {
		return "ok"
	}
	if err != nil {
		return "folder"
	}
	defer dir.Close()
	switch action {
	case 0:
		return shareList(dir)
	case 1:
		if file == nil {
			return "read"
		}
		st, err := file.Stat()
		if err != nil || !st.Mode().IsRegular() {
			return "read"
		}
		return shareImport(dir, arg, io.NewSectionReader(file, 0, st.Size()), st.Size(), free)
	case 2, 3:
		return shareExport(dir, arg, file, action == 3)
	case 4:
		if arg == "" || len(arg) > shareTextLimit || !utf8.ValidString(arg) || strings.ContainsRune(arg, 0) {
			return "text"
		}
		name := time.Now().UTC().Format("Orchard-20060102-150405.txt")
		return shareImport(dir, name, strings.NewReader(arg), int64(len(arg)), free)
	case 5:
		return "ok"
	}
	return "input"
}
