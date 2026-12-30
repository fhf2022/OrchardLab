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
	fmt.Printf("jobs omitted=%d kept=%d\n", omitted, len(jobs))
}

// The native loader needs the original arm64e cache. Reuse fwprep's CPU
// fallbacks as verified overlays on the guest's private pages, including
// the query_displays retry used by chronod (iDroid #1847).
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
	// This invocation is a dedicated fwprep process. Use the existing
	// idroid-always slot for this CPU-only build. The CPU file also holds
	// posterSnapshot and each file is limited to 64 instruction words.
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
		case 0x1A59AD2A8, 0x1A59AD100: // CoreImage
			p.cpuSubcache = ".09"
		default:
			continue
		}
		p.always = true
		count++
	}
	if count != 8 {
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
	if !ok || !hasNativeJobs(jobs) || (jobs[daemonJobKey] != nil) == lean {
		return errors.New("invalid phone services")
	}
	fmt.Printf("step services-ready jobs=%d\n", len(jobs))
	return nil
}
