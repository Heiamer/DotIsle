package diagnostics

import (
	"archive/zip"
	"bytes"
	"cmp"
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"sync/atomic"
	"time"
)

var bundleWriteSeq atomic.Uint64

type CrashDumpInfo struct {
	Name       string    `json:"name"`
	SizeBytes  int64     `json:"sizeBytes"`
	ModifiedAt time.Time `json:"modifiedAt"`
	Path       string    `json:"path"`
}

// CollectCrashDumpMetadata scans <dataDir>/CrashDumps for .dmp files (skipping symlinks),
// sorted newest-first, with paths redacted for safe inclusion in diagnostic bundles.
func CollectCrashDumpMetadata(dataDir string, limit int) []CrashDumpInfo {
	if strings.TrimSpace(dataDir) == "" {
		return []CrashDumpInfo{}
	}
	if limit <= 0 {
		limit = 10
	}
	crashDir := filepath.Join(dataDir, "CrashDumps")
	dirInfo, err := os.Lstat(crashDir)
	if err != nil || !dirInfo.IsDir() || dirInfo.Mode()&os.ModeSymlink != 0 {
		return []CrashDumpInfo{}
	}
	entries, err := os.ReadDir(crashDir)
	if err != nil {
		return []CrashDumpInfo{}
	}
	dumps := make([]CrashDumpInfo, 0, len(entries))
	for _, entry := range entries {
		if entry.IsDir() {
			continue
		}
		name := entry.Name()
		if !strings.HasSuffix(strings.ToLower(name), ".dmp") {
			continue
		}
		full := filepath.Join(crashDir, name)
		info, statErr := os.Lstat(full)
		if statErr != nil || info.IsDir() || info.Mode()&os.ModeSymlink != 0 {
			continue
		}
		dumps = append(dumps, CrashDumpInfo{
			Name:       name,
			SizeBytes:  info.Size(),
			ModifiedAt: info.ModTime().UTC(),
			Path:       RedactText(full, 512),
		})
	}
	slices.SortFunc(dumps, func(a, b CrashDumpInfo) int {
		if !a.ModifiedAt.Equal(b.ModifiedAt) {
			if a.ModifiedAt.After(b.ModifiedAt) {
				return -1
			}
			return 1
		}
		return cmp.Compare(b.Name, a.Name)
	})
	if len(dumps) > limit {
		dumps = dumps[:limit]
	}
	return dumps
}

type PrefsDiagStatus struct {
	ReadOnly   bool   `json:"readOnly"`
	Corrupt    bool   `json:"corrupt"`
	LoadError  string `json:"loadError,omitempty"`
	BackupPath string `json:"backupPath,omitempty"`
}

type BundleMetadata struct {
	AppVersion  string `json:"appVersion"`
	GoVersion   string `json:"goVersion"`
	OS          string `json:"os"`
	Arch        string `json:"arch"`
	DataDir     string `json:"dataDir,omitempty"`
	GeneratedBy string `json:"generatedBy"`
}

type BundleInput struct {
	AppVersion        string
	DataDir           string
	Now               time.Time
	Offline           bool
	ConnStatus        ConnStatusSnapshot
	PrefsStatus       PrefsDiagStatus
	ConfigSnapshot    map[string]any
	PrefsSnapshot     map[string]any
	NativeDiagnostics map[string]any
	ErrorRing         ErrorRingSnapshot
	LogFiles          []string
	ExtraLogs         []string
	CrashDumps        []CrashDumpInfo
}

type DiagnosticBundle struct {
	SchemaVersion     int                `json:"schemaVersion"`
	Redacted          bool               `json:"redacted"`
	Offline           bool               `json:"offline"`
	GeneratedAt       time.Time          `json:"generatedAt"`
	Metadata          BundleMetadata     `json:"metadata"`
	ConnStatus        ConnStatusSnapshot `json:"connStatus"`
	PrefsStatus       PrefsDiagStatus    `json:"prefsStatus"`
	ConfigSnapshot    map[string]any     `json:"configSnapshot,omitempty"`
	PrefsSnapshot     map[string]any     `json:"prefsSnapshot,omitempty"`
	NativeDiagnostics map[string]any     `json:"nativeDiagnostics,omitempty"`
	ErrorRing         ErrorRingSnapshot  `json:"errorRing"`
	LogSummary        []string           `json:"logSummary"`
	CrashDumps        []CrashDumpInfo    `json:"crashDumps,omitempty"`
	AIReport          *AIErrorReport     `json:"aiReport,omitempty"`
}

