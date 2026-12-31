// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"errors"
	"os"
	"path/filepath"

	"github.com/blacktop/go-plist"
)

// On a directory-backed phone volume configd may never create its first
// preferences.plist. Upstream syncWifiService requires an existing active
// set. Seed that set only, before launchd starts. Leave service details,
// binding en0 and preserving proxies to fwprep.
func seedPhoneNetwork(volume, relative string, newID func() (string, error)) (bool, error) {
	root, err := os.OpenRoot(volume)
	if err != nil {
		return false, err
	}
	defer root.Close()
	if st, err := root.Lstat(relative); err == nil {
		if !st.Mode().IsRegular() {
			return false, errors.New("unexpected network preferences type")
		}
		return false, nil
	} else if !os.IsNotExist(err) {
		return false, err
	}
	id, err := newID()
	if err != nil {
		return false, err
	}
	data, err := plist.Marshal(map[string]any{
		"CurrentSet": "/Sets/" + id,
		"Sets":       map[string]any{id: map[string]any{"UserDefinedName": "Automatic"}},
	}, plist.BinaryFormat)
	if err != nil {
		return false, err
	}
	if err = root.MkdirAll(filepath.Dir(relative), 0o755); err != nil {
		return false, err
	}
	f, err := root.OpenFile(relative, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0o644)
	if err != nil {
		return false, err
	}
	_, err = f.Write(data)
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		_ = root.Remove(relative)
		return false, err
	}
	return true, nil
}
