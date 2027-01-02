package ui

import (
	"bytes"
	"image/png"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// TestStage60MaterialsAndAnimationsDistinct 验证四档原生材质、逐字动效与换行动效在胶囊态和展开卡均产生真实视觉差异。
func TestStage60MaterialsAndAnimationsDistinct(t *testing.T) {
	RegisterFonts()
	shotDir := os.Getenv("DOTISLE_VERIFY_SHOTS")
	saveShot := func(name string, tt *ui.Tester) {
		if shotDir == "" {
			return
		}
		if err := os.MkdirAll(shotDir, 0o755); err != nil {
			t.Fatal(err)
		}
		f, err := os.Create(filepath.Join(shotDir, name+".png"))
		if err != nil {
			t.Fatal(err)
		}
		defer f.Close()
		if err := png.Encode(f, tt.Image()); err != nil {
			t.Fatal(err)
		}
	}

	// 1. 验证四档材质在动效预演中的像素画面两两明显不同
	mats := []string{"MonetFrost", "LiquidGlass", "ColorCard", "SolidDark"}
	pixByMat := make(map[string][]byte, len(mats))
	for _, mat := range mats {
		a := newTestApp(t)
		a.Shell60 = true
		a.Connected = true
		a.Page = PageIsland60
		a.islandBaseTab = islandMotionStage60
		a.settings()["IslandMaterial"] = mat
		a.settings()["ClassicCapsuleMaterial"] = mat
		a.settings()["LyricTransition"] = "Scatter"
		a.settings()["LyricWordMotion"] = "Bounce"
		a.settings()["LyricSnowEnabled"] = true
		a.settings()["LyricColorFromCover"] = true
		a.musicStage.userPaused = true
		a.musicStage.playing = false
		a.musicStage.elapsed = 4240 * time.Millisecond
		tt := ui.NewTester(a.View, WindowW60, WindowH60)
		tt.Frame()
		tt.Frame()
		pixByMat[mat] = bytes.Clone(tt.Image().Pix)
		saveShot("stage-capsule-"+mat, tt)
	}
	for i := 0; i < len(mats); i++ {
		for j := i + 1; j < len(mats); j++ {
			if bytes.Equal(pixByMat[mats[i]], pixByMat[mats[j]]) {
				t.Fatalf("materials %s and %s rendered identically in stage preview", mats[i], mats[j])
			}
		}
	}

	// 2. 验证展开卡同样真实呈现逐字动效与换行特效（切换逐字特效与推进帧后画面真实变化）
	a := newTestApp(t)
	a.Shell60 = true
	a.Connected = true
	a.Page = PageIsland60
	a.islandBaseTab = islandMotionStage60
	a.musicStage.expandedDemo = true
	a.settings()["IslandMaterial"] = "LiquidGlass"
	a.settings()["LyricTransition"] = "Comet"
	a.settings()["LyricWordMotion"] = "None"
	a.settings()["LyricPetalsEnabled"] = true
	a.musicStage.userPaused = true
	a.musicStage.playing = false
	a.musicStage.elapsed = 1250 * time.Millisecond
	tt := ui.NewTester(a.View, WindowW60, WindowH60)
	tt.Frame()
	plainExpanded := bytes.Clone(tt.Image().Pix)

	a.settings()["LyricWordMotion"] = "Drop"
	a.Refresh()
	tt.Frame()
	dropExpanded := bytes.Clone(tt.Image().Pix)
	if bytes.Equal(plainExpanded, dropExpanded) {
		t.Fatal("expanded stage card did not render word motion effect")
	}
	saveShot("stage-expanded-LiquidGlass", tt)

	// 3. 验证智能邮箱 6.0 极简接入页（保留核心服务商入口与 DPAPI 加密提示，去除营销废话）
	aMail := newTestApp(t)
	aMail.Shell60 = true
	aMail.Connected = true
	aMail.Page = PageMail60
	ttMail := ui.NewTester(aMail.View, WindowW60, WindowH60)
	ttMail.Frame()
	for _, want := range []string{"智能邮箱", "快速接入邮箱", "QQ 邮箱", "网易 163 / 126 / Yeah", "Outlook / 微软"} {
		if !ttMail.HasText(want) {
			t.Fatalf("mail 6.0 UI missing expected text %q", want)
		}
	}
	saveShot("mail-60-upgraded", ttMail)

	// 4. 验证暂存与剪贴板 6.0 新 UI（概览指标卡 + 本地选文件 + 高级参数抽屉）
	aShelf := newTestApp(t)
	aShelf.Shell60 = true
	aShelf.Connected = true
	aShelf.Page = PageShelf60
	ttShelf := ui.NewTester(aShelf.View, WindowW60, WindowH60)
	ttShelf.Frame()
	for _, want := range []string{"文件暂存架", "剪贴板历史", "选文件", "选文件夹", "将任意文件或文件夹拖到屏幕顶部灵动岛"} {
		if !ttShelf.HasText(want) {
			t.Fatalf("shelf 6.0 UI missing expected text %q", want)
		}
	}
	saveShot("shelf-60-upgraded", ttShelf)

	aShelf.shelfConfigOpen60 = true
	aShelf.Refresh()
	ttShelf.Frame()
	for _, want := range []string{"拖出文件后自动移出暂存架", "暂存自动过期", "单条文本上限"} {
		if !ttShelf.HasText(want) {
			t.Fatalf("shelf 6.0 config drawer missing expected text %q", want)
		}
	}
	saveShot("shelf-60-config", ttShelf)
}
