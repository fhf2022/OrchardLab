// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"fmt"
	"os"
	"path/filepath"
)

// Publish a single file relative to its already opened volume.
func publishAsset(volume *os.Root, name string, data []byte, mode os.FileMode) error {
	tmp := name + ".tmp-" + rand.Text()
	f, err := volume.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, mode)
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

// Only OrchardLab's own client is upgradeable. The original iDroid assets
// remain immutable. Keep its receipt beside, not inside, the guest volume.
func statusAsset(root string, volume *os.Root, data []byte) error {
	const name = "usr/libexec/orchard-status"
	const record = "orchard-status.sha256"
	host, err := os.OpenRoot(filepath.Dir(root))
	if err != nil {
		return err
	}
	defer host.Close()
	var previous []byte
	if st, err := host.Lstat(record); err == nil {
		if !st.Mode().IsRegular() || st.Size() != 64 {
			return fmt.Errorf("unexpected status receipt")
		}
		if previous, err = host.ReadFile(record); err != nil {
			return err
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	next := []byte(fmt.Sprintf("%x", sha256.Sum256(data)))
	if st, err := volume.Lstat(name); err == nil {
		if !st.Mode().IsRegular() || st.Size() > 256<<10 {
			return fmt.Errorf("unexpected status client")
		}
		current, err := volume.ReadFile(name)
		if err != nil {
			return err
		}
		if bytes.Equal(data, current) {
			if bytes.Equal(next, previous) {
				return nil
			}
			// Recover if the app stopped between the two atomic renames.
			return publishAsset(host, record, next, 0600)
		}
		if !bytes.Equal(previous, []byte(fmt.Sprintf("%x", sha256.Sum256(current)))) {
			return fmt.Errorf("unmanaged status client")
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	if err := publishAsset(volume, name, data, 0755); err != nil {
		return err
	}
	return publishAsset(host, record, next, 0600)
}
