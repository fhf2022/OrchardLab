// SPDX-License-Identifier: GPL-3.0-or-later
//go:build orchard_gpu && !orchard_core

package main

import (
	"embed"
	"os"
	"path/filepath"
)

const phoneGraphics = "System/Library/Extensions/reims-graphics.bundle/"

// The bundle's signature resources start with an underscore.
//
//go:embed all:orchard-guest/System/Library/Extensions/reims-graphics.bundle
//go:embed orchard-guest/usr/libexec/orchard-status
var graphicsAssets embed.FS

func orchardGraphics(root string) error {
	volume, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer volume.Close()
	for _, suffix := range []string{"Info.plist", "_CodeSignature/CodeResources", "reims-graphics", "wire-version-3"} {
		name := phoneGraphics + suffix
		data, err := graphicsAssets.ReadFile("orchard-guest/" + name)
		if err != nil {
			return err
		}
		if err = volume.MkdirAll(filepath.Dir(name), 0755); err != nil {
			return err
		}
		if err = orchardAsset(volume, name, data); err != nil {
			return err
		}
	}
	const client = "usr/libexec/orchard-status"
	data, err := graphicsAssets.ReadFile("orchard-guest/" + client)
	if err != nil {
		return err
	}
	return statusAsset(root, volume, data)
}
