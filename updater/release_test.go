package main

import (
	"archive/zip"
	"bytes"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

type transport func(*http.Request) (*http.Response, error)

func (mock transport) RoundTrip(r *http.Request) (*http.Response, error) { return mock(r) }

func setup(t *testing.T, target string) {
	oldVersion, oldPlatform, oldRepo, oldClient := version, platform, repository, client
	t.Cleanup(func() { version, platform, repository, client = oldVersion, oldPlatform, oldRepo, oldClient })
	version, platform, repository = "1.9.0", target, "example/aperture"
}

func TestVersion(t *testing.T) {
	for _, v := range []struct {
		next         string
		newer, valid bool
	}{
		{"1.10.0", true, true}, {"1.9.1", true, true}, {"2.0.0", true, true},
		{"1.9.0", false, true}, {"0.99.9", false, true}, {"1.10.00", false, false},
		{"1.9.1-beta", false, false}, {"v1.9.1", false, false}, {"1.2", false, false},
	} {
		got, err := newer(v.next, "1.9.0")
		if got != v.newer || (err == nil) != v.valid {
			t.Errorf("%s: %v %v", v.next, got, err)
		}
	}
}

func sample(t *testing.T, value string, extra ...string) []byte {
	t.Helper()
	l := packageLayout()
	names := []string{l.marker}
	if l.entries == nil {
		names = append(names, l.main, "Contents/Info.plist", "Contents/MacOS/aperture-update")
	} else {
		for _, f := range l.entries {
			if f != "Resources" {
				names = append(names, f)
			}
		}
	}
	var buf bytes.Buffer
	output := zip.NewWriter(&buf)
	for _, name := range append(names, extra...) {
		h := &zip.FileHeader{Name: l.root + "/" + name}
		h.SetMode(0755)
		if name == "symbolic" {
			h.SetMode(os.ModeSymlink | 0777)
		}
		file, err := output.CreateHeader(h)
		if err != nil {
			t.Fatal(err)
		}
		if _, err := io.WriteString(file, value); err != nil {
			t.Fatal(err)
		}
	}
	if err := output.Close(); err != nil {
		t.Fatal(err)
	}
	return buf.Bytes()
}

func fixture(t *testing.T, data []byte) string {
	t.Helper()
	dest := filepath.Join(t.TempDir(), "release.zip")
	if err := os.WriteFile(dest, data, 0600); err != nil {
		t.Fatal(err)
	}
	return dest
}
func release(data []byte) releaseInfo {
	name := "Aperture-1.10.0-" + platform + ".zip"
	return releaseInfo{Tag: "v1.10.0", Assets: []asset{{Name: name, URL: "https://github.com/" + repository + "/releases/download/v1.10.0/" + name, State: "uploaded", Size: int64(len(data)), Digest: fmt.Sprintf("sha256:%x", sha256.Sum256(data))}}}
}
func TestReleaseValidation(t *testing.T) {
	setup(t, "Windows-x64")
	for _, change := range []func(*releaseInfo){
		func(r *releaseInfo) { r.Draft = true }, func(r *releaseInfo) { r.Prerelease = true },
		func(r *releaseInfo) { r.Assets[0].Digest = "" }, func(r *releaseInfo) { r.Assets[0].Size = maxZIP + 1 },
		func(r *releaseInfo) { r.Assets[0].Name = "other.zip" }, func(r *releaseInfo) { r.Assets[0].State = "open" },
		func(r *releaseInfo) { r.Assets[0].URL = "https://github.com/another/project" },
		func(r *releaseInfo) { r.Assets = append(r.Assets, r.Assets[0]) }, func(r *releaseInfo) { r.Tag = "1.10.0" },
	} {
		r := release([]byte("data"))
		change(&r)
		if _, _, err := selectAsset(r, "zip"); err == nil {
			t.Errorf("accepted %+v", r)
		}
	}
	for _, url := range []string{"http://github.com/", "https://github.com.evil.invalid/", "https://user@github.com/"} {
		req, _ := http.NewRequest("GET", url, nil)
		if allowed(req) {
			t.Error(url)
		}
	}
}
func TestRejectUnsafeArchives(t *testing.T) {
	setup(t, "Linux-x64")
	for _, extra := range []string{"../outside", "dir/../../outside", "Aperture", "a:b", "a\\b", "symbolic"} {
		if _, err := unpack(fixture(t, sample(t, version, extra)), t.TempDir(), version); err == nil {
			t.Error(extra)
		}
	}
	if _, err := unpack(fixture(t, sample(t, version)), t.TempDir(), "1.10.0"); err == nil {
		t.Error("wrong version installed")
	}
}

func TestLatestAndInstall(t *testing.T) {
	for _, target := range []string{"Windows-x64", "macOS-arm64", "Linux-x64"} {
		t.Run(target, func(t *testing.T) {
			setup(t, target)
			next := "1.10.0"
			archive := sample(t, next)
			info := release(archive)
			metadata, _ := json.Marshal(info)
			client = &http.Client{Transport: transport(func(req *http.Request) (*http.Response, error) {
				var body []byte
				switch req.URL.String() {
				case "https://api.github.com/repos/example/aperture/releases/latest":
					body = metadata
				case info.Assets[0].URL:
					body = archive
				default:
					t.Fatalf("unexpected URL %s", req.URL)
				}
				return &http.Response{StatusCode: 200, Body: io.NopCloser(bytes.NewReader(body))}, nil
			})}
			tag, a, err := latest("zip")
			if err != nil || tag != next {
				t.Fatal(tag, err)
			}
			corrupt := a
			corrupt.Digest = "sha256:" + strings.Repeat("a", 64)
			if err := download(corrupt, filepath.Join(t.TempDir(), "bad.zip")); err == nil {
				t.Fatal("digest mismatch accepted")
			}
			temp := t.TempDir()
			file := filepath.Join(temp, "new.zip")
			if err := download(a, file); err != nil {
				t.Fatal(err)
			}
			root, err := unpack(fixture(t, sample(t, version)), filepath.Join(temp, "existing"), version)
			if err != nil {
				t.Fatal(err)
			}
			personal := filepath.Join(filepath.Dir(root), "session.aproj")
			if platform != "macOS-arm64" {
				personal = filepath.Join(root, "session.aproj")
			}
			if err := os.WriteFile(personal, []byte("mine"), 0600); err != nil {
				t.Fatal(err)
			}
			stage, err := unpack(file, filepath.Join(temp, "stage"), tag)
			if err != nil {
				t.Fatal(err)
			}
			if _, err := replace(root, stage, func(string) error { return errors.New("cannot start") }); err == nil {
				t.Fatal("expected rollback")
			}
			if err := verify(root, version); err != nil {
				t.Fatal(err)
			}
			backup, err := replace(root, stage, func(dir string) error { return verify(dir, tag) })
			if err != nil {
				t.Fatal(err)
			}
			if platform == "macOS-arm64" {
				backup = filepath.Join(backup, filepath.Base(root))
			}
			if err := verify(backup, version); err != nil {
				t.Fatal(err)
			}
			if data, _ := os.ReadFile(personal); string(data) != "mine" {
				t.Fatal("user file changed")
			}
		})
	}
}

// The release build can also supply the real three platform ZIP files.
func TestBuiltPackages(t *testing.T) {
	dir := os.Getenv("APERTURE_RELEASE_DIR")
	if dir == "" {
		t.Skip("no packaged release provided")
	}
	for _, target := range []string{"macOS-arm64", "Windows-x64", "Linux-x64"} {
		t.Run(target, func(t *testing.T) {
			setup(t, target)
			want := os.Getenv("APERTURE_VERSION")
			root, err := unpack(filepath.Join(dir, "Aperture-"+want+"-"+target+".zip"), t.TempDir(), want)
			if err != nil {
				t.Fatal(err)
			}
			if target == "macOS-arm64" {
				if err := checkPackage(root); err != nil {
					t.Fatal(err)
				}
			}
		})
	}
}

func TestUpdateLanguage(t *testing.T) {
	previous := english
	t.Cleanup(func() { english = previous })
	english = false
	if updateTitle() != "Апертура · Обновление" {
		t.Fatal(updateTitle())
	}
	english = true
	if updateTitle() != "Aperture · Update" {
		t.Fatal(updateTitle())
	}
}

func TestManagedPackageSelection(t *testing.T) {
	for _, example := range []struct{ platform, kind string }{{"Windows-x64", "msi"}, {"Linux-x64", "deb"}} {
		t.Run(example.platform, func(t *testing.T) {
			setup(t, example.platform)
			root := t.TempDir()
			resources := filepath.Join(root, "Resources")
			if err := os.Mkdir(resources, 0755); err != nil {
				t.Fatal(err)
			}
			if kind, err := packageType(root); err != nil || kind != "zip" {
				t.Fatal(kind, err)
			}
			file := filepath.Join(resources, "Installation")
			if err := os.WriteFile(file, []byte(example.kind+"\n"), 0644); err != nil {
				t.Fatal(err)
			}
			kind, err := packageType(root)
			if err != nil || kind != example.kind {
				t.Fatal(kind, err)
			}
			info := release([]byte("test package"))
			if _, _, err := selectAsset(info, kind); err == nil {
				t.Fatal("a ZIP cannot replace a managed installation")
			}
			installer := info.Assets[0]
			installer.Name = strings.TrimSuffix(installer.Name, "zip") + kind
			installer.URL = strings.TrimSuffix(installer.URL, "zip") + kind
			info.Assets = append(info.Assets, installer)
			if _, got, err := selectAsset(info, kind); err != nil || got != installer {
				t.Fatal(got, err)
			}
			if err := os.WriteFile(file, []byte("unknown"), 0644); err != nil {
				t.Fatal(err)
			}
			if _, err := packageType(root); err == nil {
				t.Fatal("unrecognized installation type")
			}
		})
	}
}
