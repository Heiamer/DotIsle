package diagnostics

import (
	"archive/zip"
	"bytes"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestBreadcrumbRingBoundsAndRedaction(t *testing.T) {
	ring := NewBreadcrumbRing(8)
	now := time.Date(2027, 1, 2, 10, 0, 0, 0, time.UTC)
	for i := 0; i < 12; i++ {
		ring.Push("ipc", "update:token=ghp_1234567890abcdefgh", `C:\Users\SecretUser\file Bearer eyJsecretToken999`, i%2 == 0, now.Add(time.Duration(i)*time.Second))
	}
	snap := ring.Snapshot()
	if len(snap) != 8 {
		t.Fatalf("expected 8 retained breadcrumbs, got %d", len(snap))
	}
	if snap[0].Seq != 5 || snap[7].Seq != 12 {
		t.Fatalf("unexpected seq range: %d..%d", snap[0].Seq, snap[7].Seq)
	}
	for _, b := range snap {
		for _, leak := range []string{"ghp_1234567890abcdefgh", "SecretUser", "eyJsecretToken999"} {
			if strings.Contains(b.Target, leak) || strings.Contains(b.Detail, leak) {
				t.Fatalf("breadcrumb leaked sensitive text %q: %+v", leak, b)
			}
		}
	}
}

func TestAIErrorReportDetectionRedactionAndExports(t *testing.T) {
	dir := t.TempDir()
	logsDir := filepath.Join(dir, "logs")
	crashDir := filepath.Join(dir, "CrashDumps")
	exeDir := filepath.Join(dir, "bin")
	for _, d := range []string{logsDir, crashDir, exeDir} {
		if err := os.MkdirAll(d, 0o755); err != nil {
			t.Fatal(err)
		}
	}
	// 模拟不完整的运行目录（仅放 LyricIsland.exe，缺失其余 17 个 DLL/EXE，并混入 1 个 .pdb）
	_ = os.WriteFile(filepath.Join(exeDir, "LyricIsland.exe"), []byte("mz"), 0o644)
	_ = os.WriteFile(filepath.Join(exeDir, "LyricIsland.pdb"), []byte("pdb"), 0o644)

	// 模拟崩溃转储与带敏感凭据的日志
	_ = os.WriteFile(filepath.Join(crashDir, "dotisle-20270102.dmp"), []byte("MINIDUMP"), 0o644)
	logPath := filepath.Join(logsDir, "runtime.log")
	_ = os.WriteFile(logPath, []byte(
		"2027-01-02 INFO boot ok\n"+
			"2027-01-02 ERROR failed auth Bearer topSecretToken123 for bob@example.com at C:\\Users\\BobPrivate\\DotIsle\n"+
			"2027-01-02 WARN shader fallback HRESULT=0x887a0005\n",
	), 0o644)

	tracker := NewConnStatusTracker()
	tracker.RecordFailure(ClassifyConnError(errors.New("pipe broken sk-1234567890abcdef"), "update", "ProgressBarStyle", time.Now()))
	errRing := NewErrorRingBuffer(16)
	errRing.Push(CategoryIPC, "COMMAND_REJECTED", "进度样式无效 password=superSecret99", "update:ProgressBarStyle", "settings-center", time.Now())

	crumbs := NewBreadcrumbRing(16)
	crumbs.Push("nav", "灵动岛", "page=8", true, time.Now())
	crumbs.Push("ipc", "update:ProgressBarStyle", "rejected: 进度样式无效", false, time.Now())

	bundle := BuildBundle(BundleInput{
		AppVersion: "6.0.3",
		DataDir:    dir,
		Offline:    true,
		ConnStatus: tracker.Snapshot(),
		PrefsStatus: PrefsDiagStatus{
			Corrupt:   true,
			LoadError: "corrupt at C:\\Users\\BobPrivate\\preferences.json",
		},
		NativeDiagnostics: map[string]any{
			"invalidSettings": true,
			"lastError":       "invalid ProgressBarStyle for bob@example.com",
			"recentErrors": []any{
				map[string]any{"code": "INVALID_ENUM", "message": "ProgressBarStyle=Pill rejected"},
			},
			"crashRecovery": map[string]any{
				"circuitOpen":    true,
				"recoveryNotice": "内核连续崩溃 3 次，已触发熔断",
			},
		},
		ErrorRing: errRing.Snapshot(),
		LogFiles:  []string{logPath},
	})

	report := BuildAIReport(AIReportInput{
		Bundle:        bundle,
		UpdateChannel: "beta",
		ExeDir:        exeDir,
		Uptime:        95 * time.Second,
		UI: UIContextSnapshot{
			Page:           8,
			PageName:       "灵动岛",
			IslandBaseTab:  6,
			WindowWidth:    1200,
			ViewPanicCount: 1,
			LastToast:      "操作失败：进度样式无效",
			Connected:      false,
		},
		Displays: []map[string]any{
			{"name": "Primary", "width": 2560, "height": 1440, "scale": 1.5},
			{"name": "Secondary", "width": 1920, "height": 1080, "scale": 1.0},
		},
		Subsystems: map[string]any{
			"aiQuota": map[string]any{
				"enabled": true,
				"errorSources": []any{
					map[string]any{"provider": "cursor", "status": "登录凭证失效"},
				},
			},
		},
		Breadcrumbs: crumbs.Snapshot(),
		LogFiles:    []string{logPath},
		ConfigSnapshot: map[string]any{
			"ProgressBarStyle": "Rounded",
			"ImapPassword":     "my-imap-secret-val",
		},
	})

	wantCodes := []string{
		"ISLAND_CRASH_CIRCUIT_OPEN",
		"CRASH_DUMPS_FOUND",
		"UI_VIEW_PANIC_RECOVERED",
		"RUNTIME_BINARIES_MISSING",
		"RUNTIME_IMPURE_FILES",
		"IPC_DISCONNECTED",
		"PREFS_DEGRADED",
		"NATIVE_INVALID_SETTINGS",
		"NATIVE_LAST_ERROR",
		"NATIVE_RECENT_ERRORS",
		"GO_RUNTIME_ERRORS",
		"LOG_ERROR_LINES",
		"AI_QUOTA_SOURCE_ERRORS",
		"MULTI_MONITOR_MIXED_DPI",
	}
	gotCodes := map[string]bool{}
	for _, f := range report.Findings {
		gotCodes[f.Code] = true
		if len(f.SourceHints) == 0 {
			t.Errorf("finding %s missing sourceHints for AI triage", f.Code)
		}
	}
	for _, code := range wantCodes {
		if !gotCodes[code] {
			t.Errorf("expected finding %q not detected; got %+v", code, gotCodes)
		}
	}
	if report.Findings[0].Severity != SeverityCritical {
		t.Fatalf("findings not sorted CRITICAL-first: first=%+v", report.Findings[0])
	}

	md := FormatAIReportMarkdown(report)
	for _, section := range []string{
		"## 0. 自动定位线索 (AI Triage Findings)",
		"## 1. 运行环境与组件完整性",
		"## 2. 当前界面与子系统状态",
		"## 3. 最近用户操作与 IPC 轨迹 (Breadcrumbs)",
		"## 4. 错误事件与崩溃转储",
		"## 5. 日志摘录（已脱敏）",
		"## 6. 关键配置快照（已脱敏）",
		"HRESULT=0x887a0005",
		"dotisle-20270102.dmp",
		"Go/settings-center/ui/music_stage60.go",
	} {
		if !strings.Contains(md, section) {
			t.Fatalf("markdown report missing expected content %q:\n%s", section, md)
		}
	}
	for _, leak := range []string{
		"topSecretToken123",
		"bob@example.com",
		"BobPrivate",
		"sk-1234567890abcdef",
		"superSecret99",
		"my-imap-secret-val",
	} {
		if strings.Contains(md, leak) {
			t.Fatalf("sensitive string %q leaked into markdown report:\n%s", leak, md)
		}
	}

	outMD, err := WriteErrorReportMarkdown(filepath.Join(dir, "out"), report)
	if err != nil {
		t.Fatalf("WriteErrorReportMarkdown failed: %v", err)
	}
	if raw, err := os.ReadFile(outMD); err != nil || !strings.Contains(string(raw), report.ReportID) {
		t.Fatalf("written markdown missing reportId: err=%v", err)
	}

	bundle.AIReport = &report
	rawZIP, err := ExportZIP(bundle)
	if err != nil {
		t.Fatalf("ExportZIP failed: %v", err)
	}
	zr, err := zip.NewReader(bytes.NewReader(rawZIP), int64(len(rawZIP)))
	if err != nil {
		t.Fatalf("invalid zip: %v", err)
	}
	var aiContent string
	for _, f := range zr.File {
		if f.Name == "ERROR_REPORT_FOR_AI.md" {
			rc, err := f.Open()
			if err != nil {
				t.Fatal(err)
			}
			b, _ := io.ReadAll(rc)
			_ = rc.Close()
			aiContent = string(b)
		}
	}
	if !strings.Contains(aiContent, report.ReportID) || strings.Contains(aiContent, "BobPrivate") {
		t.Fatalf("ERROR_REPORT_FOR_AI.md in ZIP invalid or leaked")
	}
}
