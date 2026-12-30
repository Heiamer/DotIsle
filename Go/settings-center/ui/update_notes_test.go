package ui

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestParseBundledReleaseNotesPreservesSubsections603(t *testing.T) {
	// 读取真实仓库中的 release-notes/DotIsle-6.0.3-Notes.md 验证不截断 ## 二级分节
	notesPath := filepath.Join("..", "..", "..", "release-notes", "DotIsle-6.0.3-Notes.md")
	raw, err := os.ReadFile(notesPath)
	if err != nil {
		t.Fatalf("failed to read 6.0.3 release notes: %v", err)
	}
	paragraphs := parseBundledReleaseNotes(string(raw), "6.0.3")
	if len(paragraphs) < 10 {
		t.Fatalf("expected full 6.0.3 release notes paragraphs, got only %d: %v", len(paragraphs), paragraphs)
	}
	joined := strings.Join(paragraphs, "\n")
	for _, want := range []string{
		"一、灵动岛音乐展开卡三模式与长歌词滚动",
		"二、默认凝光视效升级与白底质感调优",
		"三、桌面小组件 macOS 主题、液态玻璃与全材质重塑",
		"全局快捷键契约配置",
	} {
		if !strings.Contains(joined, want) {
			t.Fatalf("expected parsed 6.0.3 notes to contain %q, got:\n%s", want, joined)
		}
	}
}

func TestParseBundledReleaseNotesMultiVersionAndBOM(t *testing.T) {
	md := "\ufeff# 点屿 DotIsle 6.0.3 更新说明\n\n## 一、核心亮点\n- 新增智能叠放\n### 细分特性\n- 支持跨屏移动\n\n# 点屿 DotIsle 6.0.2 更新说明\n- 旧版本条目不应混入\n"
	got := parseBundledReleaseNotes(md, "v6.0.3")
	joined := strings.Join(got, "\n")
	if !strings.Contains(joined, "新增智能叠放") || !strings.Contains(joined, "支持跨屏移动") {
		t.Fatalf("expected nested ## and ### sections preserved, got:\n%s", joined)
	}
	if strings.Contains(joined, "旧版本条目不应混入") {
		t.Fatalf("next version heading must terminate section, got:\n%s", joined)
	}

	// 二级标题作为版本边界时（如 CHANGELOG.md），保留 ### 三级分节并在下一个 ## 版本处终止
	changelog := "## 6.0.3\n### 新特性\n- 特性 A\n## 6.0.2\n- 旧特性 B\n"
	got2 := parseBundledReleaseNotes(changelog, "6.0.3")
	joined2 := strings.Join(got2, "\n")
	if !strings.Contains(joined2, "特性 A") || strings.Contains(joined2, "旧特性 B") {
		t.Fatalf("unexpected changelog parse result:\n%s", joined2)
	}

	if empty := parseBundledReleaseNotes("", "6.0.3"); len(empty) != 0 {
		t.Fatalf("empty content must return nil/empty notes, got %v", empty)
	}
}

func TestSkipReviewedUpdateDoesNotWriteInstalledReceipt(t *testing.T) {
	dataDir := t.TempDir()
	var gotCmd string
	app := &App{
		Data:      dataDir,
		Connected: true,
		updateNotes: &updateNotes{
			version: "6.0.4",
			channel: "stable",
			source:  "gitcode",
		},
		onCommand: func(name string, value any) {
			gotCmd = name
		},
	}

	app.skipReviewedUpdate()
	if gotCmd != "updateSkip" {
		t.Fatalf("expected updateSkip command, got %q", gotCmd)
	}
	if app.updateNotes != nil {
		t.Fatalf("expected update review dialog closed after skip")
	}
	if _, err := os.Stat(app.notesReceiptPath()); !os.IsNotExist(err) {
		t.Fatalf("skipping remote update must not write installed center-release-notes.json receipt")
	}
}

func TestPostUpdateTriggersInstalledNotesEvenWhenNotVisible(t *testing.T) {
	dataDir := t.TempDir()
	showCalled := false
	app := &App{
		Data:          dataDir,
		Connected:     true,
		centerVisible: false,
		State: map[string]any{
			"version":           "6.0.3",
			"bundleVersion":     "6.0.3",
			"postUpdatePending": true,
		},
		ShowCenter: func() {
			showCalled = true
		},
	}
	app.considerInstalledNotes()
	if !showCalled || app.updateNotes == nil || app.updateNotes.version != "6.0.3" {
		t.Fatalf("expected postUpdatePending to wake center and open installed notes: show=%v notes=%+v", showCalled, app.updateNotes)
	}
}
