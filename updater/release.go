// The updater is a separate process. It can finish an installation after
// the editor and all of its native libraries have been closed.
package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"regexp"
	"strconv"
	"strings"
	"time"
)

var version, repository, platform string // supplied by the release build

const maxZIP = 512 << 20

type releaseInfo struct {
	Tag        string  `json:"tag_name"`
	Prerelease bool    `json:"prerelease"`
	Draft      bool    `json:"draft"`
	Assets     []asset `json:"assets"`
}
type asset struct {
	Name   string `json:"name"`
	URL    string `json:"browser_download_url"`
	Size   int64  `json:"size"`
	State  string `json:"state"`
	Digest string `json:"digest"`
}

var semver = regexp.MustCompile(`^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})$`)

func newer(candidate, current string) (bool, error) {
	if !semver.MatchString(candidate) || !semver.MatchString(current) {
		return false, errors.New(localize("Некорректный номер релиза", "Invalid release version"))
	}
	left, right := strings.Split(candidate, "."), strings.Split(current, ".")
	for i := range left {
		a, _ := strconv.Atoi(left[i])
		b, _ := strconv.Atoi(right[i])
		if a != b {
			return a > b, nil
		}
	}
	return false, nil
}

func selectAsset(info releaseInfo, kind string) (string, asset, error) {
	if info.Draft || info.Prerelease || !strings.HasPrefix(info.Tag, "v") {
		return "", asset{}, errors.New(localize("Релиз не является стабильным", "This is not a stable release"))
	}
	next := strings.TrimPrefix(info.Tag, "v")
	ok, err := newer(next, version)
	if err != nil || !ok {
		return "", asset{}, err
	}
	name := "Aperture-" + next + "-" + platform + "." + kind
	want := "https://github.com/" + repository + "/releases/download/" + info.Tag + "/" + name
	var chosen asset
	for _, a := range info.Assets {
		if a.Name != name {
			continue
		}
		digest, err := hex.DecodeString(strings.TrimPrefix(a.Digest, "sha256:"))
		if chosen.Name != "" || a.URL != want || a.State != "uploaded" || a.Size <= 0 || a.Size > maxZIP ||
			!strings.HasPrefix(a.Digest, "sha256:") || err != nil || len(digest) != sha256.Size {
			return "", asset{}, errors.New(localize("Не удалось подтвердить данные архива на GitHub", "Could not verify the GitHub archive metadata"))
		}
		chosen = a
	}
	if chosen.Name == "" {
		return "", asset{}, errors.New(localize("В последнем релизе нет сборки для ", "The latest release has no build for ") + platform)
	}
	return next, chosen, nil
}

func allowed(req *http.Request) bool {
	if req.URL.Scheme != "https" || req.URL.User != nil {
		return false
	}
	switch req.URL.Host {
	case "api.github.com", "github.com", "release-assets.githubusercontent.com", "objects.githubusercontent.com":
		return true
	}
	return false
}

var client = &http.Client{Timeout: 20 * time.Minute, CheckRedirect: func(req *http.Request, via []*http.Request) error {
	if len(via) > 5 || !allowed(req) {
		return errors.New(localize("Недопустимое перенаправление", "Invalid redirect"))
	}
	return nil
}}

func get(url string, metadata bool) (io.ReadCloser, error) {
	request, err := http.NewRequest(http.MethodGet, url, nil)
	if err != nil || !allowed(request) {
		return nil, errors.New(localize("Недопустимый адрес релиза", "Invalid release URL"))
	}
	request.Header.Set("User-Agent", "Aperture/"+version)
	httpClient := *client
	if metadata {
		request.Header.Set("Accept", "application/vnd.github+json")
		httpClient.Timeout = 25 * time.Second
	}
	response, err := httpClient.Do(request)
	if err != nil {
		return nil, errors.New(localize("Не удалось связаться с GitHub. Проверьте подключение к сети.", "Could not reach GitHub. Check your network connection."))
	}
	if response.StatusCode != http.StatusOK {
		response.Body.Close()
		if response.StatusCode == 404 && metadata {
			return nil, errors.New(localize("Стабильный релиз на GitHub пока недоступен.", "No stable GitHub release is available yet."))
		}
		return nil, fmt.Errorf(localize("GitHub вернул HTTP %d", "GitHub returned HTTP %d"), response.StatusCode)
	}
	return response.Body, nil
}
func latest(kind string) (string, asset, error) {
	body, err := get("https://api.github.com/repos/"+repository+"/releases/latest", true)
	if err != nil {
		return "", asset{}, err
	}
	defer body.Close()
	data, err := io.ReadAll(io.LimitReader(body, (2<<20)+1))
	var info releaseInfo
	if err != nil || len(data) > 2<<20 || json.Unmarshal(data, &info) != nil {
		return "", asset{}, errors.New(localize("Не удалось прочитать описание релиза", "Could not read the release metadata"))
	}
	return selectAsset(info, kind)
}
func download(a asset, dest string) error {
	body, err := get(a.URL, false)
	if err != nil {
		return err
	}
	defer body.Close()
	file, err := os.OpenFile(dest, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return err
	}
	sum := sha256.New()
	n, copyErr := io.Copy(io.MultiWriter(file, sum), io.LimitReader(body, a.Size+1))
	err = file.Close()
	if err != nil {
		return err
	}
	if copyErr != nil || n != a.Size || a.Digest != "sha256:"+hex.EncodeToString(sum.Sum(nil)) {
		return errors.New(localize("Размер или SHA-256 файла не совпадает с данными GitHub", "The file size or SHA-256 does not match GitHub"))
	}
	return nil
}
