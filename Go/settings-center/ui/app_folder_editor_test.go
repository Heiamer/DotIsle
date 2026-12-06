package ui

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

func TestAppFolderEditorRoundTripsExistingItems(t *testing.T) {
	items := appFolderConfigItems(map[string]any{"items": []any{
		"Explorer|C:\\Windows\\explorer.exe", "", "图标|C:\\Tools\\应用.lnk|C:\\Images\\图标.png",
	}})
	saved, err := parseAppFolderEditorItems(strings.Join(items, "\r\n"))
	if err != "" || !reflect.DeepEqual(saved, items) {
		t.Fatalf("round trip got %q, %q", saved, err)
	}
	name, icon := appFolderPreviewEntry(saved[2])
	if name != "图标" || icon != "C:\\Images\\图标.png" {
		t.Fatalf("preview entry got %q, %q", name, icon)
	}
	if _, err := parseAppFolderEditorItems(strings.Repeat("应用", 172)); err == "" {
		t.Fatal("accepted an entry over the UTF-8 byte limit")
	}
}

func TestAppFolderEditorReadsExplicitPNG(t *testing.T) {
	path := filepath.Join(t.TempDir(), "图标.png")
	file, err := os.Create(path)
	if err != nil {
		t.Fatal(err)
	}
	icon := image.NewNRGBA(image.Rect(0, 0, 130, 130))
	icon.SetNRGBA(10, 10, color.NRGBA{R: 200, A: 255})
	if err := png.Encode(file, icon); err != nil {
		file.Close()
		t.Fatal(err)
	}
	if err := file.Close(); err != nil {
		t.Fatal(err)
	}
	if readAppFolderPreviewBitmap(path) == nil || readAppFolderPreviewBitmap(path+".missing") != nil {
		t.Fatal("available and missing images must produce different preview results")
	}
}
