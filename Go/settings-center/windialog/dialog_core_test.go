package windialog

import (
	"encoding/binary"
	"strings"
	"testing"
)

func TestPackTaskDialogConfig64Offsets(t *testing.T) {
	packed := PackTaskDialogConfig64(TaskDialogPointers{
		ParentHWND:     0x1122334455667788,
		Flags:          TDFAllowDialogCancellation | TDFSizeToContent,
		CommonButtons:  TDCBFOKButton,
		WindowTitlePtr: 0x0102030405060708,
		MainIcon:       TDErrorIcon,
		MainInstrPtr:   0x1112131415161718,
		ContentPtr:     0x2122232425262728,
		CallbackPtr:    0x3132333435363738,
		CallbackData:   1,
	})
	if len(packed) != TaskDialogConfigSize64 {
		t.Fatalf("packed size = %d, want %d", len(packed), TaskDialogConfigSize64)
	}
	if got := binary.LittleEndian.Uint32(packed[0:4]); got != 160 {
		t.Fatalf("cbSize = %d, want 160", got)
	}
	if got := binary.LittleEndian.Uint64(packed[4:12]); got != 0x1122334455667788 {
		t.Fatalf("hwndParent = 0x%X", got)
	}
	if got := binary.LittleEndian.Uint32(packed[20:24]); got != (TDFAllowDialogCancellation | TDFSizeToContent) {
		t.Fatalf("dwFlags = 0x%X", got)
	}
	if got := binary.LittleEndian.Uint32(packed[24:28]); got != TDCBFOKButton {
		t.Fatalf("dwCommonButtons = 0x%X", got)
	}
	if got := binary.LittleEndian.Uint64(packed[28:36]); got != 0x0102030405060708 {
		t.Fatalf("pszWindowTitle = 0x%X", got)
	}
	if got := binary.LittleEndian.Uint64(packed[36:44]); got != TDErrorIcon {
		t.Fatalf("pszMainIcon = 0x%X", got)
	}
	if got := binary.LittleEndian.Uint64(packed[140:148]); got != 0x3132333435363738 {
		t.Fatalf("pfCallback = 0x%X", got)
	}
	if got := binary.LittleEndian.Uint64(packed[148:156]); got != 1 {
		t.Fatalf("lpCallbackData = %d, want 1", got)
	}
}

func TestValidateAndCheckTaskDialog(t *testing.T) {
	spec := BuildErrorTaskDialogSpec("点屿 · 控制中心", "硬件渲染不可用", "请检查驱动", 0x1234, true)
	if err := ValidateTaskDialogSpec(spec); err != nil {
		t.Fatalf("valid spec rejected: %v", err)
	}
	if err := ValidateTaskDialogSpec(TaskDialogSpec{WindowTitle: "", Content: "x"}); err == nil {
		t.Fatal("empty title should fail validation")
	}
	if err := ValidateTaskDialogSpec(TaskDialogSpec{WindowTitle: "t"}); err == nil {
		t.Fatal("empty instruction and content should fail validation")
	}
	if err := CheckTaskDialogResult(HRESULT_OK); err != nil {
		t.Fatalf("S_OK should pass: %v", err)
	}
	if err := CheckTaskDialogResult(0x80070057); err == nil {
		t.Fatal("E_INVALIDARG must return error without silent fallback")
	}
}

func TestBuildFileDialogFlags(t *testing.T) {
	openFlags := BuildFileDialogFlags(ModeOpenFile)
	if openFlags&(FOSNoChangeDir|FOSForceFileSystem|FOSPathMustExist|FOSFileMustExist) != (FOSNoChangeDir | FOSForceFileSystem | FOSPathMustExist | FOSFileMustExist) {
		t.Fatalf("open flags missing required bits: 0x%X", openFlags)
	}
	if openFlags&FOSPickFolders != 0 || openFlags&FOSOverwritePrompt != 0 {
		t.Fatalf("open flags contain unexpected bits: 0x%X", openFlags)
	}

	saveFlags := BuildFileDialogFlags(ModeSaveFile)
	if saveFlags&(FOSNoChangeDir|FOSForceFileSystem|FOSPathMustExist|FOSOverwritePrompt) != (FOSNoChangeDir | FOSForceFileSystem | FOSPathMustExist | FOSOverwritePrompt) {
		t.Fatalf("save flags missing required bits: 0x%X", saveFlags)
	}

	folderFlags := BuildFileDialogFlags(ModePickFolder)
	if folderFlags&(FOSNoChangeDir|FOSForceFileSystem|FOSPathMustExist|FOSPickFolders) != (FOSNoChangeDir | FOSForceFileSystem | FOSPathMustExist | FOSPickFolders) {
		t.Fatalf("folder flags missing required bits: 0x%X", folderFlags)
	}
}

func TestParseDoubleNulFilter(t *testing.T) {
	raw := "图片文件\x00*.png;*.jpg;*.jpeg;*.bmp\x00所有文件\x00*.*\x00\x00"
	specs := ParseDoubleNulFilter(raw)
	if len(specs) != 2 {
		t.Fatalf("got %d specs, want 2", len(specs))
	}
	if specs[0].Name != "图片文件" || specs[0].Pattern != "*.png;*.jpg;*.jpeg;*.bmp" {
		t.Fatalf("unexpected first spec: %+v", specs[0])
	}
	if specs[1].Name != "所有文件" || specs[1].Pattern != "*.*" {
		t.Fatalf("unexpected second spec: %+v", specs[1])
	}
	if got := ParseDoubleNulFilter(""); len(got) != 0 {
		t.Fatalf("empty filter should produce 0 specs, got %d", len(got))
	}
}

func TestClassifyFileDialogHRESULTAndLongPath(t *testing.T) {
	if cancelled, err := ClassifyFileDialogHRESULT(HRESULT_OK); cancelled || err != nil {
		t.Fatalf("S_OK misclassified: cancelled=%v err=%v", cancelled, err)
	}
	if cancelled, err := ClassifyFileDialogHRESULT(HRESULT_CANCELLED); !cancelled || err != nil {
		t.Fatalf("ERROR_CANCELLED misclassified: cancelled=%v err=%v", cancelled, err)
	}
	if cancelled, err := ClassifyFileDialogHRESULT(0x80004005); cancelled || err == nil {
		t.Fatalf("E_FAIL must be error and not cancelled: cancelled=%v err=%v", cancelled, err)
	}

	// 验证超过 260 字符的超长路径完整保留，不被 MAX_PATH 截断
	longPath := `C:\Users\DotIsle\` + strings.Repeat("deep_folder_segment_", 16) + `calendar_export.ics`
	if len(longPath) <= 260 {
		t.Fatalf("test path must exceed 260 chars, got %d", len(longPath))
	}
	if got := NormalizeLongDialogPath("  " + longPath + "  "); got != longPath {
		t.Fatalf("long path altered or truncated: len=%d want=%d", len(got), len(longPath))
	}
}
