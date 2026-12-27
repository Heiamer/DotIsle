package diagnostics

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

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
	AppVersion           string
	DataDir              string
	CrashDir             string
	IncludeRawCrashDumps bool
	Now                  time.Time
	ConnStatus           ConnStatusSnapshot
	PrefsStatus          PrefsDiagStatus
	ConfigSnapshot       map[string]any
	PrefsSnapshot        map[string]any
	NativeDiagnostics    map[string]any
	ErrorRing            ErrorRingSnapshot
	LogFiles             []string
	ExtraLogs            []string
}

type DiagnosticBundle struct {
	SchemaVersion     int                `json:"schemaVersion"`
	Redacted          bool               `json:"redacted"`
	GeneratedAt       time.Time          `json:"generatedAt"`
	Metadata          BundleMetadata     `json:"metadata"`
	ConnStatus        ConnStatusSnapshot `json:"connStatus"`
	PrefsStatus       PrefsDiagStatus    `json:"prefsStatus"`
	ConfigSnapshot    map[string]any     `json:"configSnapshot,omitempty"`
	PrefsSnapshot     map[string]any     `json:"prefsSnapshot,omitempty"`
	NativeDiagnostics map[string]any     `json:"nativeDiagnostics,omitempty"`
	ErrorRing         ErrorRingSnapshot  `json:"errorRing"`
	CrashDumps        CrashDumpsSummary  `json:"crashDumps"`
	LogSummary        []string           `json:"logSummary"`

	crashPayloads []crashPayload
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
		ver = "5.6.4"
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

	crashDir := strings.TrimSpace(in.CrashDir)
	if crashDir == "" && strings.TrimSpace(in.DataDir) != "" {
		crashDir = filepath.Join(in.DataDir, "crashes")
	}
	crashSummary, crashPayloads := CollectCrashArtifactsWithOptions(crashDir, CrashCollectOptions{
		IncludeRawDumps: in.IncludeRawCrashDumps,
	})

	return DiagnosticBundle{
		SchemaVersion: 2,
		Redacted:      !crashSummary.ContainsUnredactedDumps,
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
		CrashDumps:        crashSummary,
		LogSummary:        logs,
		crashPayloads:     crashPayloads,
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
	manifestFiles := []string{"manifest.json", "diagnostics.json", "errors.json", "config-redacted.json", "logs-summary.txt"}
	for _, cp := range bundle.crashPayloads {
		if strings.HasPrefix(cp.ArchivePath, "crashes/") && IsSafeCrashFileName(strings.TrimPrefix(cp.ArchivePath, "crashes/")) {
			manifestFiles = append(manifestFiles, cp.ArchivePath)
		}
	}
	manifestJSON, err := json.MarshalIndent(map[string]any{
		"schemaVersion": bundle.SchemaVersion,
		"redacted":      bundle.Redacted,
		"generatedAt":   bundle.GeneratedAt,
		"metadata":      bundle.Metadata,
		"crashDumps":    bundle.CrashDumps,
		"files":         manifestFiles,
	}, "", "  ")
	if err != nil {
		return nil, err
	}

	logBody := strings.Join(bundle.LogSummary, "\n")
	if logBody != "" {
		logBody += "\n"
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
	for _, cp := range bundle.crashPayloads {
		if !strings.HasPrefix(cp.ArchivePath, "crashes/") || !IsSafeCrashFileName(strings.TrimPrefix(cp.ArchivePath, "crashes/")) {
			continue
		}
		if err := writeFile(cp.ArchivePath, cp.Data); err != nil {
			return nil, err
		}
	}

	if err := zw.Close(); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}

// WriteBundleToFile atomically writes a diagnostic package (format: "zip" or "json")
// into dir and returns the resulting file path.
func WriteBundleToFile(dir, format string, bundle DiagnosticBundle) (string, error) {
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return "", err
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

	target := filepath.Join(dir, fmt.Sprintf("dotisle-diagnostics-%s.%s", ts, ext))
	tmp, err := os.CreateTemp(dir, ".dotisle-diag-*.tmp")
	if err != nil {
		return "", err
	}
	tmpPath := tmp.Name()
	defer os.Remove(tmpPath)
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
	return target, nil
}
