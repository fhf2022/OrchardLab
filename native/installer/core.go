// SPDX-License-Identifier: GPL-3.0-or-later
//go:build orchard_core

package main

// No downloaded binaries are needed for the native system and display.
// This variant neither installs nor registers optional companion jobs.
const orchardHelpers = false

func orchardGuests(string) error { return nil }
