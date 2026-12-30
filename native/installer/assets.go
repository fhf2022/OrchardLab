// SPDX-License-Identifier: GPL-3.0-or-later
//go:build !orchard_core

package main

import (
	"bytes"
	"crypto/rand"
	"embed"
	"fmt"
	"os"
	"path/filepath"
)

const orchardHelpers = true

// Use iDroid's separate arm64e helpers with the native cache. List the
// files explicitly so an older build tree cannot embed the arm64 daemon.
//
//go:embed orchard-guest/usr/libexec/idroid-installd orchard-guest/usr/libexec/idroid-dns orchard-guest/Library
//go:embed orchard-guest/usr/libexec/idroid-status-bar.dylib
var phoneGuests embed.FS

func orchardGuests(root string) error {
	volume, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer volume.Close()
	for _, name := range []string{
		"usr/libexec/idroid-installd",
		"usr/libexec/idroid-status-bar.dylib",
		"usr/libexec/idroid-dns",
		"Library/Audio/Plug-Ins/HAL/iDroidAudio.driver/iDroidAudio",
		"Library/Audio/Plug-Ins/HAL/iDroidAudio.driver/Info.plist",
	} {
		data, err := phoneGuests.ReadFile("orchard-guest/" + name)
		if err != nil {
			return err
		}
		if err := volume.MkdirAll(filepath.Dir(name), 0755); err != nil {
			return err
		}
		if err := orchardAsset(volume, name, data); err != nil {
			return fmt.Errorf("guest asset %s: %w", name, err)
		}
	}
	return nil
}

// Upgrades may already have the audio driver. Publish only missing files
// and refuse to replace a different binary in a previously used volume.
func orchardAsset(volume *os.Root, name string, data []byte) error {
	st, err := volume.Lstat(name)
	if err == nil {
		if st.Mode().IsRegular() && st.Size() == int64(len(data)) {
			current, err := volume.ReadFile(name)
			if err == nil && bytes.Equal(data, current) {
				return nil
			}
		}
		return fmt.Errorf("different existing asset")
	}
	if !os.IsNotExist(err) {
		return err
	}
	tmp := name + ".tmp-" + rand.Text()
	f, err := volume.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0755)
	if err != nil {
		return err
	}
	defer volume.Remove(tmp)
	_, err = f.Write(data)
	if err == nil {
		err = f.Sync()
	}
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	return volume.Rename(tmp, name)
}
