// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"os"
	"syscall"

	"golang.org/x/sys/unix"
)

const shareReadFlags = syscall.O_NOFOLLOW | syscall.O_NONBLOCK

// HarmonyOS app storage can reject hard links. Use the same directory
// descriptor for both leaf names, with an atomic no-replace rename. Never
// fall back to a rename that can overwrite a file created during the copy.
func sharePublish(dir *os.Root, from, to string) error {
	f, err := dir.Open(".")
	if err != nil {
		return err
	}
	defer f.Close()
	fd := int(f.Fd())
	return unix.Renameat2(fd, from, fd, to, unix.RENAME_NOREPLACE)
}

func shareSingleLink(_ *os.File, info os.FileInfo) bool {
	st, ok := info.Sys().(*syscall.Stat_t)
	return ok && st.Nlink == 1
}
