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

func TestSponsorDialogLayoutTextScalingAndScroll(t *testing.T) {
	base := computeSponsorDialogLayout(640, 560, 1.0, len(sponsorWallNames))
	mid := computeSponsorDialogLayout(640, 560, 1.5, len(sponsorWallNames))
	large := computeSponsorDialogLayout(640, 560, 2.0, len(sponsorWallNames))

	for _, tc := range []struct {
		name string
		ts   float32
		lay  sponsorDialogLayout
	}{
		{"1.0x", 1.0, base},
		{"1.5x", 1.5, mid},
		{"2.0x", 2.0, large},
	} {
		l := tc.lay
		if l.subY <= l.titleY+LineHeight(clampSize60(17)*tc.ts) {
			t.Fatalf("%s: header subtitle overlaps title (titleY=%v subY=%v)", tc.name, l.titleY, l.subY)
		}
		if l.qrY < l.noteY+l.noteH {
			t.Fatalf("%s: QR section overlaps note banner (noteBottom=%v qrY=%v)", tc.name, l.noteY+l.noteH, l.qrY)
		}
		if l.qrSubY <= l.qrTitleY+LineHeight(clampSize60(13.5)*tc.ts) {
			t.Fatalf("%s: QR subtitle overlaps QR title (qrTitleY=%v qrSubY=%v)", tc.name, l.qrTitleY, l.qrSubY)
		}
		if l.frameY <= l.qrSubY+LineHeight(clampSize60(11)*tc.ts) {
			t.Fatalf("%s: QR frame overlaps QR subtitle (qrSubY=%v frameY=%v)", tc.name, l.qrSubY, l.frameY)
		}
		if l.wallY < l.qrY+l.qrH {
			t.Fatalf("%s: donor wall overlaps QR cards (qrBottom=%v wallY=%v)", tc.name, l.qrY+l.qrH, l.wallY)
		}
		if l.wallSubY <= l.wallTitleY+LineHeight(clampSize60(13)*tc.ts) {
			t.Fatalf("%s: donor wall subtitle overlaps title", tc.name)
		}
		if l.chipY <= l.wallSubY+LineHeight(clampSize60(11)*tc.ts) {
			t.Fatalf("%s: donor chip overlaps wall subtitle", tc.name)
		}
		if l.wallH < l.chipY+l.chipH {
			t.Fatalf("%s: donor chip overflows wall height (chipBottom=%v wallH=%v)", tc.name, l.chipY+l.chipH, l.wallH)
		}
		if l.bodyContentH < l.wallY+l.wallH {
			t.Fatalf("%s: bodyContentH=%v < wallBottom=%v", tc.name, l.bodyContentH, l.wallY+l.wallH)
		}
	}

	if large.noteH <= base.noteH || large.frameY <= base.frameY || large.wallH <= base.wallH || large.chipH <= base.chipH {
		t.Fatalf("expected 2.0x layout dimensions to grow beyond 1.0x: base=%+v large=%+v", base, large)
	}
	if !large.needsScroll {
		t.Fatalf("expected 2.0x layout on 640x560 dialog to require scrolling (bodyContentH=%v bodyH=%v)", large.bodyContentH, large.bodyH)
	}
}
