//go:build windows

package mailbox

import (
	"bytes"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"unsafe"

	"golang.org/x/sys/windows"
)

const noUI = 1                // CRYPTPROTECT_UI_FORBIDDEN
func path(data string) string { return filepath.Join(data, "mail-account.dpapi") }
func crypt(raw []byte, encrypt bool) ([]byte, error) {
	return cryptWithEntropy(raw, encrypt, nil)
}

func cryptWithEntropy(raw []byte, encrypt bool, context []byte) ([]byte, error) {
	if len(raw) == 0 || len(raw) > 256*1024 {
		return nil, errors.New("邮件账户配置无效")
	}
	in := windows.DataBlob{Size: uint32(len(raw)), Data: &raw[0]}
	var out windows.DataBlob
	var entropy *windows.DataBlob
	if len(context) != 0 {
		entropy = &windows.DataBlob{Size: uint32(len(context)), Data: &context[0]}
	}
	var err error
	if encrypt {
		err = windows.CryptProtectData(&in, nil, entropy, 0, nil, noUI, &out)
	} else {
		err = windows.CryptUnprotectData(&in, nil, entropy, 0, nil, noUI, &out)
	}
	if err != nil {
		return nil, err
	}
	defer windows.LocalFree(windows.Handle(uintptr(unsafe.Pointer(out.Data))))
	data := unsafe.Slice(out.Data, int(out.Size))
	defer clear(data)
	return append([]byte(nil), data...), nil
}

// Keep the original path so an upgrade can atomically replace the single-account
// format without leaving an old credential file to resurrect after removal.
const MaxAccounts = 24

type accountStore struct {
	Version  int       `json:"version"`
	Accounts []Account `json:"accounts"`
}

func (a Account) ID() string { return strings.ToLower(strings.TrimSpace(a.Address)) }

func validateAccounts(accounts []Account) ([]Account, error) {
	if len(accounts) > MaxAccounts {
		return nil, errors.New("已达到邮箱账户数量上限")
	}
	result := make([]Account, 0, len(accounts))
	seen := make(map[string]bool, len(accounts))
	for _, account := range accounts {
		account, err := Validate(account)
		if err != nil {
			return nil, err
		}
		if seen[account.ID()] {
			return nil, errors.New("该邮箱已添加")
		}
		seen[account.ID()] = true
		result = append(result, account)
	}
	return result, nil
}

func LoadAccounts(data string) ([]Account, error) {
	b, err := os.ReadFile(path(data))
	if err != nil {
		return nil, err
	}
	raw, err := crypt(b, false)
	if err != nil {
		return nil, err
	}
	defer clear(raw)
	var store accountStore
	if err := json.Unmarshal(raw, &store); err != nil {
		return nil, err
	}
	switch store.Version {
	case 0:
		var legacy Account
		if err := json.Unmarshal(raw, &legacy); err != nil {
			return nil, err
		}
		return validateAccounts([]Account{legacy})
	case 1:
		if store.Accounts == nil {
			return nil, errors.New("邮箱凭据缺少账户列表")
		}
		return validateAccounts(store.Accounts)
	default:
		return nil, errors.New("邮箱凭据版本不受支持")
	}
}

func SaveAccounts(data string, accounts []Account) error {
	accounts, err := validateAccounts(accounts)
	if err != nil {
		return err
	}
	if len(accounts) == 0 {
		return Forget(data)
	}
	raw, err := json.Marshal(accountStore{Version: 1, Accounts: accounts})
	if err != nil {
		return err
	}
	defer clear(raw)
	return saveProtected(data, raw)
}

func saveProtected(data string, raw []byte) error {
	b, err := crypt(raw, true)
	if err != nil {
		return err
	}
	// Verify the sealed bytes before they replace the on-disk credentials.
	verified, err := crypt(b, false)
	if err != nil {
		return err
	}
	defer clear(verified)
	if !bytes.Equal(verified, raw) {
		return errors.New("无法验证加密后的邮箱凭据")
	}
	if err := os.MkdirAll(data, 0700); err != nil {
		return err
	}
	f, err := os.CreateTemp(data, "mail-account-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, writeErr := f.Write(b)
	var syncErr error
	if writeErr == nil {
		syncErr = f.Sync()
	}
	closeErr := f.Close()
	if err := errors.Join(writeErr, syncErr, closeErr); err != nil {
		return err
	}
	return os.Rename(f.Name(), path(data))
}

func Forget(data string) error {
	err := os.Remove(path(data))
	if os.IsNotExist(err) {
		return nil
	}
	return err
}
