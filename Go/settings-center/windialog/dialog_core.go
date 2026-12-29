// Package windialog 提供现代 Windows 对话框封装（comctl32 v6 TaskDialogIndirect 与
// COM IFileOpenDialog / IFileSaveDialog），并将全部参数构造、二进制打包与错误语义
// 抽离为跨平台纯 Go 核心以便在 Linux/Windows 上执行竞态与单元测试。
package windialog

import (
	"encoding/binary"
	"errors"
	"fmt"
	"strings"
)

// Windows FILEOPENDIALOGOPTIONS 常用标志位。
const (
	FOSOverwritePrompt uint32 = 0x00000002
	FOSNoChangeDir     uint32 = 0x00000008
	FOSPickFolders     uint32 = 0x00000020
	FOSForceFileSystem uint32 = 0x00000040
	FOSPathMustExist   uint32 = 0x00000800
	FOSFileMustExist   uint32 = 0x00001000
)

// Windows 常见 HRESULT 常量。
const (
	HRESULT_OK        uint32 = 0x00000000
	HRESULT_CANCELLED uint32 = 0x800704C7 // HRESULT_FROM_WIN32(ERROR_CANCELLED)
)

// TaskDialogIndirect 标志与按钮常量。
const (
	TDFAllowDialogCancellation uint32 = 0x0008
	TDFPositionRelativeToWin   uint32 = 0x1000
	TDFSizeToContent           uint32 = 0x01000000
	TDCBFOKButton              uint32 = 0x0001
	TDNCreated                 uint32 = 0

	// MAKEINTRESOURCEW(-2) / MAKEINTRESOURCEW(-3)
	TDErrorIcon       uint64 = 0x0000FFFE
	TDInformationIcon uint64 = 0x0000FFFD

	// 64 位 Windows 下 TASKDIALOGCONFIG 采用 pshpack1.h 1 字节对齐，总长固定 160 字节。
	TaskDialogConfigSize64 = 160
)

// FileDialogMode 表示 COM 文件/目录对话框的工作模式。
type FileDialogMode int

const (
	ModeOpenFile FileDialogMode = iota
	ModeSaveFile
	ModePickFolder
)

// FileFilterSpec 对应 Windows COMDLG_FILTERSPEC（名称 + 通配符模式）。
type FileFilterSpec struct {
	Name    string
	Pattern string
}

// TaskDialogSpec 描述现代 TaskDialogIndirect 提示框参数。
type TaskDialogSpec struct {
	ParentHWND      uintptr
	WindowTitle     string
	MainInstruction string
	Content         string
	IsError         bool
	DarkMode        bool
}

// TaskDialogPointers 用于将 TaskDialogConfig64 序列化为 1 字节对齐二进制结构。
type TaskDialogPointers struct {
	ParentHWND     uint64
	Flags          uint32
	CommonButtons  uint32
	WindowTitlePtr uint64
	MainIcon       uint64
	MainInstrPtr   uint64
	ContentPtr     uint64
	CallbackPtr    uint64
	CallbackData   uint64
}

// BuildErrorTaskDialogSpec 构造标准错误提示 TaskDialog 规格。
func BuildErrorTaskDialogSpec(windowTitle, mainInstruction, content string, parentHWND uintptr, darkMode bool) TaskDialogSpec {
	return TaskDialogSpec{
		ParentHWND:      parentHWND,
		WindowTitle:     strings.TrimSpace(windowTitle),
		MainInstruction: strings.TrimSpace(mainInstruction),
		Content:         strings.TrimSpace(content),
		IsError:         true,
		DarkMode:        darkMode,
	}
}

// ValidateTaskDialogSpec 校验 TaskDialog 参数是否有效。
func ValidateTaskDialogSpec(spec TaskDialogSpec) error {
	if strings.TrimSpace(spec.WindowTitle) == "" {
		return errors.New("TaskDialog 标题不能为空")
	}
	if strings.TrimSpace(spec.MainInstruction) == "" && strings.TrimSpace(spec.Content) == "" {
		return errors.New("TaskDialog 主指令与正文不能同时为空")
	}
	return nil
}

