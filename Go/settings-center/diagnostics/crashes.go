package diagnostics

import (
	"cmp"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

const (
	// MaxCrashDumpIncludeBytes caps a single Minidump (.dmp) file packed into a diagnostic ZIP.
	MaxCrashDumpIncludeBytes int64 = 16 * 1024 * 1024 // 16 MiB
	// MaxCrashSummaryIncludeBytes caps a single crash summary (.json) file read for redaction.
	MaxCrashSummaryIncludeBytes int64 = 64 * 1024 // 64 KiB
	// MaxTotalCrashPayloadBytes caps total crash payload bytes packed into one diagnostic ZIP.
	MaxTotalCrashPayloadBytes int64 = 24 * 1024 * 1024 // 24 MiB
	// MaxCrashDumpsIncluded limits how many recent Minidump files are embedded in one ZIP.
	MaxCrashDumpsIncluded = 2
	maxCrashFileNameLen   = 128
)

// CrashArtifactInfo describes a single crash dump or summary discovered in crashes/.
type CrashArtifactInfo struct {
	Name          string    `json:"name"`
	ArchivePath   string    `json:"archivePath,omitempty"`
	Kind          string    `json:"kind"` // "minidump" | "summary"
	SizeBytes     int64     `json:"sizeBytes"`
	ModifiedAt    time.Time `json:"modifiedAt"`
	Included      bool      `json:"included"`
	SkippedReason string    `json:"skippedReason,omitempty"`
}

// CrashCollectOptions controls crash artifact packaging privacy behavior.
// IncludeRawDumps defaults to false so unredacted heap memory (.dmp) is never
// packed into diagnostic bundles unless explicitly opted in.
type CrashCollectOptions struct {
	IncludeRawDumps bool
}

// CrashDumpsSummary exposes honest crash dump inventory metadata (never fabricated when empty).
type CrashDumpsSummary struct {
	Count                   int                 `json:"count"`
	TotalBytes              int64               `json:"totalBytes"`
	LatestCrashAt           *time.Time          `json:"latestCrashAt,omitempty"`
	RawDumpsIncluded        bool                `json:"rawDumpsIncluded"`
	ContainsUnredactedDumps bool                `json:"containsUnredactedDumps,omitempty"`
	IncludedFiles           []CrashArtifactInfo `json:"includedFiles,omitempty"`
	SkippedFiles            []CrashArtifactInfo `json:"skippedFiles,omitempty"`
}

type crashPayload struct {
	ArchivePath string
	Data        []byte
}

// IsSafeCrashFileName strictly validates crash artifact basenames against path traversal,
// separators, control characters, and unsupported extensions.
func IsSafeCrashFileName(name string) bool {
	if name == "" || len(name) > maxCrashFileNameLen {
		return false
	}
	if name == "." || name == ".." || strings.Contains(name, "..") {
		return false
	}
	if name[0] == '.' || name[len(name)-1] == '.' || name[len(name)-1] == ' ' {
		return false
	}
	for i := 0; i < len(name); i++ {
		ch := name[i]
		ok := (ch >= 'a' && ch <= 'z') ||
			(ch >= 'A' && ch <= 'Z') ||
			(ch >= '0' && ch <= '9') ||
			ch == '.' || ch == '_' || ch == '-'
		if !ok {
			return false
		}
	}
	lower := strings.ToLower(name)
	return strings.HasSuffix(lower, ".dmp") || strings.HasSuffix(lower, ".json")
}

func crashStemLower(name string) string {
	ext := filepath.Ext(name)
	return strings.ToLower(strings.TrimSuffix(name, ext))
}

func readBoundedRegularFile(root *os.Root, fileName string, maxBytes int64) ([]byte, bool, error) {
	if root == nil || !IsSafeCrashFileName(fileName) {
		return nil, false, os.ErrInvalid
	}
	lstatInfo, err := root.Lstat(fileName)
	if err != nil {
		return nil, false, err
	}
	if lstatInfo.Mode()&os.ModeSymlink != 0 || !lstatInfo.Mode().IsRegular() {
		return nil, false, os.ErrPermission
	}
	if lstatInfo.Size() <= 0 {
		return nil, false, nil
	}
	if lstatInfo.Size() > maxBytes {
		return nil, true, nil
	}
	f, err := root.Open(fileName)
	if err != nil {
		return nil, false, err
	}
	defer f.Close()

	// Defense-in-depth against TOCTOU symlink/file replacement between Lstat and Open.
	fstatInfo, err := f.Stat()
	if err != nil {
		return nil, false, err
	}
	if !fstatInfo.Mode().IsRegular() || !os.SameFile(lstatInfo, fstatInfo) {
		return nil, false, os.ErrPermission
	}
	if fstatInfo.Size() <= 0 {
		return nil, false, nil
	}
	if fstatInfo.Size() > maxBytes {
		return nil, true, nil
	}

	raw, err := io.ReadAll(io.LimitReader(f, maxBytes+1))
	if err != nil {
		return nil, false, err
	}
	if int64(len(raw)) > maxBytes {
		return nil, true, nil
	}
	return raw, false, nil
}

func redactCrashSummaryBytes(raw []byte) []byte {
	var parsed map[string]any
	if err := json.Unmarshal(raw, &parsed); err == nil && parsed != nil {
		redacted := RedactMap(parsed)
		if out, err := json.MarshalIndent(redacted, "", "  "); err == nil {
			return append(out, '\n')
		}
	}
	clean := RedactText(string(raw), int(MaxCrashSummaryIncludeBytes))
	if clean != "" && !strings.HasSuffix(clean, "\n") {
		clean += "\n"
	}
	return []byte(clean)
}

// CollectCrashArtifacts scans crashesDir using safe privacy defaults:
// only redacted exception summary (.json) files are packed; raw Minidump (.dmp)
// files containing unredacted process memory are excluded by default.
func CollectCrashArtifacts(crashesDir string) (CrashDumpsSummary, []crashPayload) {
	return CollectCrashArtifactsWithOptions(crashesDir, CrashCollectOptions{})
}

// CollectCrashArtifactsWithOptions scans crashesDir for valid, non-symlink crash
// artifacts. Raw Minidump (.dmp) files are only packed when opts.IncludeRawDumps
// is explicitly true, in which case summary.RawDumpsIncluded and
// summary.ContainsUnredactedDumps are set to true whenever a .dmp is packed.
func CollectCrashArtifactsWithOptions(crashesDir string, opts CrashCollectOptions) (CrashDumpsSummary, []crashPayload) {
	var summary CrashDumpsSummary
	trimmedDir := strings.TrimSpace(crashesDir)
	if trimmedDir == "" {
		return summary, nil
	}
	absDir, err := filepath.Abs(trimmedDir)
	if err != nil {
		return summary, nil
	}
	dirInfo, err := os.Lstat(absDir)
	if err != nil || dirInfo.Mode()&os.ModeSymlink != 0 || !dirInfo.IsDir() {
		return summary, nil
	}
	root, err := os.OpenRoot(absDir)
	if err != nil {
		return summary, nil
	}
	defer root.Close()
	entries, err := os.ReadDir(absDir)
	if err != nil {
		return summary, nil
	}

	type diskFile struct {
		name    string
		size    int64
		modTime time.Time
		isDump  bool
	}
	var dumps []diskFile
	summariesByStem := make(map[string]diskFile)
	var allSummaries []diskFile

	for _, entry := range entries {
		name := entry.Name()
		if !IsSafeCrashFileName(name) {
			continue
		}
		info, statErr := root.Lstat(name)
		if statErr != nil || info.Mode()&os.ModeSymlink != 0 || !info.Mode().IsRegular() {
			continue
		}
		if info.Size() <= 0 {
			continue
		}
		lower := strings.ToLower(name)
		df := diskFile{
			name:    name,
			size:    info.Size(),
			modTime: info.ModTime().UTC(),
			isDump:  strings.HasSuffix(lower, ".dmp"),
		}
		if df.isDump {
			dumps = append(dumps, df)
			summary.Count++
			summary.TotalBytes += df.size
		} else {
			summariesByStem[crashStemLower(name)] = df
			allSummaries = append(allSummaries, df)
		}
	}

	newestFirst := func(a, b diskFile) int {
		if !a.modTime.Equal(b.modTime) {
			if a.modTime.After(b.modTime) {
				return -1
			}
			return 1
		}
		return cmp.Compare(b.name, a.name)
	}
	slices.SortFunc(dumps, newestFirst)
	slices.SortFunc(allSummaries, newestFirst)

	if len(dumps) > 0 {
		latest := dumps[0].modTime.UTC()
		summary.LatestCrashAt = &latest
	}

	var payloads []crashPayload
	var packedBytes int64
	packedSummaryNames := make(map[string]bool)

	packSummary := func(sf diskFile) {
		if packedSummaryNames[sf.name] {
			return
		}
		raw, tooBig, readErr := readBoundedRegularFile(root, sf.name, MaxCrashSummaryIncludeBytes)
		if readErr != nil || len(raw) == 0 && !tooBig {
			return
		}
		if tooBig {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          sf.name,
				Kind:          "summary",
				SizeBytes:     sf.size,
				ModifiedAt:    sf.modTime,
				Included:      false,
				SkippedReason: "exceeds_summary_size_limit",
			})
			return
		}
		redacted := redactCrashSummaryBytes(raw)
		if packedBytes+int64(len(redacted)) > MaxTotalCrashPayloadBytes {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          sf.name,
				Kind:          "summary",
				SizeBytes:     int64(len(redacted)),
				ModifiedAt:    sf.modTime,
				Included:      false,
				SkippedReason: "exceeds_bundle_crash_quota",
			})
			return
		}
		archivePath := "crashes/" + sf.name
		payloads = append(payloads, crashPayload{ArchivePath: archivePath, Data: redacted})
		packedBytes += int64(len(redacted))
		packedSummaryNames[sf.name] = true
		summary.IncludedFiles = append(summary.IncludedFiles, CrashArtifactInfo{
			Name:        sf.name,
			ArchivePath: archivePath,
			Kind:        "summary",
			SizeBytes:   int64(len(redacted)),
			ModifiedAt:  sf.modTime,
			Included:    true,
		})
	}

	includedDumps := 0
	if !opts.IncludeRawDumps {
		// Privacy-by-default: never pack raw .dmp memory dumps unless explicitly opted in.
		// Record honest skip metadata for discovered .dmp files and pack only redacted .json summaries.
		for _, df := range dumps {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          df.name,
				Kind:          "minidump",
				SizeBytes:     df.size,
				ModifiedAt:    df.modTime,
				Included:      false,
				SkippedReason: "raw_dump_excluded_by_default",
			})
		}
		for i, sf := range allSummaries {
			if i >= MaxCrashDumpsIncluded {
				break
			}
			packSummary(sf)
		}
		return summary, payloads
	}

	for _, df := range dumps {
		if includedDumps >= MaxCrashDumpsIncluded {
			break
		}
		if df.size > MaxCrashDumpIncludeBytes {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          df.name,
				Kind:          "minidump",
				SizeBytes:     df.size,
				ModifiedAt:    df.modTime,
				Included:      false,
				SkippedReason: "exceeds_single_file_limit",
			})
			if sf, ok := summariesByStem[crashStemLower(df.name)]; ok {
				packSummary(sf)
			}
			continue
		}
		if packedBytes+df.size > MaxTotalCrashPayloadBytes {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          df.name,
				Kind:          "minidump",
				SizeBytes:     df.size,
				ModifiedAt:    df.modTime,
				Included:      false,
				SkippedReason: "exceeds_bundle_crash_quota",
			})
			continue
		}
		raw, tooBig, readErr := readBoundedRegularFile(root, df.name, MaxCrashDumpIncludeBytes)
		if readErr != nil || (len(raw) == 0 && !tooBig) {
			continue
		}
		if tooBig {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          df.name,
				Kind:          "minidump",
				SizeBytes:     df.size,
				ModifiedAt:    df.modTime,
				Included:      false,
				SkippedReason: "exceeds_single_file_limit",
			})
			continue
		}
		if packedBytes+int64(len(raw)) > MaxTotalCrashPayloadBytes {
			summary.SkippedFiles = append(summary.SkippedFiles, CrashArtifactInfo{
				Name:          df.name,
				Kind:          "minidump",
				SizeBytes:     int64(len(raw)),
				ModifiedAt:    df.modTime,
				Included:      false,
				SkippedReason: "exceeds_bundle_crash_quota",
			})
			if sf, ok := summariesByStem[crashStemLower(df.name)]; ok {
				packSummary(sf)
			}
			continue
		}
		archivePath := "crashes/" + df.name
		payloads = append(payloads, crashPayload{ArchivePath: archivePath, Data: raw})
		packedBytes += int64(len(raw))
		includedDumps++
		summary.RawDumpsIncluded = true
		summary.ContainsUnredactedDumps = true
		summary.IncludedFiles = append(summary.IncludedFiles, CrashArtifactInfo{
			Name:        df.name,
			ArchivePath: archivePath,
			Kind:        "minidump",
			SizeBytes:   int64(len(raw)),
			ModifiedAt:  df.modTime,
			Included:    true,
		})
		if sf, ok := summariesByStem[crashStemLower(df.name)]; ok {
			packSummary(sf)
		}
	}

	// If there were standalone summaries (e.g. MiniDumpWriteDump failed) and none packed yet,
	// include the newest redacted summary so exception context is still preserved.
	if len(payloads) == 0 && len(allSummaries) > 0 {
		packSummary(allSummaries[0])
	}

	return summary, payloads
}
