package desktop

import (
	"os"
	"path/filepath"
	"testing"
)

func TestOpenDesktopHostLogFileMigratesToUserLogsDirAndBlocksSymlinks(t *testing.T) {
	dir := t.TempDir()
	f, err := openDesktopHostLogFile(dir)
	if err != nil {
		t.Fatalf("合法数据目录应成功打开宿主日志：%v", err)
	}
	_, _ = f.WriteString("hello desktop host\n")
	_ = f.Close()

	wantPath := filepath.Join(dir, "Logs", "desktop-host.log")
	raw, err := os.ReadFile(wantPath)
	if err != nil {
		t.Fatalf("宿主日志应落盘至用户私有 Logs 目录 %s：%v", wantPath, err)
	}
	if string(raw) != "hello desktop host\n" {
		t.Fatalf("日志内容不匹配，期望 hello desktop host，实际 %q", string(raw))
	}

	if _, err := openDesktopHostLogFile(""); err == nil {
		t.Fatal("空数据目录必须拒绝打开宿主日志")
	}

	// 符号链接目标文件必须被拒绝
	linkDir := t.TempDir()
	if err := os.MkdirAll(filepath.Join(linkDir, "Logs"), 0o700); err != nil {
		t.Fatal(err)
	}
	outside := filepath.Join(t.TempDir(), "outside.log")
	if err := os.WriteFile(outside, []byte("keep"), 0o600); err != nil {
		t.Fatal(err)
	}
	symLog := filepath.Join(linkDir, "Logs", "desktop-host.log")
	if err := os.Symlink(outside, symLog); err == nil {
		if f2, err := openDesktopHostLogFile(linkDir); err == nil {
			_ = f2.Close()
			t.Fatal("符号链接日志文件必须被拒绝")
		}
		got, _ := os.ReadFile(outside)
		if string(got) != "keep" {
			t.Fatalf("被拦截的符号链接目标不应被截断或改写，实际 %q", string(got))
		}
	}

	// 符号链接 Logs 目录必须被拒绝
	symLogsRoot := t.TempDir()
	outsideDir := t.TempDir()
	if err := os.Symlink(outsideDir, filepath.Join(symLogsRoot, "Logs")); err == nil {
		if f3, err := openDesktopHostLogFile(symLogsRoot); err == nil {
			_ = f3.Close()
			t.Fatal("符号链接 Logs 目录必须被拒绝")
		}
	}
}
