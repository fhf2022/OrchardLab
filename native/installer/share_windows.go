// SPDX-License-Identifier: GPL-3.0-or-later
// Host verification of the same file rules with Windows file handles.
package main

import (
	"os"
	"syscall"
)

const shareReadFlags = 0

func sharePublish(dir *os.Root, from, to string) error {
	return dir.Link(from, to)
}

func shareSingleLink(f *os.File, _ os.FileInfo) bool {
	var info syscall.ByHandleFileInformation
	return syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()), &info) == nil && info.NumberOfLinks == 1
}
