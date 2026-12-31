// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"testing"

	"github.com/blacktop/go-plist"
)

func TestPhoneNetworkSeed(t *testing.T) {
	volume := t.TempDir()
	const path = "private/var/preferences/SystemConfiguration/preferences.plist"
	const id = "2611C834-01F3-4669-959F-429C0A37A1D5"
	count := 0
	makeID := func() (string, error) { count++; return id, nil }
	if made, err := seedPhoneNetwork(volume, path, makeID); !made || err != nil {
		t.Fatalf("seed: %v, %v", made, err)
	}
	file := filepath.Join(volume, path)
	data, err := os.ReadFile(file)
	var doc map[string]any
	if err != nil {
		t.Fatal(err)
	}
	if _, err = plist.Unmarshal(data, &doc); err != nil {
		t.Fatal(err)
	}
	sets, _ := doc["Sets"].(map[string]any)
	if doc["CurrentSet"] != "/Sets/"+id || sets[id] == nil || doc["NetworkServices"] != nil {
		t.Fatal("missing active set or duplicate network service")
	}
	for _, existing := range [][]byte{data, []byte("user preferences"), {}} {
		if err := os.WriteFile(file, existing, 0o644); err != nil {
			t.Fatal(err)
		}
		if made, err := seedPhoneNetwork(volume, path, makeID); made || err != nil || count != 1 {
			t.Fatal("must not reinitialize existing preferences")
		}
		got, err := os.ReadFile(file)
		if err != nil || !bytes.Equal(got, existing) {
			t.Fatal("preferences changed")
		}
	}
	if made, err := seedPhoneNetwork(volume, filepath.Dir(path), makeID); made || err == nil {
		t.Fatal("directory accepted")
	}
	if made, err := seedPhoneNetwork(volume, "../escape.plist", makeID); made || err == nil {
		t.Fatal("path escaped volume")
	}
	if made, err := seedPhoneNetwork(volume, "unavailable.plist", func() (string, error) { return "", errors.New("failed") }); made || err == nil {
		t.Fatal("ignored UUID failure")
	}
}
