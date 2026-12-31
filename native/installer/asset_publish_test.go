// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"os"
	"path/filepath"
	"testing"
)

func TestStatusUpdates(t *testing.T) {
	host := t.TempDir()
	root := filepath.Join(host, "root")
	if err := os.MkdirAll(filepath.Join(root, "usr/libexec"), 0755); err != nil {
		t.Fatal(err)
	}
	volume, err := os.OpenRoot(root)
	if err != nil {
		t.Fatal(err)
	}
	defer volume.Close()
	const name = "usr/libexec/orchard-status"
	for _, s := range []string{"first", "first", "second"} {
		if err := statusAsset(root, volume, []byte(s)); err != nil {
			t.Fatal(err)
		}
		now, err := volume.ReadFile(name)
		if err != nil || !bytes.Equal(now, []byte(s)) {
			t.Fatal("missing update")
		}
	}
	if err := os.Remove(filepath.Join(host, "orchard-status.sha256")); err != nil {
		t.Fatal(err)
	}
	if err := statusAsset(root, volume, []byte("second")); err != nil {
		t.Fatal(err)
	}
	if err := volume.WriteFile(name, []byte("unmanaged"), 0755); err != nil {
		t.Fatal(err)
	}
	if err := statusAsset(root, volume, []byte("third")); err == nil {
		t.Fatal("unmanaged file overwritten")
	}
	if got, err := volume.ReadFile(name); err != nil || string(got) != "unmanaged" {
		t.Fatal("file changed")
	}
}
