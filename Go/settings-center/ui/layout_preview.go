package ui

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"image"
	"image/png"

	"github.com/egoist/mygo/ui"
)

type layoutPreviewFrame struct {
	Width, Height, Padding float64
	Bitmap                 *ui.Bitmap
}

func layoutJSON(value any) string { raw, _ := json.Marshal(value); return string(raw) }

func (a *App) musicPreviewAppearance() []any {
	preview, _ := a.State["musicPreview"].(map[string]any)
	appearance := []any{preview["width"], a.State["settingsDark"]}
	for _, key := range []string{
		"FontSize", "IslandFontFamilyRender", "ClassicCapsuleMaterial", "IslandMaterial", "IslandSizeMode", "MiniMaterial", "MiniExpandedMaterial", "PopupMaterial",
		"IslandColorSource", "IslandDynamicSeedColor", "DynamicColorHighContrast", "ExpandedMonetEnabled",
		"ExpandedCoverOverlay", "ExpandedTextColor", "ExpandedComponentColor", "LyricProgressColor", "LyricColorFromCover", "TransportTheme",
		"AcrylicCardFrost", "AcrylicCardOpacity", "IslandOpacity", "Translation", "TranslationButton", "Motion",
		"MusicExpandedLayout", "ProgressBarGlow", "MusicLyricGlow", "ProgressBarStyle", "ProgressBarThumb", "ProgressBarThumbEnabled", "ProgressBarThumbSpin",
	} {
		appearance = append(appearance, a.pref(key))
	}
	return appearance
}

func decodeLayoutPreview(reply map[string]any) (*layoutPreviewFrame, image.Image, error) {
	if reply["success"] != true {
		return nil, nil, fmt.Errorf("%s", stateString(reply, "原生预览不可用", "message"))
	}
	encoded, _ := reply["png"].(string)
	data, err := base64.StdEncoding.DecodeString(encoded)
	if err != nil {
		return nil, nil, err
	}
	img, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return nil, nil, err
	}
	next := new(layoutPreviewFrame)
	for k, dst := range map[string]*float64{"width": &next.Width, "height": &next.Height, "padding": &next.Padding} {
		*dst, _ = reply[k].(float64)
	}
	if next.Width <= 0 || next.Height <= 0 || next.Padding < 0 {
		return nil, nil, fmt.Errorf("原生预览尺寸无效")
	}

	return next, img, nil
}
