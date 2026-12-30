//go:build windows

package widgetstudio

import (
	"bytes"
	"crypto/rand"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"unsafe"

	"dotisle/settings/prefs"
	"golang.org/x/sys/windows"
)

const dpapiNoUI = 1 // CRYPTPROTECT_UI_FORBIDDEN

var providerAPIKeyEntropy = []byte("DotIsle.WidgetStudio.ProviderAPIKey.v1")

func cryptAPIKeyDPAPI(raw []byte, encrypt bool) ([]byte, error) {
	if len(raw) == 0 || len(raw) > 16*1024 {
		return nil, errors.New("API Key 数据为空或超过安全长度上限")
	}
	in := windows.DataBlob{Size: uint32(len(raw)), Data: &raw[0]}
	entropy := windows.DataBlob{Size: uint32(len(providerAPIKeyEntropy)), Data: &providerAPIKeyEntropy[0]}
	var out windows.DataBlob
	var err error
	if encrypt {
		err = windows.CryptProtectData(&in, nil, &entropy, 0, nil, dpapiNoUI, &out)
	} else {
		err = windows.CryptUnprotectData(&in, nil, &entropy, 0, nil, dpapiNoUI, &out)
	}
	if err != nil {
		return nil, err
	}
	defer windows.LocalFree(windows.Handle(uintptr(unsafe.Pointer(out.Data))))
	data := unsafe.Slice(out.Data, int(out.Size))
	defer clear(data)
	return append([]byte(nil), data...), nil
}

func protectAPIKey(apiKey string) (string, error) {
	if apiKey == "" {
		return "", nil
	}
	plain := []byte(apiKey)
	defer clear(plain)

	sealed, err := cryptAPIKeyDPAPI(plain, true)
	if err != nil {
		return "", fmt.Errorf("Windows DPAPI 加密 API Key 失败：%w", err)
	}
	// 落盘前强制解密回环校验，确保密文可用
	verified, err := cryptAPIKeyDPAPI(sealed, false)
	if err != nil {
		return "", fmt.Errorf("Windows DPAPI 密文回环校验失败：%w", err)
	}
	defer clear(verified)
	if !bytes.Equal(verified, plain) {
		return "", errors.New("Windows DPAPI 密文回环校验不一致，已中止写入")
	}
	return base64.StdEncoding.EncodeToString(sealed), nil
}

func unprotectAPIKey(cipherB64 string) (string, error) {
	if cipherB64 == "" {
		return "", nil
	}
	sealed, err := base64.StdEncoding.DecodeString(cipherB64)
	if err != nil || len(sealed) == 0 {
		return "", errors.New("API Key DPAPI 密文格式无效或已损坏")
	}
	plain, err := cryptAPIKeyDPAPI(sealed, false)
	if err != nil {
		return "", fmt.Errorf("Windows DPAPI 解密 API Key 失败（可能已损坏或跨机迁移）：%w", err)
	}
	defer clear(plain)
	return string(plain), nil
}

func isHardlinkedFileWindows(path string) bool {
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return false
	}
	h, err := windows.CreateFile(
		p,
		windows.FILE_READ_ATTRIBUTES,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE,
		nil,
		windows.OPEN_EXISTING,
		windows.FILE_FLAG_OPEN_REPARSE_POINT,
		0,
	)
	if err != nil {
		return false
	}
	defer windows.CloseHandle(h)
	var info windows.ByHandleFileInformation
	if err := windows.GetFileInformationByHandle(h, &info); err != nil {
		return false
	}
	return (info.FileAttributes&windows.FILE_ATTRIBUTE_DIRECTORY) == 0 && info.NumberOfLinks > 1
}

func createProtectedTempFile(dir, baseName string) (*os.File, string, error) {
	tokenUser, err := windows.GetCurrentProcessToken().GetTokenUser()
	if err != nil {
		return nil, "", fmt.Errorf("获取当前进程用户 SID 失败：%w", err)
	}
	if tokenUser == nil || tokenUser.User.Sid == nil {
		return nil, "", errors.New("当前进程用户 SID 为空")
	}
	userSID := tokenUser.User.Sid.String()
	sddl, err := buildProviderFileSDDL(userSID)
	if err != nil {
		return nil, "", err
	}
	if !verifyProviderFileSDDL(sddl, userSID) {
		return nil, "", errors.New("受保护文件 SDDL 策略自检失败")
	}
	sd, err := windows.SecurityDescriptorFromString(sddl)
	if err != nil {
		return nil, "", fmt.Errorf("解析受保护文件 SDDL 失败：%w", err)
	}
	dacl, defaulted, err := sd.DACL()
	if err != nil {
		return nil, "", fmt.Errorf("提取受保护文件 DACL 失败：%w", err)
	}
	if dacl == nil || defaulted {
		return nil, "", errors.New("受保护文件 DACL 缺失或为默认继承")
	}

	var nonce [16]byte
	if _, err := rand.Read(nonce[:]); err != nil {
		return nil, "", err
	}
	tmpPath := filepath.Join(dir, "."+baseName+"."+hex.EncodeToString(nonce[:])+".tmp")
	name, err := windows.UTF16PtrFromString(tmpPath)
	if err != nil {
		return nil, "", err
	}
	sa := windows.SecurityAttributes{SecurityDescriptor: sd}
	sa.Length = uint32(unsafe.Sizeof(sa))
	h, err := windows.CreateFile(
		name,
		windows.GENERIC_WRITE,
		0,
		&sa,
		windows.CREATE_NEW,
		windows.FILE_ATTRIBUTE_NORMAL|windows.FILE_FLAG_OPEN_REPARSE_POINT,
		0,
	)
	runtime.KeepAlive(sd)
	if err != nil {
		return nil, "", fmt.Errorf("创建受保护临时文件失败：%w", err)
	}
	return os.NewFile(uintptr(h), tmpPath), tmpPath, nil
}

func writeFileAtomic(path string, data []byte, _ os.FileMode) error {
	dir := filepath.Dir(path)
	if err := checkSafeWorkspacePath(dir, path); err != nil {
		return err
	}
	if isHardlinkedFileWindows(path) {
		return fmt.Errorf("拒绝覆写存在多硬链接的目标文件：%s", path)
	}

	f, tmpPath, err := createProtectedTempFile(dir, filepath.Base(path))
	if err != nil {
		return err
	}
	cleanup := true
	defer func() {
		if cleanup {
			_ = os.Remove(tmpPath)
		}
	}()

	_, writeErr := f.Write(data)
	var syncErr error
	if writeErr == nil {
		syncErr = f.Sync()
	}
	closeErr := f.Close()
	if err := errors.Join(writeErr, syncErr, closeErr); err != nil {
		return err
	}

	if prefs.IsSymlinkOrReparsePath(path) || isHardlinkedFileWindows(path) {
		return fmt.Errorf("拒绝将临时文件替换到符号链接、重解析点或硬链接目标：%s", path)
	}
	srcPtr, err := windows.UTF16PtrFromString(tmpPath)
	if err != nil {
		return err
	}
	dstPtr, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	if err := windows.MoveFileEx(srcPtr, dstPtr, windows.MOVEFILE_REPLACE_EXISTING|windows.MOVEFILE_WRITE_THROUGH); err != nil {
		return fmt.Errorf("原子替换目标文件失败：%w", err)
	}
	cleanup = false
	return nil
}
