//go:build windows

package ui

import (
	"os"
	"testing"
	"unsafe"

	"golang.org/x/sys/windows"
)

func TestSaveCalendarCredentialDPAPIRoundTripAndControlCharReject(t *testing.T) {
	dir := t.TempDir()

	// 1. 拒绝含换行符的用户名或密码（防 CRLF / \n 分隔符注入）
	if _, err := saveCalendarCredentialDPAPI(dir, "cal-sec", "bad\nuser", "secret"); err == nil {
		t.Fatal("expected newline in username to be rejected")
	}
	if _, err := saveCalendarCredentialDPAPI(dir, "cal-sec", "user", "bad\r\nsecret"); err == nil {
		t.Fatal("expected CRLF in secret to be rejected")
	}

	// 2. 正常 DPAPI 加密落盘并真实解密验证往返一致
	path, err := saveCalendarCredentialDPAPI(dir, "cal-sec", "alice@example.com", "app-pass-9876")
	if err != nil {
		t.Fatalf("saveCalendarCredentialDPAPI failed: %v", err)
	}
	cipher, err := os.ReadFile(path)
	if err != nil || len(cipher) == 0 {
		t.Fatalf("failed to read dpapi file: %v", err)
	}
	var inBlob, outBlob windows.DataBlob
	inBlob.Size = uint32(len(cipher))
	inBlob.Data = &cipher[0]
	if err := windows.CryptUnprotectData(&inBlob, nil, nil, 0, nil, windows.CRYPTPROTECT_UI_FORBIDDEN, &outBlob); err != nil {
		t.Fatalf("CryptUnprotectData failed: %v", err)
	}
	defer windows.LocalFree(windows.Handle(unsafe.Pointer(outBlob.Data)))
	plain := string(unsafe.Slice(outBlob.Data, outBlob.Size))
	if plain != "alice@example.com\napp-pass-9876" {
		t.Fatalf("DPAPI round-trip mismatch: got %q", plain)
	}
}
