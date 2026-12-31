// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"path/filepath"
	"strings"
)

// Like Honguo's offline option, this is local to one fwprep invocation.
// Version the derived cache so returning to standard always reads .orig.
var orchardLean, orchardVideo bool

func phoneZoneName(zone string) bool {
	if zone == "" || len(zone) >= 128 {
		return false
	}
	for _, component := range strings.Split(zone, "/") {
		if component == "" {
			return false
		}
		for _, c := range component {
			if !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				(c >= '0' && c <= '9') || c == '-' || c == '+' || c == '_') {
				return false
			}
		}
	}
	return true
}

func orchardNeedsSetupRefresh(prefs map[string]any) bool {
	return prefs["SetupDone"] == false && prefs["SetupFinishedAllSteps"] == true && prefs["ForceNoBuddy"] == true
}

func orchardStamp(version string, helpers bool) string {
	suffix := "+orchard-arm64e-1\n"
	if orchardLean {
		suffix = "+orchard-local-29\n"
		if orchardVideo {
			suffix = "+orchard-local-29-video1\n"
		}
	}
	if !helpers {
		suffix = "+core" + suffix
	}
	return strings.TrimSuffix(version, "\n") + suffix
}

// PowerLog's client is a framework service, not a LaunchDaemon. Its
// registration is synchronous in both SpringBoard and backboardd. When
// the host reclaims it the compositor can wait on a retry for seconds.
// This edits only the derived launch cache for the lean session. Match
// the exact 24B156 framework, executable and identifier and leave the
// system directory and any other XPC bundles intact.
func trimPowerLogClient(doc map[string]any) bool {
	const framework = "/System/Library/PrivateFrameworks/PowerLog.framework/PowerLog"
	const client = "PerfPowerTelemetryClientRegistrationService"
	tree, _ := doc["SystemLibraryTreeState"].(map[string]any)
	power, _ := tree[framework].(map[string]any)
	bundles, _ := power["_serviceBundles"].([]any)
	for idx, raw := range bundles {
		b, _ := raw.(map[string]any)
		metadata, _ := b["_infoPlist"].(map[string]any)
		if metadata["CFBundleIdentifier"] != "com.apple."+client || metadata["CFBundleExecutable"] != client {
			continue
		}
		if len(bundles) == 1 {
			delete(power, "_serviceBundles")
		} else {
			power["_serviceBundles"] = append(bundles[:idx:idx], bundles[idx+1:]...)
		}
		return true
	}
	return false
}

// Only shorten the relaunch delay of the services on the synchronous
// path from the first frame to an interactive home screen. Do not make
// them eager or extend the lifetime of the workers. Keep device identity,
// biometrics and package services at their original backoff. Shortening
// it causes repeated worker launches while the desktop is opening.
func phoneRetry(job map[string]any, label string) {
	switch label {
	case "com.apple.manageddeviced", "com.apple.mobileactivationd",
		"com.apple.TextInput.kbd", "com.apple.iconservices.iconservicesagent":
		switch seconds := job["ThrottleInterval"].(type) {
		case nil:
		case uint64:
			if seconds <= 2 {
				return
			}
		case int64:
			if seconds <= 2 {
				return
			}
		case int:
			if seconds <= 2 {
				return
			}
		default:
			return
		}
		job["ThrottleInterval"] = 2
	}
}

// Lean profile. Keep first-boot migration, system security, widgets, the
// audio mixer, and iDroid's network and installer services. The bundled
// CoreAudio driver feeds the foreground renderer through audio.sock.
func orchardFilter(jobs map[string]any, protected, eager map[string]bool, program func(map[string]any) string) int {
	omitted := 0
	for key, raw := range jobs {
		job, ok := raw.(map[string]any)
		if !ok {
			continue
		}
		label, _ := job["Label"].(string)
		phoneRetry(job, label)
		switch label {
		case "com.apple.aonsensed", "com.apple.bluetoothd":
			// Register their XPC interfaces immediately. Start the worker
			// on a client request rather than unrelated hardware events.
			delete(job, "LaunchEvents")
			delete(job, "RunAtLoad")
			delete(job, "KeepAlive")
			continue
		case "com.apple.filesystems.apfs_iosd":
			// This volume is a directory tree. Keep the job but don't run
			// periodic maintenance for an absent APFS block device.
			delete(job, "LaunchEvents")
			continue
		// Time comes from the host clock and phoneTimeZone sets localtime.
		// Skip a second network clock on the constrained phone (iDroid).
		case "com.apple.timed", "com.apple.powerexceptionsd", "com.apple.PerfPowerServices",
			"com.apple.WirelessRadioManager", "com.apple.seld":
			delete(jobs, key)
			omitted++
			continue
		}
		// Keep the stock XPC servers used by Wi-Fi and the audio mixer.
		// No Bluetooth host transport or device access is enabled.
		// iDroid #43, #342. profiled -> tccd -> NanoRegistry must work
		// during data migration, and the first widget build needs chronod.
		if protected[label] || eager[label] ||
			label == "com.apple.nanoregistryd" || label == "com.apple.nanoregistrylaunchd" ||
			label == "com.apple.dasd" || label == "com.apple.systemstatusd" {
			continue
		}
		// The store catalog repeatedly starts appstored under phone memory
		// pressure. IPA installs use iDroid's inbox, LS and installd. Keep
		// those, StoreKit and the activation and device policy services.
		switch label {
		// The host Wi-Fi link also wakes Find My. The lean profile has no
		// paired accessories, iCloud or location provider. These two clients
		// retried every ten seconds while the desktop waited on system XPC.
		case "com.apple.findmy.findmylocated", "com.apple.icloud.searchpartyd",
			// The phone profile has no cloud migration, Siri asset feed or
			// cross-application drag destination.
			"com.apple.purplebuddy.budd", "com.apple.assetsubscriptiond", "com.apple.DragUI.druid",
			"com.apple.mobilerepaird",
			"com.apple.appstored", "com.apple.appstorecomponentsd", "com.apple.amsaccountsd",
			"com.apple.itunesstored", "com.apple.jetpackassetd":
			delete(jobs, key)
			omitted++
			continue
		}
		// GPU sessions offer iDroid's VideoToolbox H.264 endpoint.
		// The CPU profile still uses exactly the previous job table.
		base := filepath.Base(program(job))
		if orchardVideo && (base == "videocodecd" || base == "mediaplaybackd") {
			continue
		}
		switch base {
		case "assistantd", "linkd", "videocodecd", "followupd", "localizationswitcherd",
			"logd_helper", "accountsd", "dmd", "nehelper",
			"apsd", "cloudd", "identityservicesd", "locationd", "geod", "rapportd",
			"accessoryd", "mobileassetd", "biomed", "corespeechd", "findmydeviced",
			"usernotificationsd", "donotdisturbd", "liveactivitiesd",
			"nsurlsessiond", "cdpd", "searchd", "remindd", "mobiletimerd",
			"osanalyticshelper", "ReportCrash", "ReportCrashService", "healthd", "fitnessd",
			"mediaanalysisd", "photoanalysisd", "mediaremoted", "siriknowledged",
			"passd", "homed", "duetexpertd", "Spotlight", "sharingd", "calaccessd",
			"assistant_service", "studentd", "ScreenTimeAgent", "gamecontrollerd", "weatherd", "com.apple.parsecd",
			"cameracaptured", "mediaplaybackd":
			delete(jobs, key)
			omitted++
		}
	}
	return omitted
}
