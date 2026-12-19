// Package applog provides bounded, rotated local log files under the app data
// directory so crash traces and runtime errors survive restarts without
// unbounded disk growth.
package applog

import (
	"fmt"
	"io"
	"log"
	"os"
	"path/filepath"
	"sync"
	"time"
)

const (
	// DefaultMaxBytes caps each log file at 1 MiB.
	DefaultMaxBytes int64 = 1 << 20
	// DefaultMaxBackups keeps up to 3 rotated backups per component
	// (e.g. name.log.1, name.log.2, name.log.3).
	DefaultMaxBackups = 3
)

// LogsDir returns the rotated logs directory inside the application data dir.
func LogsDir(dataDir string) string {
	if dataDir == "" {
		return filepath.Join(os.TempDir(), "DotIsle", "logs")
	}
	return filepath.Join(dataDir, "logs")
}

// RotatingWriter is a goroutine-safe io.WriteCloser that rotates files when
// they exceed maxBytes, keeping at most maxBackups rotated copies.
type RotatingWriter struct {
	mu         sync.Mutex
	path       string
	maxBytes   int64
	maxBackups int
	file       *os.File
	size       int64
}

// NewRotatingWriter opens (or creates) a rotating log file at path.
func NewRotatingWriter(path string, maxBytes int64, maxBackups int) (*RotatingWriter, error) {
	if maxBytes <= 0 {
		maxBytes = DefaultMaxBytes
	}
	if maxBackups < 0 {
		maxBackups = 0
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return nil, err
	}
	w := &RotatingWriter{
		path:       path,
		maxBytes:   maxBytes,
		maxBackups: maxBackups,
	}
	if err := w.openLocked(); err != nil {
		return nil, err
	}
	return w, nil
}

func (w *RotatingWriter) openLocked() error {
	f, err := os.OpenFile(w.path, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o600)
	if err != nil {
		return err
	}
	var size int64
	if info, err := f.Stat(); err == nil {
		size = info.Size()
	}
	w.file = f
	w.size = size
	return nil
}

// Write appends p to the active log file, rotating first if the write would
// push the file over maxBytes.
func (w *RotatingWriter) Write(p []byte) (int, error) {
	w.mu.Lock()
	defer w.mu.Unlock()

	if w.file == nil {
		if err := w.openLocked(); err != nil {
			return 0, err
		}
	}
	if w.size > 0 && w.size+int64(len(p)) > w.maxBytes {
		if err := w.rotateLocked(); err != nil {
			return 0, err
		}
	}
	n, err := w.file.Write(p)
	w.size += int64(n)
	return n, err
}

func (w *RotatingWriter) rotateLocked() error {
	if w.file != nil {
		_ = w.file.Close()
		w.file = nil
	}
	if err := rotateFiles(w.path, w.maxBackups); err != nil {
		// Fall back to reopening the current path in append mode rather than
		// dropping logs completely if a rename is transiently blocked.
		_ = w.openLocked()
		return err
	}
	return w.openLocked()
}

// Close flushes and closes the underlying log file.
func (w *RotatingWriter) Close() error {
	w.mu.Lock()
	defer w.mu.Unlock()
	if w.file == nil {
		return nil
	}
	err := w.file.Close()
	w.file = nil
	return err
}

// SetupDefault configures Go's standard log package to write to the rotated
// logs/settings-center.log file inside dataDir.
func SetupDefault(dataDir string) (io.Closer, error) {
	path := filepath.Join(LogsDir(dataDir), "settings-center.log")
	w, err := NewRotatingWriter(path, DefaultMaxBytes, DefaultMaxBackups)
	if err != nil {
		return nil, err
	}
	log.SetOutput(w)
	log.SetFlags(log.LstdFlags | log.Lmicroseconds)
	return w, nil
}

// OpenSessionLog rotates any existing non-empty log file at
// <dataDir>/logs/<filename> into .1..maxBackups and opens a fresh handle with
// O_CREATE|O_WRONLY|O_APPEND (never O_TRUNC) so prior crash traces survive
// process restarts.
func OpenSessionLog(dataDir, filename string, maxBytes int64, maxBackups int) (*os.File, error) {
	if maxBytes <= 0 {
		maxBytes = DefaultMaxBytes
	}
	if maxBackups < 0 {
		maxBackups = 0
	}
	dir := LogsDir(dataDir)
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return nil, err
	}
	path := filepath.Join(dir, filename)
	if info, err := os.Stat(path); err == nil && info.Size() > 0 {
		_ = rotateFiles(path, maxBackups)
		if maxBackups > 0 {
			trimFileTail(fmt.Sprintf("%s.1", path), maxBytes)
		}
	}
	f, err := os.OpenFile(path, os.O_CREATE|os.O_WRONLY|os.O_APPEND, 0o600)
	if err != nil {
		return nil, err
	}
	_, _ = fmt.Fprintf(f, "=== session start %s ===\n", time.Now().Format(time.RFC3339))
	return f, nil
}

// RotatedPaths returns all existing log files for filename inside
// <dataDir>/logs in newest-to-oldest order (filename, filename.1, ...).
func RotatedPaths(dataDir, filename string, maxBackups int) []string {
	if maxBackups < 0 {
		maxBackups = 0
	}
	dir := LogsDir(dataDir)
	base := filepath.Join(dir, filename)
	out := make([]string, 0, maxBackups+1)
	if info, err := os.Stat(base); err == nil && !info.IsDir() {
		out = append(out, base)
	}
	for i := 1; i <= maxBackups; i++ {
		candidate := fmt.Sprintf("%s.%d", base, i)
		if info, err := os.Stat(candidate); err == nil && !info.IsDir() {
			out = append(out, candidate)
		}
	}
	return out
}

func rotateFiles(path string, maxBackups int) error {
	if maxBackups == 0 {
		_ = os.Remove(path)
		return nil
	}
	oldest := fmt.Sprintf("%s.%d", path, maxBackups)
	_ = os.Remove(oldest)
	for i := maxBackups - 1; i >= 1; i-- {
		src := fmt.Sprintf("%s.%d", path, i)
		dst := fmt.Sprintf("%s.%d", path, i+1)
		if _, err := os.Stat(src); err == nil {
			_ = os.Remove(dst)
			if err := os.Rename(src, dst); err != nil {
				return err
			}
		}
	}
	if _, err := os.Stat(path); err == nil {
		dst := fmt.Sprintf("%s.1", path)
		_ = os.Remove(dst)
		if err := os.Rename(path, dst); err != nil {
			return err
		}
	}
	return nil
}

// trimFileTail caps an oversized rotated file to its last maxBytes bytes so
// crash loops cannot exhaust disk space while preserving the final crash trace.
func trimFileTail(path string, maxBytes int64) {
	if maxBytes <= 0 {
		return
	}
	info, err := os.Stat(path)
	if err != nil || info.Size() <= maxBytes {
		return
	}
	f, err := os.Open(path)
	if err != nil {
		return
	}
	if _, err := f.Seek(info.Size()-maxBytes, io.SeekStart); err != nil {
		_ = f.Close()
		return
	}
	tail, err := io.ReadAll(io.LimitReader(f, maxBytes))
	_ = f.Close()
	if err != nil {
		return
	}
	_ = os.WriteFile(path, tail, 0o600)
}
