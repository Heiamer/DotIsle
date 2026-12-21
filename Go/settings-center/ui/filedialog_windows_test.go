//go:build windows

package ui

import (
	"os"
	"testing"
)

func TestParseFilterSpecs(t *testing.T) {
	specs := parseFilterSpecs("图片文件\x00*.png;*.jpg;*.jpeg;*.bmp\x00所有文件\x00*.*\x00\x00")
	if len(specs) != 2 {
		t.Fatalf("got %d specs, want 2: %+v", len(specs), specs)
	}
	if specs[0].Name != "图片文件" || specs[0].Spec != "*.png;*.jpg;*.jpeg;*.bmp" {
		t.Fatalf("unexpected spec[0]: %+v", specs[0])
	}
	if specs[1].Name != "所有文件" || specs[1].Spec != "*.*" {
		t.Fatalf("unexpected spec[1]: %+v", specs[1])
	}

	singleTerminated := parseFilterSpecs("DotIsle Backup (*.json)\x00*.json\x00All Files (*.*)\x00*.*\x00")
	if len(singleTerminated) != 2 || singleTerminated[0].Spec != "*.json" || singleTerminated[1].Spec != "*.*" {
		t.Fatalf("single-NUL terminated filter parse failed: %+v", singleTerminated)
	}
	if empty := parseFilterSpecs(""); len(empty) != 0 {
		t.Fatalf("empty filter should produce 0 specs, got %d", len(empty))
	}
}

func TestFileDialogFlagsPreserveWorkingDirectory(t *testing.T) {
	if ofnNoChangeDir != 0x00000008 {
		t.Fatalf("ofnNoChangeDir = 0x%x, want 0x8", ofnNoChangeDir)
	}
	if fosNoChangeDir != 0x00000008 {
		t.Fatalf("fosNoChangeDir = 0x%x, want 0x8", fosNoChangeDir)
	}
	if openFileComOptions()&fosNoChangeDir == 0 {
		t.Fatal("openFileComOptions missing FOS_NOCHANGEDIR")
	}
	if saveFileComOptions()&fosNoChangeDir == 0 {
		t.Fatal("saveFileComOptions missing FOS_NOCHANGEDIR")
	}
	if openFolderComOptions()&fosNoChangeDir == 0 {
		t.Fatal("openFolderComOptions missing FOS_NOCHANGEDIR")
	}
	if openFolderComOptions()&fosPickFolders == 0 {
		t.Fatal("openFolderComOptions missing FOS_PICKFOLDERS")
	}
	if openFileFallbackFlags()&ofnNoChangeDir == 0 {
		t.Fatal("openFileFallbackFlags missing OFN_NOCHANGEDIR")
	}
	if saveFileFallbackFlags()&ofnNoChangeDir == 0 {
		t.Fatal("saveFileFallbackFlags missing OFN_NOCHANGEDIR")
	}
}

func TestComFileDialogConfigureAndWorkingDirectoryInvariance(t *testing.T) {
	cwdBefore, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	tempDir := t.TempDir()

	cases := []struct {
		name     string
		params   comDialogParams
		wantFlag uint32
	}{
		{
			name: "IFileOpenDialog file picker",
			params: comDialogParams{
				clsid:      &clsidFileOpenDialog,
				iid:        &iidIFileOpenDialog,
				title:      "选择背景图片",
				filter:     filterImages,
				initialDir: tempDir,
				options:    openFileComOptions(),
			},
			wantFlag: fosNoChangeDir | fosForceFileSystem | fosFileMustExist,
		},
		{
			name: "IFileSaveDialog save picker",
			params: comDialogParams{
				clsid:       &clsidFileSaveDialog,
				iid:         &iidIFileSaveDialog,
				title:       "导出配置备份",
				filter:      "DotIsle Backup (*.json)\x00*.json\x00All Files (*.*)\x00*.*\x00",
				initialDir:  tempDir,
				defaultName: "backup.json",
				defExt:      "json",
				options:     saveFileComOptions(),
			},
			wantFlag: fosNoChangeDir | fosForceFileSystem | fosOverwritePrompt,
		},
		{
			name: "IFileOpenDialog folder picker",
			params: comDialogParams{
				clsid:      &clsidFileOpenDialog,
				iid:        &iidIFileOpenDialog,
				title:      "选择本地歌词文件夹",
				initialDir: tempDir,
				options:    openFolderComOptions(),
			},
			wantFlag: fosPickFolders | fosNoChangeDir | fosForceFileSystem,
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			_, err := runInSTA(func() (string, error) {
				dlg, cleanup, err := createAndConfigureFileDialog(tc.params)
				if err != nil {
					return "", err
				}
				defer cleanup()
				opts, hr := dlg.GetOptions()
				if int32(hr) < 0 {
					t.Fatalf("GetOptions failed: 0x%08x", hr)
				}
				if opts&tc.wantFlag != tc.wantFlag {
					t.Fatalf("GetOptions = 0x%08x, missing required flags 0x%08x", opts, tc.wantFlag)
				}
				return "", nil
			})
			if err != nil {
				t.Fatalf("%s failed: %v", tc.name, err)
			}
			cwdAfter, err := os.Getwd()
			if err != nil {
				t.Fatal(err)
			}
			if cwdAfter != cwdBefore {
				t.Fatalf("working directory mutated: before=%q after=%q", cwdBefore, cwdAfter)
			}
		})
	}
}

func TestComFailureFallbackAlwaysSetsOfnNoChangeDir(t *testing.T) {
	cwdBefore, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	origCoInit := coInitExFn
	origOpen := getOpenFileNameFn
	origSave := getSaveFileNameFn
	defer func() {
		coInitExFn = origCoInit
		getOpenFileNameFn = origOpen
		getSaveFileNameFn = origSave
	}()

	coInitExFn = func(_, _ uintptr) uint32 {
		return 0x80004005 // E_FAIL
	}

	var openFlags uint32
	getOpenFileNameFn = func(ofn *openFileName) bool {
		openFlags = ofn.Flags
		return false
	}
	var saveFlags uint32
	getSaveFileNameFn = func(ofn *openFileName) bool {
		saveFlags = ofn.Flags
		return false
	}

	_ = openFileDialog(0, "Open", filterImages, t.TempDir())
	if openFlags&ofnNoChangeDir == 0 {
		t.Fatalf("openFileDialog fallback flags 0x%08x missing OFN_NOCHANGEDIR", openFlags)
	}
	_ = saveFileDialog(0, "Save", "Backup\x00*.json\x00\x00", t.TempDir(), "test.json", "json")
	if saveFlags&ofnNoChangeDir == 0 {
		t.Fatalf("saveFileDialog fallback flags 0x%08x missing OFN_NOCHANGEDIR", saveFlags)
	}
	if got := openFolderDialog(0, "Folder"); got != "" {
		t.Fatalf("openFolderDialog should return empty string when COM fails, got %q", got)
	}

	cwdAfter, err := os.Getwd()
	if err != nil {
		t.Fatal(err)
	}
	if cwdAfter != cwdBefore {
		t.Fatalf("fallback mutated working directory: before=%q after=%q", cwdBefore, cwdAfter)
	}
}