// PackTaskDialogConfig64 按 Windows SDK pshpack1.h 精确 1 字节对齐布局打包 64 位 TASKDIALOGCONFIG（160 字节）。
func PackTaskDialogConfig64(p TaskDialogPointers) [TaskDialogConfigSize64]byte {
	var buf [TaskDialogConfigSize64]byte
	binary.LittleEndian.PutUint32(buf[0:4], TaskDialogConfigSize64)
	binary.LittleEndian.PutUint64(buf[4:12], p.ParentHWND)
	// buf[12:20] hInstance = 0
	binary.LittleEndian.PutUint32(buf[20:24], p.Flags)
	binary.LittleEndian.PutUint32(buf[24:28], p.CommonButtons)
	binary.LittleEndian.PutUint64(buf[28:36], p.WindowTitlePtr)
	binary.LittleEndian.PutUint64(buf[36:44], p.MainIcon)
	binary.LittleEndian.PutUint64(buf[44:52], p.MainInstrPtr)
	binary.LittleEndian.PutUint64(buf[52:60], p.ContentPtr)
	// buf[60:140] buttons / radio / verification / expanded / footer = 0
	binary.LittleEndian.PutUint64(buf[140:148], p.CallbackPtr)
	binary.LittleEndian.PutUint64(buf[148:156], p.CallbackData)
	// buf[156:160] cxWidth = 0
	return buf
}

// CheckTaskDialogResult 校验 TaskDialogIndirect 返回的 HRESULT（绝不静默吞错）。
func CheckTaskDialogResult(hr uint32) error {
	if hr == HRESULT_OK {
		return nil
	}
	return fmt.Errorf("TaskDialogIndirect 调用失败（HRESULT=0x%08X），请检查 comctl32 v6 清单是否已嵌入", hr)
}

// BuildFileDialogFlags 按模式构造 COM IFileDialog 强制标志位。
// 所有模式均强制开启 FOS_NOCHANGEDIR | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST。
func BuildFileDialogFlags(mode FileDialogMode) uint32 {
	flags := FOSNoChangeDir | FOSForceFileSystem | FOSPathMustExist
	switch mode {
	case ModeOpenFile:
		flags |= FOSFileMustExist
	case ModeSaveFile:
		flags |= FOSOverwritePrompt
	case ModePickFolder:
		flags |= FOSPickFolders
	}
	return flags
}

// ParseDoubleNulFilter 将历史双 NUL 结尾过滤串（"描述\x00*.ext\x00\x00"）解析为 COMDLG_FILTERSPEC 列表。
func ParseDoubleNulFilter(raw string) []FileFilterSpec {
	trimmed := strings.TrimRight(raw, "\x00")
	if trimmed == "" {
		return nil
	}
	parts := strings.Split(trimmed, "\x00")
	specs := make([]FileFilterSpec, 0, len(parts)/2)
	for i := 0; i+1 < len(parts); i += 2 {
		name := strings.TrimSpace(parts[i])
		pattern := strings.TrimSpace(parts[i+1])
		if name == "" || pattern == "" {
			continue
		}
		specs = append(specs, FileFilterSpec{Name: name, Pattern: pattern})
	}
	return specs
}

// ClassifyFileDialogHRESULT 严格区分 COM IFileDialog 成功、用户主动取消与真实系统异常。
func ClassifyFileDialogHRESULT(hr uint32) (cancelled bool, err error) {
	if hr == HRESULT_OK {
		return false, nil
	}
	if hr == HRESULT_CANCELLED {
		return true, nil
	}
	return false, fmt.Errorf("COM IFileDialog 调用失败（HRESULT=0x%08X）", hr)
}

// NormalizeLongDialogPath 规范化 IShellItem::GetDisplayName 返回路径，完整保留超过 260 字符的长路径。
func NormalizeLongDialogPath(path string) string {
	return strings.TrimSpace(path)
}
