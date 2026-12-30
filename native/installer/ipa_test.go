// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"archive/zip"
	"bytes"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"
)

const payload = "Payload/Sample.app/"
const fixtureInfo = `<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>test.orchard.sample</string>
<key>CFBundleExecutable</key><string>Sample</string>
</dict></plist>`

type ipaFixture struct {
	path, data string
	mode       fs.FileMode
}

func makeIPA(t *testing.T, files []ipaFixture) []byte {
	t.Helper()
	var data bytes.Buffer
	z := zip.NewWriter(&data)
	for _, f := range files {
		header := zip.FileHeader{Name: f.path, Method: zip.Store}
		header.SetMode(f.mode)
		w, err := z.CreateHeader(&header)
		if err != nil {
			t.Fatal(err)
		}
		if _, err = w.Write([]byte(f.data)); err != nil {
			t.Fatal(err)
		}
	}
	if err := z.Close(); err != nil {
		t.Fatal(err)
	}
	return data.Bytes()
}

func sampleIPA() []ipaFixture {
	return []ipaFixture{
		{"Payload/", "", fs.ModeDir | 0755},
		{payload + "Info.plist", fixtureInfo, 0644},
		{payload + "Sample", "executable-contents", 0755},
		{payload + "zh-Hans.lproj/测试.strings", "你好", 0644},
		{"__MACOSX/junk", "junk", 0644},
	}
}

func submitIPA(t *testing.T, data []byte, allowance uint64) (dir, id string, err error) {
	t.Helper()
	dir = t.TempDir()
	input, err := os.CreateTemp(t.TempDir(), "*.ipa")
	if err != nil {
		t.Fatal(err)
	}
	defer input.Close()
	if _, err = input.Write(data); err != nil {
		t.Fatal(err)
	}
	// ReaderAt must work independently of the offset on the selected fd.
	id, err = ipaStage(dir, input, allowance)
	return
}

func checkFiles(t *testing.T, dir string, entries ...string) {
	t.Helper()
	found, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	if len(found) != len(entries) {
		t.Fatalf("%s: expected %v, got %v", dir, entries, found)
	}
	for i, e := range entries {
		if found[i].Name() != e {
			t.Fatalf("unexpected entry %s", found[i].Name())
		}
	}
}

func TestIPAStage(t *testing.T) {
	raw := makeIPA(t, sampleIPA())
	dir, id, err := submitIPA(t, raw, 1<<20)
	if err != nil {
		t.Fatal(err)
	}
	if !regexp.MustCompile(`^[0-9]{8}-[0-9]{6}-[0-9]{3}-[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$`).MatchString(id) || len(id) != 56 || id == ipaID() {
		t.Fatalf("invalid install ID %q", id)
	}
	checkFiles(t, filepath.Join(dir, ipaJobs), id)
	checkFiles(t, filepath.Join(dir, ipaInbox), id)
	checkFiles(t, filepath.Join(dir, ipaInbox, id), "Payload")
	data, err := os.ReadFile(filepath.Join(dir, ipaJobs, id))
	if err != nil || string(data) != fmt.Sprintf("OrchardLab.ipa\n%d\nqueued\n", len(raw)) {
		t.Fatalf("marker %q: %v", data, err)
	}
	for _, f := range sampleIPA()[1:4] {
		d, err := os.ReadFile(filepath.Join(dir, ipaInbox, id, f.path))
		if err != nil || string(d) != f.data {
			t.Errorf("member %s: %v", f.path, err)
		}
	}
}

func TestIPAReject(t *testing.T) {
	with := func(f ipaFixture) []byte { return makeIPA(t, append(sampleIPA(), f)) }
	malformed := sampleIPA()
	malformed[1].data = "bad plist"
	missing := sampleIPA()
	missing[1].data = strings.Replace(fixtureInfo, ">Sample<", ">Hidden<", 1)
	damaged := makeIPA(t, sampleIPA())
	damaged[bytes.Index(damaged, []byte("executable-contents"))] ^= 1
	for _, tc := range []struct {
		name      string
		data      []byte
		allowance uint64
		cause     error
	}{
		{"parent", with(ipaFixture{payload + "../../outside", "a", 0644}), 4096, errIPAPath},
		{"backslash", with(ipaFixture{payload + "unsafe\\path", "a", 0644}), 4096, errIPAPath},
		{"symlink", with(ipaFixture{payload + "ln", "Sample", fs.ModeSymlink | 0777}), 4096, errIPAPath},
		{"duplicate", with(ipaFixture{payload + "Sample", "b", 0755}), 4096, errIPAPath},
		{"multiple", with(ipaFixture{"Payload/Other.app/Stub", "b", 0644}), 4096, errIPAFormat},
		{"budget", makeIPA(t, sampleIPA()), uint64(len(fixtureInfo) + 1), errIPASize},
		{"missing", makeIPA(t, missing), 4096, errIPAFormat},
		{"metadata", makeIPA(t, malformed), 4096, errIPAFormat},
		{"damaged", damaged, 4096, zip.ErrChecksum},
		{"truncated", damaged[:len(damaged)-9], 4096, errIPAFormat},
	} {
		t.Run(tc.name, func(t *testing.T) {
			dir, id, err := submitIPA(t, tc.data, tc.allowance)
			if id != "" || !errors.Is(err, tc.cause) {
				t.Fatalf("id=%s got %v, expected %v", id, err, tc.cause)
			}
			checkFiles(t, filepath.Join(dir, ipaJobs))
			checkFiles(t, filepath.Join(dir, ipaInbox))
		})
	}
}
