//go:build windows && (!dotisle_mygo_fontfile || (!amd64 && !arm64))

package ui

import (
	"fmt"
	"io"
	"os"

	"github.com/egoist/mygo/ui"
)

func registerFontFile(path, family string) error {
	file, err := os.Open(path)
	if err != nil {
		return err
	}
	defer file.Close()
	info, err := file.Stat()
	if err != nil {
		return err
	}
	if !info.Mode().IsRegular() || info.Size() <= 0 || info.Size() > 64<<20 {
		return fmt.Errorf("invalid font size: %d", info.Size())
	}
	data := make([]byte, int(info.Size()))
	if _, err := io.ReadFull(file, data); err != nil {
		return err
	}
	return ui.RegisterFont(data, family)
}
