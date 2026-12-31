// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"reflect"
	"testing"
)

func TestPhoneZoneName(t *testing.T) {
	for _, zone := range []string{"Asia/Shanghai", "America/Argentina/Buenos_Aires", "Etc/GMT+8", "UTC"} {
		if !phoneZoneName(zone) {
			t.Errorf("rejected %q", zone)
		}
	}
	for _, zone := range []string{"", "/etc", "../etc", "UTC/", "a//b", "a\\b", "zone\x00", "x:00", string(make([]byte, 128))} {
		if phoneZoneName(zone) {
			t.Errorf("accepted %q", zone)
		}
	}
}

func TestSetupRefresh(t *testing.T) {
	p := map[string]any{"SetupDone": false, "SetupFinishedAllSteps": true, "ForceNoBuddy": true}
	if !orchardNeedsSetupRefresh(p) {
		t.Fatal("completed virtual setup was reset by a migrator")
	}
	for _, k := range []string{"SetupDone", "SetupFinishedAllSteps", "ForceNoBuddy"} {
		v := p[k]
		p[k] = !v.(bool)
		if orchardNeedsSetupRefresh(p) {
			t.Fatalf("unexpected refresh after changing %s", k)
		}
		delete(p, k)
		if orchardNeedsSetupRefresh(p) {
			t.Fatalf("incomplete preferences without %s", k)
		}
		p[k] = v
	}
}

func TestServiceVersionRoundTrip(t *testing.T) {
	defer func() { orchardLean = false }()
	const original = "p1-2-v43\n"
	standard := orchardStamp(original, true)
	if standard == original || standard == orchardStamp("p1-2-v44\n", true) {
		t.Fatal("standard must invalidate old unified-daemon caches")
	}
	standardCore := orchardStamp(original, false)
	orchardLean = true
	local := orchardStamp(original, true)
	if local == standard || local != orchardStamp(original, true) || local == orchardStamp("p1-2-v44\n", true) {
		t.Fatal("local cache stamp must track its upstream policy")
	}
	unique := map[string]bool{}
	for _, stamp := range []string{standard, standardCore, local, orchardStamp(original, false)} {
		if unique[stamp] {
			t.Fatal("service cache crossed profiles")
		}
		unique[stamp] = true
	}
	orchardLean = false
	if orchardStamp(original, true) != standard {
		t.Fatal("standard mode must invalidate the local cache")
	}
}

func TestVideoServices(t *testing.T) {
	defer func() { orchardLean, orchardVideo = false, false }()
	orchardLean = true
	cpu := orchardStamp("p1-2-v43", true)
	jobs := map[string]any{}
	for _, name := range []string{"videocodecd", "mediaplaybackd", "cameracaptured"} {
		jobs[name] = map[string]any{"Label": "com.apple." + name, "Program": "/usr/libexec/" + name}
	}
	exe := func(j map[string]any) string { return j["Program"].(string) }
	orchardVideo = true
	if orchardStamp("p1-2-v43", true) == cpu {
		t.Fatal("GPU video profile reused the CPU service cache")
	}
	if orchardFilter(jobs, nil, nil, exe) != 1 || jobs["videocodecd"] == nil || jobs["mediaplaybackd"] == nil {
		t.Fatal("GPU profile should keep both video services but not the camera")
	}
	orchardVideo = false
	if orchardFilter(jobs, nil, nil, exe) != 2 || len(jobs) != 0 {
		t.Fatal("unexpected background video services after switching to CPU")
	}
}

func TestLeanXPCOnDemand(t *testing.T) {
	for _, label := range []string{"com.apple.WirelessRadioManager", "com.apple.aonsensed", "com.apple.bluetoothd", "com.apple.timed"} {
		job := map[string]any{"Label": label, "MachServices": map[string]any{"example": true},
			"RunAtLoad": true, "LaunchEvents": map[string]any{}, "KeepAlive": true}
		jobs := map[string]any{"job": job}
		if orchardFilter(jobs, map[string]bool{label: true}, nil, nil) != 0 ||
			jobs["job"] == nil || job["MachServices"] == nil || job["RunAtLoad"] != nil ||
			job["LaunchEvents"] != nil || job["KeepAlive"] != nil {
			t.Fatalf("%s should start only on client request", label)
		}
	}
}

func TestLeanAPFS(t *testing.T) {
	label := "com.apple.filesystems.apfs_iosd"
	job := map[string]any{"Label": label, "Program": "/System/Library/Filesystems/apfs.fs/apfs_iosd", "LaunchEvents": map[string]any{"com.apple.xpc.activity": true}}
	jobs := map[string]any{"apfs": job}
	if orchardFilter(jobs, map[string]bool{label: true}, nil, nil) != 0 ||
		jobs["apfs"] == nil || job["LaunchEvents"] != nil || job["Program"] == nil {
		t.Fatal("keep file-system job without disk maintenance events")
	}
}

func TestLeanServices(t *testing.T) {
	core := map[string]bool{"com.apple.tccd": true, "com.apple.audiomxd": true,
		"com.apple.aonsensed": true, "com.apple.bluetoothd": true}
	eager := map[string]bool{"com.apple.chronod": true}
	jobs := map[string]any{"unknown": 42}
	for _, label := range []string{"tccd", "chronod", "nanoregistryd", "nanoregistrylaunchd", "dasd", "systemstatusd", "audiomxd", "aonsensed", "bluetoothd"} {
		// Even when the program overlaps the list, these labels win.
		jobs[label] = map[string]any{"Label": "com.apple." + label, "Program": "/usr/libexec/healthd"}
	}
	for _, program := range []string{"installd", "SpringBoard", "profiled", "backboardd", "mDNSResponder", "healthd_helper",
		"FileProvider", "FileCoordination", "bird", "syncdefaultsd",
		"storekitd", "mobileactivationd", "manageddeviced", "deviceaccessd", "appstored_helper",
		"lsd", "idroid-installd", "idroid-dns", "trustd", "wifid", "appprotectiond", "akd"} {
		jobs[program] = map[string]any{"Label": "com.apple." + program, "Program": "/usr/libexec/" + program}
	}
	keep := make(map[string]any)
	for key, val := range jobs {
		keep[key] = val
	}
	for _, name := range []string{"seld", "healthd", "apsd", "mediaanalysisd",
		"findmy.findmylocated", "icloud.searchpartyd", "purplebuddy.budd", "assetsubscriptiond", "DragUI.druid", "mobilerepaird", "biomed",
		"appstored", "appstorecomponentsd", "amsaccountsd", "itunesstored", "jetpackassetd"} {
		jobs[name] = map[string]any{"Label": "com.apple." + name, "Program": "/usr/libexec/" + name}
	}
	exe := func(j map[string]any) string { return j["Program"].(string) }
	if n := orchardFilter(jobs, core, eager, exe); n != 16 || !reflect.DeepEqual(jobs, keep) {
		t.Fatalf("unexpected retained jobs after removing %d entries", n)
	}
	if orchardFilter(jobs, core, eager, exe) != 0 {
		t.Fatal("removing twice must be harmless")
	}
}
