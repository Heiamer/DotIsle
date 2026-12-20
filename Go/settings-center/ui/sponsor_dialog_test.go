package ui

import (
	"bytes"
	"image/png"
	"testing"
)

func TestSponsorEmbeddedQRAssets(t *testing.T) {
	cases := []struct {
		name  string
		raw   []byte
		wantW int
		wantH int
	}{
		{name: "wechat", raw: sponsorWechatPNG, wantW: 420, wantH: 420},
		{name: "alipay", raw: sponsorAlipayPNG, wantW: 360, wantH: 540},
	}
	for _, tc := range cases {
		cfg, err := png.DecodeConfig(bytes.NewReader(tc.raw))
		if err != nil {
			t.Fatalf("%s QR PNG decode failed: %v", tc.name, err)
		}
		if cfg.Width != tc.wantW || cfg.Height != tc.wantH {
			t.Fatalf("%s QR PNG dimensions = %dx%d, want %dx%d", tc.name, cfg.Width, cfg.Height, tc.wantW, tc.wantH)
		}
	}

	foundExistingSponsor := false
	for _, name := range sponsorWallNames {
		if name == "💖 爱发电用户_cd84b" {
			foundExistingSponsor = true
			break
		}
	}
	if !foundExistingSponsor {
		t.Fatalf("sponsorWallNames missing preserved sponsor 💖 爱发电用户_cd84b: %v", sponsorWallNames)
	}
}
