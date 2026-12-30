// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"path/filepath"
	"strings"
)

// Like Honguo's offline option, this is local to one fwprep invocation.
// Version the derived cache so returning to standard always reads .orig.
var orchardLean bool

func orchardNeedsSetupRefresh(prefs map[string]any) bool {
	return prefs["SetupDone"] == false && prefs["SetupFinishedAllSteps"] == true && prefs["ForceNoBuddy"] == true
}

func orchardStamp(version string) string {
	suffix := "+orchard-arm64e-1\n"
	if orchardLean {
		suffix = "+orchard-local-8\n"
	}
	return strings.TrimSuffix(version, "\n") + suffix
}

// Offline phone profile only. Keep first-boot migration, system security,
// the original DNS-SD provider and the widget pipeline. The separate
// iDroid DNS helper is included in the standard profile only.
// Hardware, audio and sync services are available in standard mode.
func orchardFilter(jobs map[string]any, protected, eager map[string]bool, program func(map[string]any) string) int {
	omitted := 0
	for key, raw := range jobs {
		job, ok := raw.(map[string]any)
		if !ok {
			continue
		}
		label, _ := job["Label"].(string)
		switch label {
		case "com.apple.powerexceptionsd", "com.apple.PerfPowerServices",
			"com.apple.WirelessRadioManager", "com.apple.aonsensed",
			"com.apple.seld", "com.apple.bluetoothd", "com.apple.audiomxd":
			delete(jobs, key)
			omitted++
			continue
		}
		// iDroid #43, #342. profiled -> tccd -> NanoRegistry must work
		// during data migration, and the first widget build needs chronod.
		if protected[label] || eager[label] ||
			label == "com.apple.nanoregistryd" || label == "com.apple.nanoregistrylaunchd" ||
			label == "com.apple.dasd" || label == "com.apple.systemstatusd" {
			continue
		}
		switch filepath.Base(program(job)) {
		case "assistantd", "linkd", "videocodecd", "followupd", "localizationswitcherd",
			"logd_helper", "accountsd", "dmd", "nehelper",
			"apsd", "cloudd", "identityservicesd", "locationd", "geod", "rapportd",
			"accessoryd", "mobileassetd", "biomed", "corespeechd", "findmydeviced",
			"usernotificationsd", "donotdisturbd", "liveactivitiesd", "PerfPowerTelemetryClientRegistrationService",
			"nsurlsessiond", "cdpd", "searchd", "remindd", "mobiletimerd",
			"osanalyticshelper", "ReportCrash", "ReportCrashService", "healthd", "fitnessd",
			"mediaanalysisd", "photoanalysisd", "mediaremoted", "siriknowledged",
			"passd", "homed", "duetexpertd", "Spotlight", "sharingd", "calaccessd",
			"assistant_service", "studentd", "ScreenTimeAgent", "gamecontrollerd", "weatherd", "com.apple.parsecd",
			"cameracaptured", "PerfPowerTelemetryClientRegistrationService.xpc", "mediaplaybackd":
			delete(jobs, key)
			omitted++
		}
	}
	return omitted
}
