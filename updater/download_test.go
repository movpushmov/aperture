package main

import (
	"bytes"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func testResponse(status int, in io.Reader, span string) *http.Response {
	hdr := make(http.Header)
	if span != "" {
		hdr.Set("Content-Range", span)
	}
	return &http.Response{StatusCode: status, Header: hdr, Body: io.NopCloser(in), ContentLength: -1}
}

type stall struct {
	req *http.Request
	t   *testing.T
}

func (s stall) Read([]byte) (int, error) {
	select {
	case <-s.req.Context().Done():
		return 0, s.req.Context().Err()
	case <-time.After(3 * time.Second):
		s.t.Error("stalled response was not cancelled")
		return 0, io.ErrNoProgress
	}
}

func TestResumeDownload(t *testing.T) {
	for _, mode := range []string{"resume", "no-range", "stalled", "repeated"} {
		t.Run(mode, func(t *testing.T) {
			setup(t, "Linux-x64")
			data := []byte("abcdefgh")
			a := release(data).Assets[0]
			path := filepath.Join(t.TempDir(), "test")
			calls := 0
			client = &http.Client{Transport: transport(func(req *http.Request) (*http.Response, error) {
				calls++
				if _, fixed := req.Context().Deadline(); fixed {
					t.Fatal("progress must not have an overall deadline")
				}
				if req.URL.String() != a.URL || req.Header.Get("Accept-Encoding") != "identity" {
					t.Fatal(req.URL, req.Header)
				}
				switch calls {
				case 1:
					if req.Header.Get("Range") != "" {
						t.Fatal(req.Header)
					}
					first := bytes.NewReader(data[:3])
					if mode == "stalled" {
						return testResponse(200, io.MultiReader(first, stall{req, t}), ""), nil
					}
					return testResponse(200, first, ""), nil
				case 2:
					if req.Header.Get("Range") != "bytes=3-" {
						t.Fatal(req.Header)
					}
					if mode == "no-range" {
						return testResponse(200, bytes.NewReader(data), ""), nil
					}
					if mode == "repeated" {
						return testResponse(206, bytes.NewReader(data[3:5]), "bytes 3-7/8"), nil
					}
					return testResponse(206, bytes.NewReader(data[3:]), "bytes 3-7/8"), nil
				case 3:
					if mode != "repeated" || req.Header.Get("Range") != "bytes=5-" {
						t.Fatal(req.Header)
					}
					return testResponse(206, bytes.NewReader(data[5:]), "bytes 5-7/8"), nil
				default:
					t.Fatal("unexpected retry")
					return nil, io.EOF
				}
			})}
			if err := downloadWithTimeout(a, path, 50*time.Millisecond, 0); err != nil {
				t.Fatal(err)
			}
			got, err := os.ReadFile(path)
			if err != nil || !bytes.Equal(got, data) {
				t.Fatal(err, string(got))
			}
			want := 2
			if mode == "repeated" {
				want = 3
			}
			if calls != want {
				t.Fatal("attempts", calls)
			}
		})
	}
}

func TestRejectInvalidResume(t *testing.T) {
	for _, tc := range []struct {
		name, span, body string
		status           int
	}{
		{"missing", "", "defgh", 206},
		{"duplicate", "bytes 3-7/8", "defgh", 206},
		{"encoded", "bytes 3-7/8", "defgh", 206},
		{"partial length", "bytes 3-7/8", "defgh", 206},
		{"overlap", "bytes 2-7/8", "defgh", 206},
		{"gap", "bytes 4-7/8", "defgh", 206},
		{"changed length", "bytes 3-7/9", "defgh", 206},
		{"short range", "bytes 3-6/8", "defgh", 206},
		{"overrun", "bytes 3-7/8", "defghi", 206},
		{"wrong digest", "bytes 3-7/8", "fghij", 206},
		{"unexpected full range", "bytes 0-7/8", "abcdefgh", 200},
		{"range rejected", "", "", 416},
	} {
		t.Run(tc.name, func(t *testing.T) {
			setup(t, "Windows-x64")
			a := release([]byte("abcdefgh")).Assets[0]
			path := filepath.Join(t.TempDir(), "update")
			calls := 0
			client = &http.Client{Transport: transport(func(req *http.Request) (*http.Response, error) {
				calls++
				if calls == 1 {
					return testResponse(200, strings.NewReader("abc"), ""), nil
				}
				response := testResponse(tc.status, strings.NewReader(tc.body), tc.span)
				switch tc.name {
				case "duplicate":
					response.Header.Add("Content-Range", tc.span)
				case "encoded":
					response.Header.Set("Content-Encoding", "gzip")
				case "partial length":
					response.ContentLength = 6
				}
				return response, nil
			})}
			if err := downloadWithTimeout(a, path, time.Second, 0); err == nil || calls != 2 {
				t.Error(err, calls)
			}
			if _, err := os.Stat(path); !os.IsNotExist(err) {
				t.Fatal("left failed download", err)
			}
		})
	}
}

func TestDownloadFailure(t *testing.T) {
	setup(t, "macOS-arm64")
	path := filepath.Join(t.TempDir(), "test")
	a := release([]byte("test")).Assets[0]
	calls := 0
	client = &http.Client{Transport: transport(func(req *http.Request) (*http.Response, error) {
		calls++
		return nil, io.ErrUnexpectedEOF
	})}
	err := downloadWithTimeout(a, path, time.Second, 0)
	if err == nil || strings.Contains(err.Error(), "SHA") || calls != 4 {
		t.Fatal(err, calls)
	}
	if _, e := os.Stat(path); !os.IsNotExist(e) {
		t.Fatal(e)
	}
	if err := os.WriteFile(path, []byte("keep"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := downloadWithTimeout(a, path, time.Second, 0); err == nil {
		t.Fatal("used a pre-existing file")
	}
	if got, err := os.ReadFile(path); err != nil || string(got) != "keep" || calls != 4 {
		t.Fatal(err, string(got), calls)
	}
}

func TestDownloadRedirectPolicy(t *testing.T) {
	setup(t, "macOS-arm64")
	a := release([]byte("test")).Assets[0]
	path := filepath.Join(t.TempDir(), "test")
	calls := 0
	client = &http.Client{CheckRedirect: client.CheckRedirect, Transport: transport(func(r *http.Request) (*http.Response, error) {
		calls++
		if r.URL.String() != a.URL {
			t.Fatal("unexpected host")
		}
		res := testResponse(302, strings.NewReader(""), "")
		res.Header.Set("Location", "https://example.invalid/package.zip?private-token")
		return res, nil
	})}
	if err := downloadWithTimeout(a, path, time.Second, 0); err == nil || strings.Contains(err.Error(), "private-token") || calls != 1 {
		t.Fatal(err, calls)
	}
}
