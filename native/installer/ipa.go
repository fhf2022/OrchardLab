// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"archive/zip"
	"crypto/rand"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"os"
	"path"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/blacktop/go-plist"
)

const (
	ipaInbox    = "private/var/mobile/Media/iDroidInbox"
	ipaJobs     = "private/var/idroid/install-jobs"
	ipaMaxBytes = 4 << 30
)

var (
	errIPAFormat = errors.New("invalid IPA")
	errIPAPath   = errors.New("unsafe IPA member")
	errIPASize   = errors.New("IPA exceeds staging budget")
)

// Layout shared with iDroid's InstallJobs.java. The guest is the only
// writer of the receipt and the only owner of installation transactions.
func ipaID() string {
	var b [16]byte
	rand.Read(b[:])
	b[6] = (b[6] & 0x0f) | 0x40
	b[8] = (b[8] & 0x3f) | 0x80
	return strings.Replace(time.Now().UTC().Format("20060102-150405.000"), ".", "-", 1) +
		fmt.Sprintf("-%x-%x-%x-%x-%x", b[:4], b[4:6], b[6:8], b[8:10], b[10:])
}

func ipaExtract(input io.ReaderAt, size int64, dst *os.Root, allowance uint64) error {
	if size <= 0 || size > ipaMaxBytes {
		return errIPASize
	}
	z, err := zip.NewReader(input, size)
	if err != nil {
		return errIPAFormat
	}
	if len(z.File) > 65536 {
		return errIPASize
	}
	var app string
	var total uint64
	members := make(map[string]bool)
	for _, item := range z.File {
		if !strings.HasPrefix(item.Name, "Payload/") {
			continue
		}
		name := strings.TrimSuffix(item.Name, "/")
		if !fs.ValidPath(name) || strings.ContainsAny(name, "\\\x00:") || !utf8.ValidString(name) ||
			len(name) > 1024 || item.Flags&1 != 0 {
			return errIPAPath
		}
		parts := strings.Split(name, "/")
		if len(parts) < 2 || strings.HasPrefix(parts[1], "._") || strings.HasPrefix(path.Base(name), "._") ||
			!strings.HasSuffix(parts[1], ".app") {
			continue
		}
		if app != "" && app != parts[1] || len(parts[1]) <= 4 {
			return errIPAFormat
		}
		app = parts[1]
		if item.Mode().IsDir() {
			continue
		}
		if !item.Mode().IsRegular() || len(parts) < 3 || members[name] {
			return errIPAPath
		}
		if item.UncompressedSize64 > ipaMaxBytes-total || item.UncompressedSize64 > allowance-total ||
			(len(parts) == 3 && parts[2] == "Info.plist" && item.UncompressedSize64 > 16<<20) {
			return errIPASize
		}
		total += item.UncompressedSize64
		members[name] = true
	}
	if app == "" {
		return errIPAFormat
	}
	buf := make([]byte, 128<<10)
	for _, item := range z.File {
		if !members[item.Name] {
			continue
		}
		if err := dst.MkdirAll(path.Dir(item.Name), 0755); err != nil {
			return err
		}
		if err := ipaWrite(item, dst, buf); err != nil {
			return err
		}
	}
	prefix := "Payload/" + app + "/"
	data, err := dst.ReadFile(prefix + "Info.plist")
	var info map[string]any
	if err != nil {
		return errIPAFormat
	}
	if _, err = plist.Unmarshal(data, &info); err != nil {
		return errIPAFormat
	}
	exe, _ := info["CFBundleExecutable"].(string)
	id, _ := info["CFBundleIdentifier"].(string)
	if id == "" || !members[prefix+exe] || path.Base(exe) != exe {
		return errIPAFormat
	}
	return nil
}

func ipaWrite(item *zip.File, dst *os.Root, buf []byte) error {
	in, err := item.Open()
	if err != nil {
		return errIPAFormat
	}
	defer in.Close()
	file, err := dst.OpenFile(item.Name, os.O_CREATE|os.O_WRONLY|os.O_EXCL, 0644)
	if err != nil {
		return err
	}
	n := int64(item.UncompressedSize64)
	written, err := io.CopyBuffer(file, io.LimitReader(in, n+1), buf)
	closeErr := file.Close()
	if err != nil {
		return err
	}
	if written != n {
		return errIPAFormat
	}
	return closeErr
}

func ipaStage(volume string, file *os.File, allowance uint64) (string, error) {
	stat, err := file.Stat()
	if err != nil || !stat.Mode().IsRegular() {
		return "", errIPAFormat
	}
	root, err := os.OpenRoot(volume)
	if err != nil {
		return "", err
	}
	defer root.Close()
	for _, dir := range []string{ipaJobs, ipaInbox} {
		if err = root.MkdirAll(dir, 0755); err != nil {
			return "", err
		}
	}
	id := ipaID()
	part, dest, marker := ipaInbox+"/"+id+".part", ipaInbox+"/"+id, ipaJobs+"/"+id
	if err = root.Mkdir(part, 0700); err != nil {
		return "", err
	}
	defer root.RemoveAll(part)
	stage, err := root.OpenRoot(part)
	if err != nil {
		return "", err
	}
	err = ipaExtract(file, stat.Size(), stage, allowance)
	stage.Close()
	if err != nil {
		return "", err
	}
	// Publish a marker first. The guest keeps the receipt in .results/id.
	job, err := root.OpenFile(marker, os.O_CREATE|os.O_WRONLY|os.O_EXCL, 0600)
	if err != nil {
		return "", err
	}
	_, err = fmt.Fprintf(job, "OrchardLab.ipa\n%d\nqueued\n", stat.Size())
	if closeErr := job.Close(); err == nil {
		err = closeErr
	}
	if err == nil {
		err = root.Rename(part, dest)
	}
	if err != nil {
		root.Remove(marker)
		return "", err
	}
	return id, nil
}
