// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"embed"
	"fmt"
	"os"
	"path/filepath"
)

// Same iOS service bundle that GuestFiles installs before ensureOwnJobs.
// Never expose microphone, location or other device interfaces from the HAP.
//
//go:embed all:orchard-guest
var phoneGuests embed.FS

func orchardGuests(root string) error {
	volume, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer volume.Close()
	for _, name := range []string{
		"usr/libexec/idroid-daemon",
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
		if err := volume.WriteFile(name, data, 0755); err != nil {
			return fmt.Errorf("guest asset %s: %w", name, err)
		}
	}
	return nil
}