// BuildBundle assembles a fully redacted diagnostic bundle from backend state.
func BuildBundle(in BundleInput) DiagnosticBundle {
	now := in.Now
	if now.IsZero() {
		now = time.Now().UTC()
	} else {
		now = now.UTC()
	}
	ver := strings.TrimSpace(in.AppVersion)
	if ver == "" {
		ver = "6.0.3"
	}

	logs := CollectLogTailSummary(in.LogFiles, 50)
	for _, line := range in.ExtraLogs {
		clean := RedactText(strings.TrimSpace(line), 512)
		if clean != "" {
			logs = append(logs, clean)
		}
	}
	if logs == nil {
		logs = []string{}
	}

	prefsStatus := in.PrefsStatus
	prefsStatus.LoadError = RedactText(prefsStatus.LoadError, 512)
	prefsStatus.BackupPath = RedactText(prefsStatus.BackupPath, 512)

	dumps := in.CrashDumps
	if dumps == nil && in.DataDir != "" {
		dumps = CollectCrashDumpMetadata(in.DataDir, 10)
	}

	return DiagnosticBundle{
		SchemaVersion: 2,
		Redacted:      true,
		Offline:       in.Offline,
		GeneratedAt:   now,
		Metadata: BundleMetadata{
			AppVersion:  ver,
			GoVersion:   runtime.Version(),
			OS:          runtime.GOOS,
			Arch:        runtime.GOARCH,
			DataDir:     RedactText(in.DataDir, 512),
			GeneratedBy: "dotisle-settings-center",
		},
		ConnStatus:        in.ConnStatus,
		PrefsStatus:       prefsStatus,
		ConfigSnapshot:    RedactMap(in.ConfigSnapshot),
		PrefsSnapshot:     RedactMap(in.PrefsSnapshot),
		NativeDiagnostics: RedactMap(in.NativeDiagnostics),
		ErrorRing:         in.ErrorRing,
		LogSummary:        logs,
		CrashDumps:        dumps,
	}
}

// ExportJSON serializes a DiagnosticBundle as indented UTF-8 JSON.
func ExportJSON(bundle DiagnosticBundle) ([]byte, error) {
	return json.MarshalIndent(bundle, "", "  ")
}

