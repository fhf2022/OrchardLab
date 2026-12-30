// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"reflect"
	"testing"
)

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
	standard := orchardStamp(original)
	if standard == original || standard == orchardStamp("p1-2-v44\n") {
		t.Fatal("standard must invalidate old unified-daemon caches")
	}
	orchardLean = true
	local := orchardStamp(original)
	if local == standard || local != orchardStamp(original) || local == orchardStamp("p1-2-v44\n") {
		t.Fatal("local cache stamp must track its upstream policy")
	}
	orchardLean = false
	if orchardStamp(original) != standard {
		t.Fatal("standard mode must invalidate the local cache")
	}
}

func TestLeanServices(t *testing.T) {
	core := map[string]bool{"com.apple.tccd": true, "com.apple.audiomxd": true}
	eager := map[string]bool{"com.apple.chronod": true}
	jobs := map[string]any{"unknown": 42}
	for _, label := range []string{"tccd", "chronod", "nanoregistryd", "nanoregistrylaunchd", "dasd", "systemstatusd"} {
		// Even when the program overlaps the list, these labels win.
		jobs[label] = map[string]any{"Label": "com.apple." + label, "Program": "/usr/libexec/healthd"}
	}
	for _, program := range []string{"installd", "SpringBoard", "profiled", "backboardd", "mDNSResponder", "healthd_helper"} {
		jobs[program] = map[string]any{"Label": "com.apple." + program, "Program": "/usr/libexec/" + program}
	}
	keep := make(map[string]any)
	for key, val := range jobs {
		keep[key] = val
	}
	for _, name := range []string{"audiomxd", "healthd", "apsd", "mediaanalysisd"} {
		jobs[name] = map[string]any{"Label": "com.apple." + name, "Program": "/usr/libexec/" + name}
	}
	exe := func(j map[string]any) string { return j["Program"].(string) }
	if n := orchardFilter(jobs, core, eager, exe); n != 4 || !reflect.DeepEqual(jobs, keep) {
		t.Fatalf("unexpected retained jobs after removing %d entries", n)
	}
	if orchardFilter(jobs, core, eager, exe) != 0 {
		t.Fatal("removing twice must be harmless")
	}
}
