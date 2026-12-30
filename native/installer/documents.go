// SPDX-License-Identifier: GPL-3.0-or-later
// A user chooses an app identifier, never a container path. Require the same
// identifier in the app's own sharing declaration and in both MCM records.
package main

import (
	"os"
	"regexp"
	"sort"
	"strings"
)

var documentID = regexp.MustCompile("^[a-zA-Z0-9-]+([.][a-zA-Z0-9-]+)+$")

type documentMetadata struct {
	MCMMetadataIdentifier   string
	MCMMetadataContentClass int
}

type documentInfo struct {
	CFBundleIdentifier   string
	CFBundleName         string
	CFBundleDisplayName  string
	UIFileSharingEnabled bool
}

func openSharePath(volume string, parts ...string) (*os.Root, error) {
	dir, err := os.OpenRoot(volume)
	if err != nil {
		return nil, err
	}
	for _, name := range parts {
		child, err := shareChild(dir, name)
		dir.Close()
		if err != nil {
			return nil, err
		}
		dir = child
	}
	return dir, nil
}

func documentRegistration(container *os.Root, kind int) string {
	var meta documentMetadata
	if !shareDecode(container, shareMeta, 65536, &meta) ||
		meta.MCMMetadataContentClass != kind || len(meta.MCMMetadataIdentifier) > 255 ||
		!documentID.MatchString(meta.MCMMetadataIdentifier) {
		return ""
	}
	return meta.MCMMetadataIdentifier
}

// Ambiguous registrations are not usable, even if one happens to be stale.
func documentIndex(root *os.Root, kind int) (map[string]string, error) {
	entries, err := shareEntries(root)
	if err != nil {
		return nil, err
	}
	index := make(map[string]string)
	for _, e := range entries {
		if !e.IsDir() || !shareUUID.MatchString(e.Name()) {
			continue
		}
		container, err := shareChild(root, e.Name())
		if err != nil {
			continue
		}
		id := documentRegistration(container, kind)
		container.Close()
		if id == "" {
			continue
		}
		if _, exists := index[id]; exists {
			index[id] = ""
		} else {
			index[id] = e.Name()
		}
	}
	return index, nil
}

func declaredApp(root *os.Root, name, id string) string {
	container, err := shareChild(root, name)
	if err != nil {
		return ""
	}
	defer container.Close()
	if documentRegistration(container, 1) != id {
		return ""
	}
	entries, err := shareEntries(container)
	if err != nil {
		return ""
	}
	bundle := ""
	for _, e := range entries {
		if e.IsDir() && strings.HasSuffix(e.Name(), ".app") && shareLeaf(e.Name()) {
			if bundle != "" {
				return ""
			}
			bundle = e.Name()
		}
	}
	if bundle == "" {
		return ""
	}
	app, err := shareChild(container, bundle)
	if err != nil {
		return ""
	}
	defer app.Close()
	var info documentInfo
	if !shareDecode(app, "Info.plist", 1<<20, &info) || info.CFBundleIdentifier != id ||
		!info.UIFileSharingEnabled {
		return ""
	}
	for _, title := range []string{info.CFBundleDisplayName, info.CFBundleName} {
		if shareLeaf(title) && len(title) <= 96 {
			return title
		}
	}
	return id
}

func documentRoot(parent *os.Root, name, id string) (*os.Root, error) {
	data, err := shareChild(parent, name)
	if err != nil {
		return nil, err
	}
	defer data.Close()
	if documentRegistration(data, 2) != id {
		return nil, errSharePath
	}
	return shareChild(data, "Documents")
}

func shareDocuments(volume, target string, action int, file *os.File, arg string, free int64) string {
	bundles, err := openSharePath(volume, "private", "var", "containers", "Bundle", "Application")
	if err != nil {
		return "app"
	}
	defer bundles.Close()
	datas, err := openSharePath(volume, "private", "var", "mobile", "Containers", "Data", "Application")
	if err != nil {
		return "app"
	}
	defer datas.Close()
	registered, err := documentIndex(bundles, 1)
	if err != nil {
		return "app"
	}
	dataIndex, err := documentIndex(datas, 2)
	if err != nil {
		return "app"
	}
	var targets []string
	for id, name := range registered {
		if (action != 6 && target != id) || name == "" || dataIndex[id] == "" {
			continue
		}
		title := declaredApp(bundles, name, id)
		if title == "" {
			continue
		}
		root, err := documentRoot(datas, dataIndex[id], id)
		if err != nil {
			continue
		}
		if action != 6 {
			defer root.Close()
			return shareInFolder(root, action, file, arg, free)
		}
		root.Close()
		targets = append(targets, id+"\t"+title)
	}
	if action != 6 {
		return "app"
	}
	if len(targets) == 0 {
		return "ok"
	}
	sort.Strings(targets)
	if len(targets) > 150 {
		return "manyApps"
	}
	return "ok\n" + strings.Join(targets, "\n")
}

// The first line is an optional app ID. Everything after it is a single
// argument (including any newlines in a UTF-8 text). Never reuse an earlier
// lookup when the app could have been removed, renamed or updated.
func shareRequest(volume string, action int, file *os.File, request string, free int64) string {
	target, arg, ok := strings.Cut(request, "\n")
	if !ok || action < 0 || action > 6 || len(arg) > shareTextLimit || len(target) > 255 {
		return "input"
	}
	if action == 6 {
		if target != "" || arg != "" || file != nil {
			return "input"
		}
		return shareDocuments(volume, "", action, nil, "", 0)
	}
	if target == "" {
		return shareTransfer(volume, action, file, arg, free)
	}
	if action == 5 || !documentID.MatchString(target) {
		return "input"
	}
	return shareDocuments(volume, target, action, file, arg, free)
}
