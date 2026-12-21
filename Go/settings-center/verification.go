package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"

	"dotisle/settings/desktop"
	"dotisle/settings/themes"
	"dotisle/settings/ui"
)

var (
	layoutHealthCheck = desktop.Layout
	themeTokensSource = themes.Tokens60
	themeHealthCheck  = func() error {
		return verifyThemeTokens(themeTokensSource)
	}
)

func verifyThemeTokens(tokensOf func(bool) themes.Palette60) error {
	if tokensOf == nil {
		return errors.New("主题令牌提供器未初始化")
	}
	light := tokensOf(false)
	dark := tokensOf(true)
	if light.Dark {
		return errors.New("浅色主题令牌 Dark 标记异常：期望 false")
	}
	if !dark.Dark {
		return errors.New("暗色主题令牌 Dark 标记异常：期望 true")
	}
	if light.BgCanvas == 0 {
		return errors.New("浅色主题令牌 BgCanvas 颜色为空")
	}
	if light.BgCanvas == dark.BgCanvas {
		return fmt.Errorf("浅色与暗色主题画布色相同：0x%06X", light.BgCanvas)
	}
	for _, item := range []struct {
		mode    string
		palette themes.Palette60
	}{
		{mode: "浅色", palette: light},
		{mode: "暗色", palette: dark},
	} {
		for _, token := range []struct {
			name  string
			value uint32
		}{
			{name: "BgSurface", value: item.palette.BgSurface},
			{name: "TextPrimary", value: item.palette.TextPrimary},
			{name: "Accent", value: item.palette.Accent},
			{name: "SemFocus", value: item.palette.SemFocus},
			{name: "SemCritical", value: item.palette.SemCritical},
		} {
			if token.value == 0 {
				return fmt.Errorf("%s主题令牌 %s 颜色为空", item.mode, token.name)
			}
		}
	}
	return nil
}

// Health runs before the single-instance gate and never starts the UI or core.
func verifyCenter(output string, capture bool) error {
	if err := os.MkdirAll(output, 0755); err != nil {
		return err
	}
	_, err := layoutHealthCheck(map[string]any{})
	if err == nil {
		err = themeHealthCheck()
	}
	if err == nil && capture {
		err = ui.Verify(filepath.Join(output, "control-center"))
	}
	if err == nil && capture {
		err = desktop.Verify(filepath.Join(output, "desktop"))
	}
	report := map[string]any{"success": err == nil, "frontend": "go", "desktop": "C ABI 1"}
	if err != nil {
		report["error"] = err.Error()
	}
	raw, _ := json.MarshalIndent(report, "", "  ")
	writeErr := os.WriteFile(filepath.Join(output, "report.json"), raw, 0644)
	if err != nil {
		return err
	}
	return writeErr
}
