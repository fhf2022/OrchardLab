// SPDX-License-Identifier: GPL-3.0-or-later
//go:build !orchard_gpu

package main

import "errors"

func orchardGraphics(string) error { return errors.New("no guest Metal driver in this build") }
