// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/blacktop/go-plist"
)

func makeStorage(t *testing.T) (string, string) {
	t.Helper()
	root := t.TempDir()
	group := filepath.Join(root, "private", "var", "mobile", "Containers", "Shared", "AppGroup", "04E1AD5F-FA5B-425E-B8A5-DAFA42DFB686")
	storage := filepath.Join(group, shareStorage)
	if err := os.MkdirAll(storage, 0755); err != nil {
		t.Fatal(err)
	}
	meta, err := plist.Marshal(map[string]any{"MCMMetadataIdentifier": shareID}, plist.BinaryFormat)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(group, shareMeta), meta, 0644); err != nil {
		t.Fatal(err)
	}
	return root, storage
}

func TestSharePrepare(t *testing.T) {
	root, storage := makeStorage(t)
	if err := os.Remove(storage); err != nil {
		t.Fatal(err)
	}
	for _, action := range []int{0, 4} {
		if got := shareTransfer(root, action, nil, "hello", 65536); got != "unprepared" {
			t.Fatal(got)
		}
	}
	if _, err := os.Lstat(storage); !os.IsNotExist(err) {
		t.Fatal("storage was implicitly created")
	}
	if got := shareTransfer(root, 5, nil, "other", 0); got != "input" {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 5, nil, "", 0); got != "ok" {
		t.Fatal(got)
	}
	name := filepath.Join(storage, shareFolder, "first.txt")
	if err := os.WriteFile(name, []byte("中文"), 0600); err != nil {
		t.Fatal(err)
	}
	if got := shareTransfer(root, 5, nil, "", 0); got != "ok" {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 3, nil, "first.txt", 0); got != "ok\n中文" {
		t.Fatalf("repeated setup changed a file: %q", got)
	}
}

func TestSharePrepareRegistration(t *testing.T) {
	root, storage := makeStorage(t)
	if err := os.Remove(storage); err != nil {
		t.Fatal(err)
	}
	group := filepath.Dir(storage)
	meta := filepath.Join(group, shareMeta)
	content, err := os.ReadFile(meta)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(meta); err != nil {
		t.Fatal(err)
	}
	if got := shareTransfer(root, 5, nil, "", 0); got != "setup" {
		t.Fatal(got)
	}
	other := filepath.Join(filepath.Dir(group), "26D4A824-BCDD-4D5D-ABFF-42C7F0DFE810")
	if err := os.Mkdir(other, 0755); err != nil {
		t.Fatal(err)
	}
	for _, g := range []string{group, other} {
		if err := os.WriteFile(filepath.Join(g, shareMeta), content, 0644); err != nil {
			t.Fatal(err)
		}
	}
	if got := shareTransfer(root, 5, nil, "", 0); got != "folder" {
		t.Fatal(got)
	}
	for _, g := range []string{group, other} {
		if _, err := os.Stat(filepath.Join(g, shareStorage)); !os.IsNotExist(err) {
			t.Fatal("ambiguous registration modified")
		}
	}
	if err := os.Remove(filepath.Join(other, shareMeta)); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(storage, []byte("preserve"), 0600); err != nil {
		t.Fatal(err)
	}
	if got := shareTransfer(root, 5, nil, "", 0); got != "folder" {
		t.Fatal(got)
	}
	if b, err := os.ReadFile(storage); err != nil || string(b) != "preserve" {
		t.Fatal("storage file modified")
	}
}

func TestShareRoundTrip(t *testing.T) {
	root, storage := makeStorage(t)
	if got := shareTransfer(root, 0, nil, "", 0); got != "ok" {
		t.Fatal(got)
	}
	if _, err := os.Stat(filepath.Join(storage, shareFolder)); !os.IsNotExist(err) {
		t.Fatal("list created a directory")
	}
	f, err := os.CreateTemp(t.TempDir(), "payload")
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	data := bytes.Repeat([]byte{0, 255, 2, 0}, 51217)
	if _, err = f.Write(data); err != nil {
		t.Fatal(err)
	}
	name := "中文 1.bin"
	if got := shareTransfer(root, 1, f, name, int64(len(data)-1)); got != "space" {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 1, f, name, int64(len(data))); got != "ok\n"+name {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 1, f, name, int64(len(data))); got != "exists" {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 0, nil, "", 0); got != "ok\n"+name {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 3, nil, name, 0); got != "text" {
		t.Fatal(got)
	}
	out, err := os.CreateTemp(t.TempDir(), "out")
	if err != nil {
		t.Fatal(err)
	}
	defer out.Close()
	if got := shareTransfer(root, 2, out, name, 0); got != "ok" {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 2, out, name, 0); got != "exists" {
		t.Fatal(got)
	}
	actual, err := os.ReadFile(out.Name())
	if err != nil || !bytes.Equal(actual, data) {
		t.Fatal("bytes changed")
	}
	msg := "从鸿蒙到 iOS\n简体中文 · 123 🌳"
	reply := shareTransfer(root, 4, nil, msg, 65536)
	if !strings.HasPrefix(reply, "ok\nOrchard-") {
		t.Fatal(reply)
	}
	if got := shareTransfer(root, 3, nil, reply[3:], 0); got != "ok\n"+msg {
		t.Fatal(got)
	}
	files, err := os.ReadDir(filepath.Join(storage, shareFolder))
	if err != nil || len(files) != 2 {
		t.Fatal("staging residue")
	}
}

