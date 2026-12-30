// SPDX-License-Identifier: GPL-3.0-or-later
package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/blacktop/go-plist"
)

const testApp = "cn.fhf.orchardprobe"

func putDocumentPlist(t *testing.T, path string, obj any) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
		t.Fatal(err)
	}
	b, err := plist.Marshal(obj, plist.BinaryFormat)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, b, 0644); err != nil {
		t.Fatal(err)
	}
}

func documentFixture(t *testing.T) (root, info, docs string) {
	t.Helper()
	root = t.TempDir()
	bundle := filepath.Join(root, "private", "var", "containers", "Bundle", "Application", "658D60F5-ACF1-484F-9BB4-6A274D18D8C0")
	data := filepath.Join(root, "private", "var", "mobile", "Containers", "Data", "Application", "CD9F47CC-C3C3-48D9-A5A1-2120E2439EDA")
	putDocumentPlist(t, filepath.Join(bundle, shareMeta), documentMetadata{testApp, 1})
	putDocumentPlist(t, filepath.Join(data, shareMeta), documentMetadata{testApp, 2})
	info = filepath.Join(bundle, "Demo.app", "Info.plist")
	putDocumentPlist(t, info, documentInfo{testApp, "Demo", "文稿应用", true})
	docs = filepath.Join(data, "Documents")
	if err := os.Mkdir(docs, 0755); err != nil {
		t.Fatal(err)
	}
	return root, info, docs
}

func TestDeclaredDocuments(t *testing.T) {
	root, info, docs := documentFixture(t)
	if got := shareRequest(root, 6, nil, "\n", 0); got != "ok\n"+testApp+"\t文稿应用" {
		t.Fatal(got)
	}
	if got := shareRequest(root, 0, nil, testApp+"\n", 0); got != "ok" {
		t.Fatal(got)
	}
	checkFiles(t, docs)
	msg := "中文测试\n🙂\nEnglish"
	got := shareRequest(root, 4, nil, testApp+"\n"+msg, 16384)
	if !strings.HasPrefix(got, "ok\nOrchard-") {
		t.Fatal(got)
	}
	name := got[3:]
	if got := shareRequest(root, 3, nil, testApp+"\n"+name, 0); got != "ok\n"+msg {
		t.Fatal(got)
	}
	checkFiles(t, docs, shareFolder)
	checkFiles(t, filepath.Join(docs, shareFolder), name)
	for _, invalid := range []documentInfo{{testApp, "Demo", "Offline", false}, {"other.app", "", "", true}} {
		putDocumentPlist(t, info, invalid)
		if got := shareRequest(root, 3, nil, testApp+"\n"+name, 0); got != "app" {
			t.Fatal("sharing opt-out or changed ID ignored", got)
		}
		if got := shareRequest(root, 6, nil, "\n", 0); got != "ok" {
			t.Fatal("unexpected app", got)
		}
	}
}

func TestDocumentRegistration(t *testing.T) {
	root, _, docs := documentFixture(t)
	for _, request := range []string{"", "no-id", "../dir\nsecret", "a/b\nx", ".\n", "a..b\n", "a.b\n" + strings.Repeat("x", 16385)} {
		if got := shareRequest(root, 4, nil, request, 1<<20); got != "input" {
			t.Fatal("accepted invalid request", got)
		}
	}
	for _, action := range []int{5, 6, 7} {
		if got := shareRequest(root, action, nil, testApp+"\n", 0); got != "input" {
			t.Fatal("unavailable action", got)
		}
	}
	data := filepath.Dir(docs)
	putDocumentPlist(t, filepath.Join(data, shareMeta), documentMetadata{testApp, 1})
	if got := shareRequest(root, 4, nil, testApp+"\n禁止", 65536); got != "app" {
		t.Fatal("wrong class", got)
	}
	putDocumentPlist(t, filepath.Join(data, shareMeta), documentMetadata{testApp, 2})
	other := filepath.Join(filepath.Dir(data), "AC14F232-7D8C-410F-9268-9694031F3FF0")
	putDocumentPlist(t, filepath.Join(other, shareMeta), documentMetadata{testApp, 2})
	if got := shareRequest(root, 4, nil, testApp+"\n禁止", 65536); got != "app" {
		t.Fatal("duplicate data", got)
	}
	checkFiles(t, docs)
	local, _ := makeStorage(t)
	if got := shareRequest(local, 0, nil, "\n", 0); got != "ok" {
		t.Fatal("local fallback", got)
	}
}