// ExportZIP packages a DiagnosticBundle into an exportable ZIP archive with
// manifest, full diagnostics, structured errors, redacted config, and log summary.
func ExportZIP(bundle DiagnosticBundle) ([]byte, error) {
	var buf bytes.Buffer
	zw := zip.NewWriter(&buf)

	writeFile := func(name string, content []byte) error {
		hdr := &zip.FileHeader{
			Name:     name,
			Method:   zip.Deflate,
			Modified: bundle.GeneratedAt,
		}
		w, err := zw.CreateHeader(hdr)
		if err != nil {
			return err
		}
		_, err = w.Write(content)
		return err
	}

	fullJSON, err := ExportJSON(bundle)
	if err != nil {
		return nil, err
	}
	errorsJSON, err := json.MarshalIndent(map[string]any{
		"connStatus": bundle.ConnStatus,
		"errorRing":  bundle.ErrorRing,
	}, "", "  ")
	if err != nil {
		return nil, err
	}
	configJSON, err := json.MarshalIndent(map[string]any{
		"prefsStatus":    bundle.PrefsStatus,
		"configSnapshot": bundle.ConfigSnapshot,
		"prefsSnapshot":  bundle.PrefsSnapshot,
	}, "", "  ")
	if err != nil {
		return nil, err
	}
	manifestJSON, err := json.MarshalIndent(map[string]any{
		"schemaVersion": bundle.SchemaVersion,
		"redacted":      bundle.Redacted,
		"generatedAt":   bundle.GeneratedAt,
		"metadata":      bundle.Metadata,
		"files":         []string{"ERROR_REPORT_FOR_AI.md", "manifest.json", "diagnostics.json", "errors.json", "config-redacted.json", "logs-summary.txt"},
	}, "", "  ")
	if err != nil {
		return nil, err
	}

	var aiRep AIErrorReport
	if bundle.AIReport != nil {
		aiRep = *bundle.AIReport
	} else {
		aiRep = BuildAIReport(AIReportInput{Bundle: bundle})
	}
	aiReportMD := []byte(FormatAIReportMarkdown(aiRep))

	logBody := strings.Join(bundle.LogSummary, "\n")
	if logBody != "" {
		logBody += "\n"
	}

	if err := writeFile("ERROR_REPORT_FOR_AI.md", aiReportMD); err != nil {
		return nil, err
	}
	if err := writeFile("manifest.json", manifestJSON); err != nil {
		return nil, err
	}
	if err := writeFile("diagnostics.json", fullJSON); err != nil {
		return nil, err
	}
	if err := writeFile("errors.json", errorsJSON); err != nil {
		return nil, err
	}
	if err := writeFile("config-redacted.json", configJSON); err != nil {
		return nil, err
	}
	if err := writeFile("logs-summary.txt", []byte(logBody)); err != nil {
		return nil, err
	}

	if err := zw.Close(); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

// WriteBundleToFile atomically writes a diagnostic package (format: "zip" or "json")
// into dir and returns the resulting file path.
func WriteBundleToFile(dir, format string, bundle DiagnosticBundle) (string, error) {
	dir = strings.TrimSpace(dir)
	if dir == "" {
		return "", fmt.Errorf("diagnostics output directory is empty")
	}
	if info, err := os.Lstat(dir); err == nil {
		if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
			return "", fmt.Errorf("diagnostics output directory is invalid or symlink: %s", dir)
		}
	} else if !os.IsNotExist(err) {
		return "", err
	}
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return "", err
	}
	if info, err := os.Lstat(dir); err != nil {
		return "", err
	} else if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return "", fmt.Errorf("diagnostics output directory is invalid or symlink: %s", dir)
	}
	ts := bundle.GeneratedAt.UTC().Format("20060102-150405")
	ext := "zip"
	var raw []byte
	var err error
	if strings.EqualFold(strings.TrimSpace(format), "json") {
		ext = "json"
		raw, err = ExportJSON(bundle)
	} else {
		raw, err = ExportZIP(bundle)
	}
	if err != nil {
		return "", err
	}

	baseTarget := filepath.Join(dir, fmt.Sprintf("dotisle-diagnostics-%s.%s", ts, ext))
	if info, err := os.Lstat(baseTarget); err == nil {
		if info.Mode()&os.ModeSymlink != 0 || info.IsDir() {
			return "", fmt.Errorf("diagnostics target path is symlink or directory: %s", baseTarget)
		}
	} else if !os.IsNotExist(err) {
		return "", err
	}

	// 使用单调递增序号 + 随机十六进制后缀保证并发导出在 Windows 与 Linux 上均无目标路径冲突，
	// 避免同一秒内多个 os.Rename 争抢同一目标文件触发 Windows Access Denied / sharing violation。
	seq := bundleWriteSeq.Add(1)
	var suffixBytes [4]byte
	var suffixHex string
	if _, randErr := rand.Read(suffixBytes[:]); randErr == nil {
		suffixHex = hex.EncodeToString(suffixBytes[:])
	} else {
		suffixHex = fmt.Sprintf("%08x", uint32(time.Now().UnixNano()))
	}
	target := filepath.Join(dir, fmt.Sprintf("dotisle-diagnostics-%s-%04x-%s.%s", ts, seq, suffixHex, ext))
	if info, err := os.Lstat(target); err == nil {
		if info.Mode()&os.ModeSymlink != 0 || info.IsDir() {
			return "", fmt.Errorf("diagnostics target path is symlink or directory: %s", target)
		}
	} else if !os.IsNotExist(err) {
		return "", err
	}

	tmp, err := os.CreateTemp(dir, ".dotisle-diag-*.tmp")
	if err != nil {
		return "", err
	}
	tmpPath := tmp.Name()
	renamed := false
	defer func() {
		if !renamed {
			_ = os.Remove(tmpPath)
		}
	}()
	if _, err := tmp.Write(raw); err != nil {
		_ = tmp.Close()
		return "", err
	}
	if err := tmp.Sync(); err != nil {
		_ = tmp.Close()
		return "", err
	}
	if err := tmp.Close(); err != nil {
		return "", err
	}
	if err := os.Rename(tmpPath, target); err != nil {
		return "", err
	}
	renamed = true
	return target, nil
}