func TestShareContainment(t *testing.T) {
	root, storage := makeStorage(t)
	for _, name := range []string{"", ".", "..", "../a", "a/../b", "a\\b", "C:a", "file\nname", ".hidden", "\u202Eevil", "a\x00b", strings.Repeat("文", 86)} {
		if shareLeaf(name) {
			t.Fatalf("accepted %q", name)
		}
	}
	if got := shareTransfer(root, 4, nil, strings.Repeat("a", shareTextLimit+1), 1<<20); got != "text" {
		t.Fatal(got)
	}
	target := filepath.Join(root, "outside.txt")
	if err := os.WriteFile(target, []byte("unrelated"), 0600); err != nil {
		t.Fatal(err)
	}
	dir := filepath.Join(storage, shareFolder)
	if err := os.Link(target, filepath.Join(dir, "hard.txt")); err != nil {
		t.Fatal(err)
	}
	if got := shareTransfer(root, 3, nil, "hard.txt", 0); got != "read" {
		t.Fatal(got)
	}
	if got := shareTransfer(root, 0, nil, "", 0); got != "ok" {
		t.Fatal(got)
	}
	if err := os.Symlink(target, filepath.Join(dir, "link.txt")); err == nil {
		if got := shareTransfer(root, 3, nil, "link.txt", 0); got != "read" {
			t.Fatal(got)
		}
	} else {
		t.Log("file symlinks unavailable on host", err)
	}
	if err := os.WriteFile(filepath.Join(filepath.Dir(storage), shareMeta), []byte(
		"<?xml version=\"1.0\"?><plist><dict><key>Other</key><string>"+shareID+"</string></dict></plist>"), 0644); err != nil {
		t.Fatal(err)
	}
	if got := shareTransfer(root, 0, nil, "", 0); got != "setup" {
		t.Fatal(got)
	}
}

func TestShareWrongFolder(t *testing.T) {
	root, storage := makeStorage(t)
	folder := filepath.Join(storage, shareFolder)
	if err := os.WriteFile(folder, []byte("pre-existing"), 0600); err != nil {
		t.Fatal(err)
	}
	if got := shareTransfer(root, 4, nil, "new", 4096); got != "folder" {
		t.Fatal(got)
	}
	if buf, err := os.ReadFile(folder); err != nil || string(buf) != "pre-existing" {
		t.Fatal("overwrote existing data")
	}
}

type competingReader struct {
	*strings.Reader
	publish func()
}

func (r *competingReader) Read(p []byte) (int, error) {
	if r.publish != nil {
		r.publish()
		r.publish = nil
	}
	return r.Reader.Read(p)
}

func TestShareConcurrentPublication(t *testing.T) {
	folder := t.TempDir()
	dir, err := os.OpenRoot(folder)
	if err != nil {
		t.Fatal(err)
	}
	defer dir.Close()
	const name = "race.txt"
	src := &competingReader{strings.NewReader("sender"), func() {
		// A second writer wins after the initial duplicate check.
		if err := os.WriteFile(filepath.Join(folder, name), []byte("other"), 0600); err != nil {
			t.Fatal(err)
		}
	}}
	if got := shareImport(dir, name, src, 6, 4096); got != "exists" {
		t.Fatal(got)
	}
	if got := shareExport(dir, name, nil, true); got != "ok\nother" {
		t.Fatal("concurrent file was replaced", got)
	}
	checkFiles(t, folder, name)
}

func TestShareIncomplete(t *testing.T) {
	root, storage := makeStorage(t)
	if got := shareTransfer(root, 4, nil, "ok", 4096); !strings.HasPrefix(got, "ok\n") {
		t.Fatal(got)
	}
	dir, err := os.OpenRoot(filepath.Join(storage, shareFolder))
	if err != nil {
		t.Fatal(err)
	}
	defer dir.Close()
	if got := shareImport(dir, "short.dat", strings.NewReader("a"), 20, 32); got != "write" {
		t.Fatal(got)
	}
	if entries, err := shareEntries(dir); err != nil || len(entries) != 1 {
		t.Fatal("incomplete file left behind")
	}
}
