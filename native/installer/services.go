// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"encoding/hex"
	"errors"
	"fmt"
	"os"
	"path/filepath"
)

func orchardLeanJobs(jobs map[string]any) {
	omitted := orchardFilter(jobs, launchdCoreKeepLabels, launchdEagerLabels, jobProgram)
	// iDroid's arm64e installer also relays the SpringBoard startup notification.
	jobs[installerJobKey] = installerJob()
	fmt.Printf("jobs omitted=%d kept=%d\n", omitted, len(jobs))
}

// The native loader needs the original arm64e cache. Reuse fwprep's CPU
// fallbacks as verified overlays on the guest's private pages. Include
// the regular phone cache fixes (chronod #1847, App Library, icon caching,
// poster snapshots, app sizing). Keep the on-disk subcaches byte-identical.
func orchardDisplay(root string) error {
	dir := filepath.Join(root, "private/preboot/Cryptexes/OS", iosCacheDir)
	f, err := os.Open(filepath.Join(dir, "dyld_shared_cache_arm64e"))
	if err != nil {
		return err
	}
	var uuid [16]byte
	_, err = f.ReadAt(uuid[:], 0x58)
	f.Close()
	if err != nil || hex.EncodeToString(uuid[:]) != phoneCacheUUID {
		return errors.New("wrong display cache")
	}
	// This is a single-purpose, CPU-only fwprep process. Every client of
	// the phone cache uses all three overlays. Preserve the original groups
	// and keep each under apply_cache_words' 64-word limit.
	original := codePatches
	defer func() { codePatches = original }()
	codePatches = append([]codePatch(nil), original...)
	count := 0
	counts := make(map[string]int)
	for i := range codePatches {
		p := &codePatches[i]
		switch p.addr {
		case 0x184301BB4: // AccelServer::renderer
			p.cpuSubcache = ".01"
			p.sum = "b5b2271f7ac63bb3e8bda7bd86321f8f47e1f11565615786cc0eff39933d40fb"
		case 0x1846BA540: // CAMetalContextCreate
			p.cpuSubcache = ".01"
			p.sum = "fa69285c8fe99ce3eacb700ad30f117f2df9484ea328726d30ec1d955dd76bb4"
		case 0x1843D6800, 0x18434F8C4, 0x1843DA054:
			p.cpuSubcache = ".01"
		case 0x1BFA6F470: // NeutrinoCore
			p.cpuSubcache = ".15"
		case 0x1A59AD2A8, 0x1A59AD100, 0x1A5F10D10: // CoreImage and Vision
			p.cpuSubcache = ".09"
		case 0x1CADFADFC: // PencilKit, same expected entry instruction as AccelServer
			p.cpuSubcache = ".19"
			p.sum = "b5b2271f7ac63bb3e8bda7bd86321f8f47e1f11565615786cc0eff39933d40fb"
			p.cpuApp = true
		case 0x222CE8D14, 0x222CE8D5C, 0x222CE8D74: // PosterBoard
			p.cpuSubcache = ".36"
		case 0x18BFF7CAC, 0x18C07A738: // ChronoServices IconStore
			p.cpuSubcache = ".03"
		case 0x1A88B49DC: // FrontBoard snapshots
			p.cpuSubcache = ".11"
			p.cpuApp = true
		case 0x1C5B15168, layeredIconPC: // App Library and layered icons
			p.cpuSubcache = ".17"
			p.cpuApp = true
		case 0x227045778, 0x2270457B8, fullScreenPC: // SpringBoard
			p.cpuSubcache = ".36"
			p.cpuApp = true
		case 0x19692D6E4: // AVIOKit
			p.cpuSubcache = ".05"
		case 0x1B0929CE8: // CMCapture
			p.cpuSubcache = ".13"
		case 0x229366CC8, 0x229366B18, 0x229366B38, 0x229366B5C, 0x22C7A5298:
			p.cpuSubcache = ".38" // AirPlay clocks and software video
		default:
			if p.cpuSubcache == "" {
				return fmt.Errorf("unclassified phone cache fix at %#x", p.addr)
			}
			continue
		}
		p.always = !p.cpuApp
		count++
	}
	if count != 28 {
		return errors.New("unknown iDroid renderer configuration")
	}
	for _, p := range codePatches {
		if p.cpuSubcache == "" {
			continue
		}
		key := overlayFile(p)
		counts[key] += len(p.words)
		if counts[key] > 64 {
			return fmt.Errorf("too many %s overlay words", key)
		}
	}
	if err := saveCPUOverlay(dir); err != nil {
		return err
	}
	fmt.Printf("step display cpu=%d apps=%d always=%d\n", counts[cpuFile], counts[cpuAppsFile], counts[alwaysFile])
	return nil
}

func orchardServices(lean bool) error {
	root := filepath.Join(orchardDir, "system", "root")
	if err := orchardCheck(root); err != nil {
		return err
	}
	if err := orchardGuests(root); err != nil {
		return err
	}
	if err := orchardBootPreferences(root); err != nil {
		return err
	}
	if err := orchardDisplay(root); err != nil {
		return err
	}
	dir := filepath.Join(root, "System/Library/xpc")
	if st, err := os.Lstat(filepath.Join(dir, "launchd.plist.orig")); err != nil || !st.Mode().IsRegular() || st.Size() < 16 {
		return errors.New("original launchd cache missing")
	}
	orchardLean = lean
	fmt.Printf("step services lean=%t\n", lean)
	if err := pruneLaunchdCache(root); err != nil {
		return err
	}
	jobs, ok := binaryLaunchdJobs(filepath.Join(dir, "launchd.plist"))
	if !ok || !hasNativeJobs(jobs) || jobs[daemonJobKey] != nil || jobs[installerJobKey] == nil ||
		(jobs[dnsJobKey] != nil) == lean {
		return errors.New("invalid phone services")
	}
	// As in iDroid's HomeReady.forget, a prior session is never evidence
	// for the next one. Only remove the producer's two-byte ready marker.
	volume, err := os.OpenRoot(root)
	if err != nil {
		return err
	}
	defer volume.Close()
	const ready = "private/var/idroid/home-ready"
	if st, err := volume.Lstat(ready); err == nil {
		if !st.Mode().IsRegular() || st.Size() != 2 {
			return errors.New("unexpected startup marker")
		}
		if data, err := volume.ReadFile(ready); err != nil || string(data) != "1\n" {
			return errors.New("invalid startup marker")
		}
		if err := volume.Remove(ready); err != nil {
			return err
		}
	} else if !os.IsNotExist(err) {
		return err
	}
	fmt.Printf("step services-ready jobs=%d\n", len(jobs))
	return nil
}
