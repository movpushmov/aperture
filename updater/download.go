package main

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"hash"
	"io"
	"net/http"
	"os"
	"time"
)

// Installer and ZIP downloads share a single, exclusively created file.
// Resume only bytes written during this operation, never an existing file.
type downloadState struct {
	file   *os.File
	sum    hash.Hash
	offset int64
}

var errInterrupted = errors.New("interrupted transfer")

func download(a asset, dest string) error {
	return downloadWithTimeout(a, dest, 90*time.Second, time.Second)
}

func downloadWithTimeout(a asset, dest string, idle, backoff time.Duration) (err error) {
	if a.Size <= 0 || a.Size > maxZIP {
		return errors.New(localize("Неверный размер обновления", "Invalid update size"))
	}
	f, err := os.OpenFile(dest, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return err
	}
	defer func() {
		if closeErr := f.Close(); err == nil {
			err = closeErr
		}
		if err != nil {
			os.Remove(dest)
		}
	}()

	part := downloadState{file: f, sum: sha256.New()}
	for attempt := 0; ; attempt++ {
		err = part.receive(a, idle)
		if err != errInterrupted {
			break
		}
		if attempt >= 3 || part.offset == a.Size {
			return errors.New(localize("Загрузка прервалась. Проверьте подключение и повторите попытку.",
				"Download interrupted. Check your connection and try again."))
		}
		time.Sleep(backoff << attempt)
	}
	if err != nil {
		return err
	}
	if part.offset != a.Size || a.Digest != "sha256:"+hex.EncodeToString(part.sum.Sum(nil)) {
		return errors.New(localize("Размер или SHA-256 файла не совпадает с данными GitHub", "The file size or SHA-256 does not match GitHub"))
	}
	return nil
}

func (part *downloadState) receive(a asset, idle time.Duration) error {
	// Bound an unresponsive server, not the total time spent receiving data.
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	req, err := githubRequest(ctx, a.URL)
	if err != nil {
		return err
	}
	// Use the original GitHub URL for each attempt. Its signed redirect can expire.
	req.Header.Set("Accept-Encoding", "identity")
	if part.offset != 0 {
		req.Header.Set("Range", fmt.Sprintf("bytes=%d-", part.offset))
	}
	timer := time.AfterFunc(idle, cancel)
	defer timer.Stop()
	resp, err := client.Do(req)
	if err != nil {
		if errors.Is(err, errInvalidRedirect) {
			return errors.New(localize("Недопустимое перенаправление", "Invalid redirect"))
		}
		return errInterrupted
	}
	defer resp.Body.Close()
	badRange := errors.New(localize("GitHub вернул неожиданный диапазон байтов", "GitHub returned an unexpected byte range"))
	switch resp.StatusCode {
	case http.StatusOK:
		if len(resp.Header.Values("Content-Range")) != 0 {
			return badRange
		}
		if part.offset != 0 {
			// A server can ignore Range. Never append a full response to a prefix.
			if err := part.file.Truncate(0); err != nil {
				return err
			}
			if _, err := part.file.Seek(0, io.SeekStart); err != nil {
				return err
			}
			part.offset = 0
			part.sum.Reset()
		}
	case http.StatusPartialContent:
		want := fmt.Sprintf("bytes %d-%d/%d", part.offset, a.Size-1, a.Size)
		if part.offset == 0 || len(resp.Header.Values("Content-Range")) != 1 || resp.Header.Get("Content-Range") != want {
			return badRange
		}
	default:
		return fmt.Errorf(localize("GitHub вернул HTTP %d", "GitHub returned HTTP %d"), resp.StatusCode)
	}
	if enc := resp.Header.Values("Content-Encoding"); len(enc) > 1 || len(enc) == 1 && enc[0] != "identity" {
		return badRange
	}
	if resp.ContentLength > 0 && resp.ContentLength != a.Size-part.offset {
		return badRange
	}
	buf := make([]byte, 64<<10)
	for {
		n, readErr := resp.Body.Read(buf)
		if n > 0 {
			if int64(n) > a.Size-part.offset {
				return badRange
			}
			timer.Reset(idle)
			if _, err := part.file.Write(buf[:n]); err != nil {
				return err
			}
			part.sum.Write(buf[:n])
			part.offset += int64(n)
		}
		if readErr == io.EOF && part.offset == a.Size {
			return nil
		}
		if readErr != nil || ctx.Err() != nil {
			return errInterrupted
		}
	}
}
