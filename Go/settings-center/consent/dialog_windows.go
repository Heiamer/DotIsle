//go:build windows

package consent

import (
	"math"
	"runtime"
	"strings"
	"sync"
	"unsafe"

	"dotisle/settings/i18n"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/registry"
)

const consentWindowClassName = "DotIsle.SettingsCenter.Consent.COUI17"

func consentText(key, enFallback, zhFallback string) string {
	if v := i18n.T(key); v != key && v != "" {
		return v
	}
	if i18n.IsEnglish() {
		return enFallback
	}
	return zhFallback
}

const consentSummaryZh = "欢迎使用点屿 DotIsle，开始前请了解以下要点：\r\n\r\n" +
	"• 本地优先：您的设置、待办、计时与通知历史均保存在本机，不会将消息正文或待办上传给开发者。\r\n\r\n" +
	"• 按需联网：仅天气查询、歌词与封面检索及检查更新会访问第三方或镜像服务，各项联网功能均可随时关闭。\r\n\r\n" +
	"• 免费开源、按现状提供：点屿仅供日常桌面辅助，重要事项请以权威信息为准，您可随时展开阅读完整法律声明。"

const consentSummaryEn = "Welcome to DotIsle. Before you begin, please review these key points:\r\n\r\n" +
	"• Local-first: Your settings, tasks, timers, and notification history stay on this device and are never uploaded to the developer.\r\n\r\n" +
	"• On-demand network: Only weather, lyrics/artwork lookup, and update checks access third-party or mirror services; each can be turned off anytime.\r\n\r\n" +
	"• Free & open-source, provided as-is: DotIsle is a desktop utility. You may expand the full legal disclaimer below at any time."

// consentPalette holds WCAG-checked COUI 17 surface tokens for light, dark, and
// Windows high-contrast modes, matching Cpp/island-core/src/accessible_palette.h.
type consentPalette struct {
	Dark          bool
	HighContrast  bool
	Bg            uint32
	CardBg        uint32
	Border        uint32
	Fg            uint32
	Muted         uint32
	BadgeBg       uint32
	BadgeBgAlpha  float64
	BadgeFg       uint32
	StatusReady   uint32
	CancelBg      uint32
	CancelHoverBg uint32
	CancelText    uint32
	AcceptBg      uint32
	AcceptHoverBg uint32
	AcceptText    uint32
	FocusOuter    uint32
	FocusInner    uint32
}

func resolveConsentPalette(dark, highContrast bool) consentPalette {
	if highContrast {
		return consentPalette{
			Dark:          dark,
			HighContrast:  true,
			Bg:            0x000000,
			CardBg:        0x000000,
			Border:        0xFFFFFF,
			Fg:            0xFFFFFF,
			Muted:         0xFFFFFF,
			BadgeBg:       0xFFFF00,
			BadgeBgAlpha:  1.0,
			BadgeFg:       0x000000,
			StatusReady:   0xFFFFFF,
			CancelBg:      0x000000,
			CancelHoverBg: 0xFFFF00,
			CancelText:    0xFFFFFF,
			AcceptBg:      0xFFFF00,
			AcceptHoverBg: 0xFFFF00,
			AcceptText:    0x000000,
			FocusOuter:    0x000000,
			FocusInner:    0xFFFF00,
		}
	}
	if !dark {
		return consentPalette{
			Dark:          false,
			HighContrast:  false,
			Bg:            0xF8F9FC,
			CardBg:        0xFFFFFF,
			Border:        0x8A92A3,
			Fg:            0x18191C,
			Muted:         0x4B5563,
			BadgeBg:       0x0062CC,
			BadgeBgAlpha:  0.14,
			BadgeFg:       0x0062CC,
			StatusReady:   0x157F3D,
			CancelBg:      0xEEF1F6,
			CancelHoverBg: 0xE2E7F0,
			CancelText:    0x18191C,
			AcceptBg:      0x0062CC,
			AcceptHoverBg: 0x004FA6,
			AcceptText:    0xFFFFFF,
			FocusOuter:    0xFFFFFF,
			FocusInner:    0x0062CC,
		}
	}
	return consentPalette{
		Dark:          true,
		HighContrast:  false,
		Bg:            0x16181D,
		CardBg:        0x1E2027,
		Border:        0x525866,
		Fg:            0xF4F6FA,
		Muted:         0xB8C0CC,
		BadgeBg:       0x0062CC,
		BadgeBgAlpha:  0.22,
		BadgeFg:       0x4DA3FF,
		StatusReady:   0x4ADE80,
		CancelBg:      0x262934,
		CancelHoverBg: 0x313645,
		CancelText:    0xF4F6FA,
		AcceptBg:      0x0062CC,
		AcceptHoverBg: 0x004FA6,
		AcceptText:    0xFFFFFF,
		FocusOuter:    0x0B1220,
		FocusInner:    0x38BDF8,
	}
}

func isSystemDarkTheme() bool {
	k, err := registry.OpenKey(registry.CURRENT_USER, `Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`, registry.QUERY_VALUE)
	if err != nil {
		return false
	}
	defer k.Close()
	val, _, err := k.GetIntegerValue("AppsUseLightTheme")
	if err != nil {
		return false
	}
	return val == 0
}

type highContrastInfo struct {
	cbSize        uint32
	dwFlags       uint32
	lpszDefaultSz *uint16
}

func isSystemHighContrast() bool {
	var hc highContrastInfo
	hc.cbSize = uint32(unsafe.Sizeof(hc))
	r, _, _ := procSystemParametersInfoW.Call(0x0042 /* SPI_GETHIGHCONTRAST */, uintptr(hc.cbSize), uintptr(unsafe.Pointer(&hc)), 0)
	return r != 0 && (hc.dwFlags&0x00000001) != 0
}

type rectI struct {
	Left, Top, Right, Bottom int32
}

func (r rectI) width() int32  { return r.Right - r.Left }
func (r rectI) height() int32 { return r.Bottom - r.Top }
func (r rectI) contains(x, y int32) bool {
	return x >= r.Left && x < r.Right && y >= r.Top && y < r.Bottom
}

type consentFocusID int

const (
	consentFocusNone consentFocusID = iota
	consentFocusExpand
	consentFocusDecline
	consentFocusAgree
)

type consentDialogLayout struct {
	ClientW     int32
	ClientH     int32
	Badge       rectI
	Title       rectI
	Card        rectI
	Viewport    rectI
	ScrollTrack rectI
	ScrollThumb rectI
	Prompt      rectI
	ExpandBtn   rectI
	DeclineBtn  rectI
	AgreeBtn    rectI
	CardRadius  float64
	BtnRadius   float64
}

func scalePx(dip float64, dpiScale float64) int32 {
	if dpiScale < 1 {
		dpiScale = 1
	}
	return int32(math.Round(dip * dpiScale))
}

func computeConsentLayout(clientW, clientH int32, dpiScale float64, expanded bool) consentDialogLayout {
	if dpiScale < 1 {
		dpiScale = 1
	}
	pad := scalePx(20, dpiScale)
	gap := scalePx(12, dpiScale)
	badgeW := scalePx(64, dpiScale)
	badgeH := scalePx(26, dpiScale)
	headerH := scalePx(30, dpiScale)
	promptH := scalePx(22, dpiScale)
	btnH := scalePx(36, dpiScale)
	expandW := scalePx(148, dpiScale)
	actionW := scalePx(126, dpiScale)

	maxBtnW := (clientW - pad*2 - gap*2) / 3
	if maxBtnW > scalePx(90, dpiScale) {
		if expandW > maxBtnW+scalePx(24, dpiScale) {
			expandW = maxBtnW + scalePx(24, dpiScale)
		}
		if actionW > maxBtnW {
			actionW = maxBtnW
		}
	}

	badge := rectI{
		Left:   pad,
		Top:    pad + (headerH-badgeH)/2,
		Right:  pad + badgeW,
		Bottom: pad + (headerH+badgeH)/2,
	}
	title := rectI{
		Left:   badge.Right + scalePx(10, dpiScale),
		Top:    pad,
		Right:  clientW - pad,
		Bottom: pad + headerH,
	}

	btnTop := clientH - pad - btnH
	promptTop := btnTop - scalePx(10, dpiScale) - promptH
	cardTop := pad + headerH + gap
	cardBottom := promptTop - gap
	if cardBottom < cardTop+scalePx(120, dpiScale) {
		cardBottom = cardTop + scalePx(120, dpiScale)
	}
	card := rectI{
		Left:   pad,
		Top:    cardTop,
		Right:  clientW - pad,
		Bottom: cardBottom,
	}

	cardPad := scalePx(16, dpiScale)
	scrollReserve := int32(0)
	if expanded {
		scrollReserve = scalePx(14, dpiScale)
	}
	viewport := rectI{
		Left:   card.Left + cardPad,
		Top:    card.Top + cardPad,
		Right:  card.Right - cardPad - scrollReserve,
		Bottom: card.Bottom - cardPad,
	}
	trackW := scalePx(5, dpiScale)
	trackPad := scalePx(10, dpiScale)
	scrollTrack := rectI{
		Left:   card.Right - trackPad - trackW,
		Top:    card.Top + trackPad,
		Right:  card.Right - trackPad,
		Bottom: card.Bottom - trackPad,
	}

	prompt := rectI{
		Left:   pad,
		Top:    promptTop,
		Right:  clientW - pad,
		Bottom: promptTop + promptH,
	}
	expandBtn := rectI{
		Left:   pad,
		Top:    btnTop,
		Right:  pad + expandW,
		Bottom: btnTop + btnH,
	}
	agreeBtn := rectI{
		Left:   clientW - pad - actionW,
		Top:    btnTop,
		Right:  clientW - pad,
		Bottom: btnTop + btnH,
	}
	declineBtn := rectI{
		Left:   agreeBtn.Left - gap - actionW,
		Top:    btnTop,
		Right:  agreeBtn.Left - gap,
		Bottom: btnTop + btnH,
	}

	return consentDialogLayout{
		ClientW:     clientW,
		ClientH:     clientH,
		Badge:       badge,
		Title:       title,
		Card:        card,
		Viewport:    viewport,
		ScrollTrack: scrollTrack,
		Prompt:      prompt,
		ExpandBtn:   expandBtn,
		DeclineBtn:  declineBtn,
		AgreeBtn:    agreeBtn,
		CardRadius:  14 * dpiScale,
		BtnRadius:   10 * dpiScale,
	}
}

type consentDialogState struct {
	hwnd        uintptr
	dpiScale    float64
	palette     consentPalette
	expanded    bool
	scrollY     int32
	maxScrollY  int32
	focused     consentFocusID
	hovered     consentFocusID
	pressed     consentFocusID
	focusVis    bool
	done        bool
	accepted    bool
	layout      consentDialogLayout
	badgeText   string
	titleText   string
	summaryText string
	fullText    string
	promptText  string
	expandText  string
	collapseTxt string
	declineText string
	agreeText   string
}

func (s *consentDialogState) activeBody() string {
	if s.expanded {
		return s.fullText
	}
	return s.summaryText
}

func (s *consentDialogState) toggleExpanded() {
	s.expanded = !s.expanded
	s.scrollY = 0
}

func (s *consentDialogState) cycleFocus(reverse bool) {
	order := []consentFocusID{consentFocusExpand, consentFocusDecline, consentFocusAgree}
	idx := 0
	for i, id := range order {
		if id == s.focused {
			idx = i
			break
		}
	}
	if reverse {
		idx = (idx + len(order) - 1) % len(order)
	} else {
		idx = (idx + 1) % len(order)
	}
	s.focused = order[idx]
	s.focusVis = true
}

func (s *consentDialogState) scrollBy(delta int32) {
	next := s.scrollY + delta
	if next < 0 {
		next = 0
	}
	if next > s.maxScrollY {
		next = s.maxScrollY
	}
	s.scrollY = next
}

func (s *consentDialogState) finish(accepted bool) {
	if s.done {
		return
	}
	s.accepted = accepted
	s.done = true
	if s.hwnd != 0 {
		procPostMessageW.Call(s.hwnd, wmNull, 0, 0)
	}
}

// Pure-Go anti-aliased SDF rounded-rectangle rasterizer on 32-bit BGRA DIB buffers.
func blendPixel(buf []byte, stride, w, h, x, y int, rgb uint32, alpha float64) {
	if x < 0 || y < 0 || x >= w || y >= h || alpha <= 0 {
		return
	}
	if alpha > 1 {
		alpha = 1
	}
	off := y*stride + x*4
	if off+3 >= len(buf) {
		return
	}
	sr := float64((rgb >> 16) & 0xFF)
	sg := float64((rgb >> 8) & 0xFF)
	sb := float64(rgb & 0xFF)
	if alpha >= 0.999 {
		buf[off+0] = byte(sb)
		buf[off+1] = byte(sg)
		buf[off+2] = byte(sr)
		buf[off+3] = 255
		return
	}
	inv := 1 - alpha
	buf[off+0] = byte(math.Round(sb*alpha + float64(buf[off+0])*inv))
	buf[off+1] = byte(math.Round(sg*alpha + float64(buf[off+1])*inv))
	buf[off+2] = byte(math.Round(sr*alpha + float64(buf[off+2])*inv))
	buf[off+3] = 255
}

func roundedRectSDF(px, py, cx, cy, hx, hy, r float64) float64 {
	qx := math.Abs(px-cx) - (hx - r)
	qy := math.Abs(py-cy) - (hy - r)
	ox := math.Max(qx, 0)
	oy := math.Max(qy, 0)
	return math.Hypot(ox, oy) + math.Min(math.Max(qx, qy), 0) - r
}

func fillRoundedRect(buf []byte, w, h int, r rectI, radius float64, rgb uint32, alpha float64) {
	if r.Right <= r.Left || r.Bottom <= r.Top || alpha <= 0 {
		return
	}
	stride := w * 4
	cx := float64(r.Left+r.Right) * 0.5
	cy := float64(r.Top+r.Bottom) * 0.5
	hx := float64(r.Right-r.Left) * 0.5
	hy := float64(r.Bottom-r.Top) * 0.5
	rad := math.Min(radius, math.Min(hx, hy))
	x0 := max(0, int(r.Left)-1)
	x1 := min(w-1, int(r.Right)+1)
	y0 := max(0, int(r.Top)-1)
	y1 := min(h-1, int(r.Bottom)+1)
	for y := y0; y <= y1; y++ {
		py := float64(y) + 0.5
		for x := x0; x <= x1; x++ {
			px := float64(x) + 0.5
			d := roundedRectSDF(px, py, cx, cy, hx, hy, rad)
			if d < 0.5 {
				cov := math.Min(1, math.Max(0, 0.5-d))
				blendPixel(buf, stride, w, h, x, y, rgb, alpha*cov)
			}
		}
	}
}

func strokeRoundedRect(buf []byte, w, h int, r rectI, radius, thickness float64, rgb uint32, alpha float64) {
	if r.Right <= r.Left || r.Bottom <= r.Top || thickness <= 0 || alpha <= 0 {
		return
	}
	stride := w * 4
	cx := float64(r.Left+r.Right) * 0.5
	cy := float64(r.Top+r.Bottom) * 0.5
	hx := float64(r.Right-r.Left) * 0.5
	hy := float64(r.Bottom-r.Top) * 0.5
	rad := math.Min(radius, math.Min(hx, hy))
	halfT := thickness * 0.5
	pad := int(math.Ceil(halfT)) + 2
	x0 := max(0, int(r.Left)-pad)
	x1 := min(w-1, int(r.Right)+pad)
	y0 := max(0, int(r.Top)-pad)
	y1 := min(h-1, int(r.Bottom)+pad)
	for y := y0; y <= y1; y++ {
		py := float64(y) + 0.5
		for x := x0; x <= x1; x++ {
			px := float64(x) + 0.5
			d := math.Abs(roundedRectSDF(px, py, cx, cy, hx, hy, rad)) - halfT
			if d < 0.5 {
				cov := math.Min(1, math.Max(0, 0.5-d))
				blendPixel(buf, stride, w, h, x, y, rgb, alpha*cov)
			}
		}
	}
}

func drawFocusRing(buf []byte, w, h int, r rectI, radius, dpiScale float64, pal consentPalette) {
	out := scalePx(2, dpiScale)
	outer := rectI{r.Left - out, r.Top - out, r.Right + out, r.Bottom + out}
	strokeRoundedRect(buf, w, h, outer, radius+float64(out), 2*dpiScale, pal.FocusOuter, 0.96)
	strokeRoundedRect(buf, w, h, outer, radius+float64(out), 1.5*dpiScale, pal.FocusInner, 1.0)
}

func colorRef(rgb uint32) uintptr {
	r := (rgb >> 16) & 0xFF
	g := (rgb >> 8) & 0xFF
	b := rgb & 0xFF
	return uintptr(r | (g << 8) | (b << 16))
}

const (
	wmNull            = 0x0000
	wmDestroy         = 0x0002
	wmSize            = 0x0005
	wmPaint           = 0x000F
	wmClose           = 0x0010
	wmEraseBkgnd      = 0x0014
	wmSysColorChange  = 0x0015
	wmSettingChange   = 0x001A
	wmKeyDown         = 0x0100
	wmMouseMove       = 0x0200
	wmLButtonDown     = 0x0201
	wmLButtonUp       = 0x0202
	wmMouseWheel      = 0x020A
	wmDpiChanged      = 0x02E0
	vkTab             = 0x09
	vkReturn          = 0x0D
	vkShift           = 0x10
	vkEscape          = 0x1B
	vkSpace           = 0x20
	vkPrior           = 0x21
	vkNext            = 0x22
	vkEnd             = 0x23
	vkHome            = 0x24
	vkUp              = 0x26
	vkDown            = 0x28
	dtWordBreak       = 0x00000010
	dtSingleLine      = 0x00000020
	dtCenter          = 0x00000001
	dtVCenter         = 0x00000004
	dtCalcRect        = 0x00000400
	dtNoPrefix        = 0x00000800
	dtEndEllipsis     = 0x00008000
	wsOverlapped      = 0x00000000
	wsCaption         = 0x00C00000
	wsSysMenu         = 0x00080000
	wsClipChildren    = 0x02000000
	wsExDlgModalFrame = 0x00000001
	swShowNormal      = 1
	srccopy           = 0x00CC0020
)

var (
	user32Consent             = windows.NewLazySystemDLL("user32.dll")
	gdi32Consent              = windows.NewLazySystemDLL("gdi32.dll")
	dwmapiConsent             = windows.NewLazySystemDLL("dwmapi.dll")
	procRegisterClassExW      = user32Consent.NewProc("RegisterClassExW")
	procCreateWindowExW       = user32Consent.NewProc("CreateWindowExW")
	procDestroyWindow         = user32Consent.NewProc("DestroyWindow")
	procDefWindowProcW        = user32Consent.NewProc("DefWindowProcW")
	procShowWindow            = user32Consent.NewProc("ShowWindow")
	procUpdateWindow          = user32Consent.NewProc("UpdateWindow")
	procSetForegroundWindow   = user32Consent.NewProc("SetForegroundWindow")
	procSetFocus              = user32Consent.NewProc("SetFocus")
	procGetMessageW           = user32Consent.NewProc("GetMessageW")
	procTranslateMessage      = user32Consent.NewProc("TranslateMessage")
	procDispatchMessageW      = user32Consent.NewProc("DispatchMessageW")
	procPostMessageW          = user32Consent.NewProc("PostMessageW")
	procPostQuitMessage       = user32Consent.NewProc("PostQuitMessage")
	procBeginPaint            = user32Consent.NewProc("BeginPaint")
	procEndPaint              = user32Consent.NewProc("EndPaint")
	procInvalidateRect        = user32Consent.NewProc("InvalidateRect")
	procGetClientRect         = user32Consent.NewProc("GetClientRect")
	procSetWindowPos          = user32Consent.NewProc("SetWindowPos")
	procAdjustWindowRectExDpi = user32Consent.NewProc("AdjustWindowRectExForDpi")
	procAdjustWindowRectEx    = user32Consent.NewProc("AdjustWindowRectEx")
	procGetDpiForWindow       = user32Consent.NewProc("GetDpiForWindow")
	procGetSystemMetrics      = user32Consent.NewProc("GetSystemMetrics")
	procSystemParametersInfoW = user32Consent.NewProc("SystemParametersInfoW")
	procDrawTextW             = user32Consent.NewProc("DrawTextW")
	procLoadCursorW           = user32Consent.NewProc("LoadCursorW")
	procGetKeyState           = user32Consent.NewProc("GetKeyState")
	procIsWindow              = user32Consent.NewProc("IsWindow")
	procSetCapture            = user32Consent.NewProc("SetCapture")
	procReleaseCapture        = user32Consent.NewProc("ReleaseCapture")
	procGetCapture            = user32Consent.NewProc("GetCapture")
	procDwmSetWindowAttribute = dwmapiConsent.NewProc("DwmSetWindowAttribute")
	procCreateCompatibleDC    = gdi32Consent.NewProc("CreateCompatibleDC")
	procDeleteDC              = gdi32Consent.NewProc("DeleteDC")
	procCreateDIBSection      = gdi32Consent.NewProc("CreateDIBSection")
	procSelectObject          = gdi32Consent.NewProc("SelectObject")
	procDeleteObject          = gdi32Consent.NewProc("DeleteObject")
	procBitBlt                = gdi32Consent.NewProc("BitBlt")
	procSetBkMode             = gdi32Consent.NewProc("SetBkMode")
	procSetTextColor          = gdi32Consent.NewProc("SetTextColor")
	procCreateFontIndirectW   = gdi32Consent.NewProc("CreateFontIndirectW")
	procIntersectClipRect     = gdi32Consent.NewProc("IntersectClipRect")
	procSaveDC                = gdi32Consent.NewProc("SaveDC")
	procRestoreDC             = gdi32Consent.NewProc("RestoreDC")
)

type wndClassExW struct {
	cbSize        uint32
	style         uint32
	lpfnWndProc   uintptr
	cbClsExtra    int32
	cbWndExtra    int32
	hInstance     uintptr
	hIcon         uintptr
	hCursor       uintptr
	hbrBackground uintptr
	lpszMenuName  *uint16
	lpszClassName *uint16
	hIconSm       uintptr
}

type winMsg struct {
	hwnd    uintptr
	message uint32
	wParam  uintptr
	lParam  uintptr
	time    uint32
	ptX     int32
	ptY     int32
}

type paintStruct struct {
	hdc         uintptr
	fErase      int32
	rcPaint     rectI
	fRestore    int32
	fIncUpdate  int32
	rgbReserved [32]byte
}

type bitmapInfoHeader struct {
	biSize          uint32
	biWidth         int32
	biHeight        int32
	biPlanes        uint16
	biBitCount      uint16
	biCompression   uint32
	biSizeImage     uint32
	biXPelsPerMeter int32
	biYPelsPerMeter int32
	biClrUsed       uint32
	biClrImportant  uint32
}

type logFontW struct {
	lfHeight         int32
	lfWidth          int32
	lfEscapement     int32
	lfOrientation    int32
	lfWeight         int32
	lfItalic         byte
	lfUnderline      byte
	lfStrikeOut      byte
	lfCharSet        byte
	lfOutPrecision   byte
	lfClipPrecision  byte
	lfQuality        byte
	lfPitchAndFamily byte
	lfFaceName       [32]uint16
}

func createConsentFont(heightPx int32, weight int32, family string) uintptr {
	var lf logFontW
	lf.lfHeight = -heightPx
	lf.lfWeight = weight
	lf.lfCharSet = 1 // DEFAULT_CHARSET
	lf.lfQuality = 5 // CLEARTYPE_QUALITY
	u16, _ := windows.UTF16FromString(family)
	for i := 0; i < len(u16) && i < len(lf.lfFaceName)-1; i++ {
		lf.lfFaceName[i] = u16[i]
	}
	h, _, _ := procCreateFontIndirectW.Call(uintptr(unsafe.Pointer(&lf)))
	return h
}

func drawWinText(hdc uintptr, text string, r rectI, flags uintptr) int32 {
	if text == "" {
		return 0
	}
	u16, err := windows.UTF16FromString(text)
	if err != nil || len(u16) == 0 {
		return 0
	}
	rc := r
	h, _, _ := procDrawTextW.Call(hdc, uintptr(unsafe.Pointer(&u16[0])), uintptr(len(u16)-1), uintptr(unsafe.Pointer(&rc)), flags)
	runtime.KeepAlive(u16)
	return int32(h)
}

func measureWinTextHeight(hdc uintptr, text string, width int32) int32 {
	if text == "" || width <= 0 {
		return 0
	}
	u16, err := windows.UTF16FromString(text)
	if err != nil || len(u16) == 0 {
		return 0
	}
	rc := rectI{0, 0, width, 0}
	procDrawTextW.Call(hdc, uintptr(unsafe.Pointer(&u16[0])), uintptr(len(u16)-1), uintptr(unsafe.Pointer(&rc)), dtCalcRect|dtWordBreak|dtNoPrefix)
	runtime.KeepAlive(u16)
	return rc.Bottom - rc.Top
}

func applyConsentWindowTheme(hwnd uintptr, pal consentPalette) {
	if hwnd == 0 || procDwmSetWindowAttribute.Find() != nil {
		return
	}
	corner := int32(2) // DWMWCP_ROUND
	procDwmSetWindowAttribute.Call(hwnd, 33, uintptr(unsafe.Pointer(&corner)), 4)
	dark := int32(0)
	if pal.Dark && !pal.HighContrast {
		dark = 1
	}
	procDwmSetWindowAttribute.Call(hwnd, 20, uintptr(unsafe.Pointer(&dark)), 4)
}

func paintConsentWindow(s *consentDialogState, hdc uintptr) {
	var rc rectI
	procGetClientRect.Call(s.hwnd, uintptr(unsafe.Pointer(&rc)))
	w := int(rc.width())
	h := int(rc.height())
	if w <= 0 || h <= 0 {
		return
	}

	s.layout = computeConsentLayout(rc.width(), rc.height(), s.dpiScale, s.expanded)
	lay := &s.layout
	pal := s.palette

	memDC, _, _ := procCreateCompatibleDC.Call(hdc)
	if memDC == 0 {
		return
	}
	defer procDeleteDC.Call(memDC)

	var bmi bitmapInfoHeader
	bmi.biSize = uint32(unsafe.Sizeof(bmi))
	bmi.biWidth = int32(w)
	bmi.biHeight = -int32(h) // top-down DIB
	bmi.biPlanes = 1
	bmi.biBitCount = 32
	bmi.biCompression = 0 // BI_RGB

	var bits unsafe.Pointer
	dib, _, _ := procCreateDIBSection.Call(memDC, uintptr(unsafe.Pointer(&bmi)), 0, uintptr(unsafe.Pointer(&bits)), 0, 0)
	if dib == 0 || bits == nil {
		return
	}
	defer procDeleteObject.Call(dib)
	oldBmp, _, _ := procSelectObject.Call(memDC, dib)
	defer procSelectObject.Call(memDC, oldBmp)

	buf := unsafe.Slice((*byte)(bits), w*h*4)
	bgR, bgG, bgB := byte((pal.Bg>>16)&0xFF), byte((pal.Bg>>8)&0xFF), byte(pal.Bg&0xFF)
	for i := 0; i < len(buf); i += 4 {
		buf[i+0] = bgB
		buf[i+1] = bgG
		buf[i+2] = bgR
		buf[i+3] = 255
	}

	family := i18n.FontFamily()
	fBadge := createConsentFont(scalePx(12, s.dpiScale), 600, family)
	fTitle := createConsentFont(scalePx(16, s.dpiScale), 600, family)
	fBody := createConsentFont(scalePx(13, s.dpiScale), 400, family)
	fPrompt := createConsentFont(scalePx(12, s.dpiScale), 400, family)
	fBtn := createConsentFont(scalePx(13, s.dpiScale), 600, family)
	defer func() {
		for _, f := range []uintptr{fBadge, fTitle, fBody, fPrompt, fBtn} {
			if f != 0 {
				procDeleteObject.Call(f)
			}
		}
	}()

	// Measure body height to compute scrollbar state
	oldFont, _, _ := procSelectObject.Call(memDC, fBody)
	bodyH := measureWinTextHeight(memDC, s.activeBody(), lay.Viewport.width())
	procSelectObject.Call(memDC, oldFont)
	vpH := lay.Viewport.height()
	if bodyH > vpH {
		s.maxScrollY = bodyH - vpH + scalePx(8, s.dpiScale)
	} else {
		s.maxScrollY = 0
	}
	if s.scrollY > s.maxScrollY {
		s.scrollY = s.maxScrollY
	}
	if s.scrollY < 0 {
		s.scrollY = 0
	}

	// Draw badge pill
	fillRoundedRect(buf, w, h, lay.Badge, 8*s.dpiScale, pal.BadgeBg, pal.BadgeBgAlpha)

	// Draw document card
	fillRoundedRect(buf, w, h, lay.Card, lay.CardRadius, pal.CardBg, 1.0)
	borderAlpha := 0.45
	borderThick := 1.0 * s.dpiScale
	if pal.HighContrast {
		borderAlpha = 1.0
		borderThick = 1.5 * s.dpiScale
	}
	strokeRoundedRect(buf, w, h, lay.Card, lay.CardRadius, borderThick, pal.Border, borderAlpha)

	// Draw scrollbar when content overflows
	if s.maxScrollY > 0 && lay.ScrollTrack.height() > 0 {
		fillRoundedRect(buf, w, h, lay.ScrollTrack, 2.5*s.dpiScale, pal.Border, 0.24)
		trackH := float64(lay.ScrollTrack.height())
		totalH := float64(vpH + s.maxScrollY)
		thumbH := math.Max(float64(scalePx(28, s.dpiScale)), trackH*(float64(vpH)/totalH))
		if thumbH > trackH {
			thumbH = trackH
		}
		ratio := float64(s.scrollY) / float64(s.maxScrollY)
		thumbTop := lay.ScrollTrack.Top + int32(math.Round((trackH-thumbH)*ratio))
		lay.ScrollThumb = rectI{lay.ScrollTrack.Left, thumbTop, lay.ScrollTrack.Right, thumbTop + int32(math.Round(thumbH))}
		fillRoundedRect(buf, w, h, lay.ScrollThumb, 2.5*s.dpiScale, pal.Muted, 0.72)
	}

	// Draw buttons
	drawButtonBg := func(r rectI, id consentFocusID, primary bool) {
		active := s.hovered == id || s.pressed == id
		if primary {
			bg := pal.AcceptBg
			if active {
				bg = pal.AcceptHoverBg
			}
			fillRoundedRect(buf, w, h, r, lay.BtnRadius, bg, 1.0)
			if pal.HighContrast {
				strokeRoundedRect(buf, w, h, r, lay.BtnRadius, 1.5*s.dpiScale, pal.Border, 1.0)
			}
		} else {
			bg := pal.CancelBg
			if active {
				bg = pal.CancelHoverBg
			}
			fillRoundedRect(buf, w, h, r, lay.BtnRadius, bg, 1.0)
			strokeRoundedRect(buf, w, h, r, lay.BtnRadius, borderThick, pal.Border, 0.55)
		}
	}
	drawButtonBg(lay.ExpandBtn, consentFocusExpand, false)
	drawButtonBg(lay.DeclineBtn, consentFocusDecline, false)
	drawButtonBg(lay.AgreeBtn, consentFocusAgree, true)

	// Draw WCAG 2.2 focus ring
	if s.focusVis {
		switch s.focused {
		case consentFocusExpand:
			drawFocusRing(buf, w, h, lay.ExpandBtn, lay.BtnRadius, s.dpiScale, pal)
		case consentFocusDecline:
			drawFocusRing(buf, w, h, lay.DeclineBtn, lay.BtnRadius, s.dpiScale, pal)
		case consentFocusAgree:
			drawFocusRing(buf, w, h, lay.AgreeBtn, lay.BtnRadius, s.dpiScale, pal)
		}
	}

	// Render ClearType text on top of the DIB
	procSetBkMode.Call(memDC, 1) // TRANSPARENT

	procSelectObject.Call(memDC, fBadge)
	procSetTextColor.Call(memDC, colorRef(pal.BadgeFg))
	drawWinText(memDC, s.badgeText, lay.Badge, dtSingleLine|dtCenter|dtVCenter|dtNoPrefix)

	procSelectObject.Call(memDC, fTitle)
	procSetTextColor.Call(memDC, colorRef(pal.Fg))
	drawWinText(memDC, s.titleText, lay.Title, dtSingleLine|dtVCenter|dtEndEllipsis|dtNoPrefix)

	saved, _, _ := procSaveDC.Call(memDC)
	procIntersectClipRect.Call(memDC, uintptr(lay.Viewport.Left), uintptr(lay.Viewport.Top), uintptr(lay.Viewport.Right), uintptr(lay.Viewport.Bottom))
	procSelectObject.Call(memDC, fBody)
	procSetTextColor.Call(memDC, colorRef(pal.Fg))
	bodyRect := rectI{
		Left:   lay.Viewport.Left,
		Top:    lay.Viewport.Top - s.scrollY,
		Right:  lay.Viewport.Right,
		Bottom: lay.Viewport.Top - s.scrollY + bodyH + scalePx(24, s.dpiScale),
	}
	drawWinText(memDC, s.activeBody(), bodyRect, dtWordBreak|dtNoPrefix)
	procRestoreDC.Call(memDC, saved)

	procSelectObject.Call(memDC, fPrompt)
	procSetTextColor.Call(memDC, colorRef(pal.StatusReady))
	drawWinText(memDC, s.promptText, lay.Prompt, dtSingleLine|dtVCenter|dtEndEllipsis|dtNoPrefix)

	procSelectObject.Call(memDC, fBtn)
	expandLabel := s.expandText
	if s.expanded {
		expandLabel = s.collapseTxt
	}
	procSetTextColor.Call(memDC, colorRef(pal.CancelText))
	drawWinText(memDC, expandLabel, lay.ExpandBtn, dtSingleLine|dtCenter|dtVCenter|dtNoPrefix)
	drawWinText(memDC, s.declineText, lay.DeclineBtn, dtSingleLine|dtCenter|dtVCenter|dtNoPrefix)
	procSetTextColor.Call(memDC, colorRef(pal.AcceptText))
	drawWinText(memDC, s.agreeText, lay.AgreeBtn, dtSingleLine|dtCenter|dtVCenter|dtNoPrefix)

	procBitBlt.Call(hdc, 0, 0, uintptr(w), uintptr(h), memDC, 0, 0, srccopy)
}

var (
	consentWndMu    sync.Mutex
	consentWndMap   = map[uintptr]*consentDialogState{}
	consentClassReg sync.Once
	consentWndProc  uintptr
)

func consentWindowProc(hwnd, msg, wp, lp uintptr) uintptr {
	consentWndMu.Lock()
	s := consentWndMap[hwnd]
	consentWndMu.Unlock()
	if s == nil {
		r, _, _ := procDefWindowProcW.Call(hwnd, msg, wp, lp)
		return r
	}

	switch msg {
	case wmEraseBkgnd:
		return 1
	case wmPaint:
		var ps paintStruct
		hdc, _, _ := procBeginPaint.Call(hwnd, uintptr(unsafe.Pointer(&ps)))
		if hdc != 0 {
			paintConsentWindow(s, hdc)
			procEndPaint.Call(hwnd, uintptr(unsafe.Pointer(&ps)))
		}
		return 0
	case wmSize:
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmDpiChanged:
		newDpi := uint32((wp >> 16) & 0xFFFF)
		if newDpi >= 96 {
			s.dpiScale = float64(newDpi) / 96.0
			style := uint32(wsOverlapped | wsCaption | wsSysMenu | wsClipChildren)
			exStyle := uint32(wsExDlgModalFrame)
			scaledRc := rectI{0, 0, scalePx(600, s.dpiScale), scalePx(436, s.dpiScale)}
			if procAdjustWindowRectExDpi.Find() == nil {
				procAdjustWindowRectExDpi.Call(uintptr(unsafe.Pointer(&scaledRc)), uintptr(style), 0, uintptr(exStyle), uintptr(newDpi))
			} else {
				procAdjustWindowRectEx.Call(uintptr(unsafe.Pointer(&scaledRc)), uintptr(style), 0, uintptr(exStyle))
			}
			procSetWindowPos.Call(hwnd, 0, 0, 0, uintptr(scaledRc.width()), uintptr(scaledRc.height()), 0x0016 /* SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE */)
		}
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmSettingChange, wmSysColorChange:
		s.palette = resolveConsentPalette(isSystemDarkTheme(), isSystemHighContrast())
		applyConsentWindowTheme(hwnd, s.palette)
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmMouseWheel:
		delta := int16((wp >> 16) & 0xFFFF)
		step := scalePx(48, s.dpiScale)
		s.scrollBy(-int32(delta) * step / 120)
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmMouseMove:
		x := int32(int16(lp & 0xFFFF))
		y := int32(int16((lp >> 16) & 0xFFFF))
		hit := consentFocusNone
		if s.layout.AgreeBtn.contains(x, y) {
			hit = consentFocusAgree
		} else if s.layout.DeclineBtn.contains(x, y) {
			hit = consentFocusDecline
		} else if s.layout.ExpandBtn.contains(x, y) {
			hit = consentFocusExpand
		}
		if hit != s.hovered {
			s.hovered = hit
			procInvalidateRect.Call(hwnd, 0, 0)
		}
		return 0
	case wmLButtonDown:
		procSetFocus.Call(hwnd)
		x := int32(int16(lp & 0xFFFF))
		y := int32(int16((lp >> 16) & 0xFFFF))
		hit := consentFocusNone
		if s.layout.AgreeBtn.contains(x, y) {
			hit = consentFocusAgree
		} else if s.layout.DeclineBtn.contains(x, y) {
			hit = consentFocusDecline
		} else if s.layout.ExpandBtn.contains(x, y) {
			hit = consentFocusExpand
		}
		s.pressed = hit
		if hit != consentFocusNone {
			s.focused = hit
			s.focusVis = false
			procSetCapture.Call(hwnd)
		}
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmLButtonUp:
		capWnd, _, _ := procGetCapture.Call()
		if capWnd == hwnd {
			procReleaseCapture.Call()
		}
		x := int32(int16(lp & 0xFFFF))
		y := int32(int16((lp >> 16) & 0xFFFF))
		hit := consentFocusNone
		if s.layout.AgreeBtn.contains(x, y) {
			hit = consentFocusAgree
		} else if s.layout.DeclineBtn.contains(x, y) {
			hit = consentFocusDecline
		} else if s.layout.ExpandBtn.contains(x, y) {
			hit = consentFocusExpand
		}
		pressed := s.pressed
		s.pressed = consentFocusNone
		if pressed != consentFocusNone && pressed == hit {
			switch hit {
			case consentFocusExpand:
				s.toggleExpanded()
			case consentFocusDecline:
				s.finish(false)
			case consentFocusAgree:
				s.finish(true)
			}
		}
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmKeyDown:
		pageStep := max(scalePx(80, s.dpiScale), s.layout.Viewport.height()*85/100)
		switch wp {
		case vkEscape:
			s.finish(false)
			return 0
		case vkTab:
			shift, _, _ := procGetKeyState.Call(vkShift)
			s.cycleFocus((shift & 0x8000) != 0)
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		case vkReturn, vkSpace:
			switch s.focused {
			case consentFocusExpand:
				s.toggleExpanded()
				procInvalidateRect.Call(hwnd, 0, 0)
			case consentFocusDecline:
				s.finish(false)
			case consentFocusAgree:
				s.finish(true)
			}
			return 0
		case vkDown:
			s.scrollBy(scalePx(36, s.dpiScale))
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		case vkUp:
			s.scrollBy(-scalePx(36, s.dpiScale))
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		case vkNext:
			s.scrollBy(pageStep)
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		case vkPrior:
			s.scrollBy(-pageStep)
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		case vkHome:
			s.scrollBy(-s.maxScrollY)
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		case vkEnd:
			s.scrollBy(s.maxScrollY)
			procInvalidateRect.Call(hwnd, 0, 0)
			return 0
		}
	case wmClose:
		s.finish(false)
		return 0
	case wmDestroy:
		consentWndMu.Lock()
		delete(consentWndMap, hwnd)
		consentWndMu.Unlock()
		return 0
	}
	r, _, _ := procDefWindowProcW.Call(hwnd, msg, wp, lp)
	return r
}

func registerConsentWindowClass() {
	consentClassReg.Do(func() {
		consentWndProc = windows.NewCallback(consentWindowProc)
		clsName, _ := windows.UTF16PtrFromString(consentWindowClassName)
		cursor, _, _ := procLoadCursorW.Call(0, 32512 /* IDC_ARROW */)
		wc := wndClassExW{
			cbSize:        uint32(unsafe.Sizeof(wndClassExW{})),
			style:         0x0003, // CS_HREDRAW | CS_VREDRAW
			lpfnWndProc:   consentWndProc,
			hCursor:       cursor,
			lpszClassName: clsName,
		}
		procRegisterClassExW.Call(uintptr(unsafe.Pointer(&wc)))
		runtime.KeepAlive(clsName)
	})
}

// documentDialog shows a themed COUI 17 modal consent window with a concise
// summary view, expandable scrollable full terms, keyboard navigation, and
// decline-on-close semantics. Closing it by Escape or titlebar close never
// records acceptance.
func documentDialog() bool {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()

	registerConsentWindowClass()

	badgeText := "点屿"
	if i18n.IsEnglish() {
		badgeText = "DotIsle"
	}
	state := &consentDialogState{
		dpiScale:    1.0,
		palette:     resolveConsentPalette(isSystemDarkTheme(), isSystemHighContrast()),
		focused:     consentFocusAgree,
		focusVis:    true,
		badgeText:   badgeText,
		titleText:   consentText("consent.title", "DotIsle · Terms of Use & Disclaimer", "点屿 · 使用声明与免责条款"),
		summaryText: consentText("consent.summary_body", consentSummaryEn, consentSummaryZh),
		fullText:    strings.ReplaceAll(strings.ReplaceAll(activeText(), "\r\n", "\n"), "\n", "\r\n"),
		promptText:  consentText("consent.inline_prompt", `Click "Agree & Continue" to start right away, or expand the full terms.`, "点击「同意并继续」即可立即使用，或展开阅读完整条款。"),
		expandText:  consentText("consent.expand_terms", "Show Full Terms ▾", "展开完整条款 ▾"),
		collapseTxt: consentText("consent.collapse_terms", "Hide Full Terms ▴", "收起完整条款 ▴"),
		declineText: consentText("consent.decline", "Decline & Exit", "不同意并退出"),
		agreeText:   consentText("consent.agree", "Agree & Continue", "同意并继续"),
	}

	style := uint32(wsOverlapped | wsCaption | wsSysMenu | wsClipChildren)
	exStyle := uint32(wsExDlgModalFrame)
	clientW := int32(600)
	clientH := int32(436)
	rc := rectI{0, 0, clientW, clientH}
	if procAdjustWindowRectExDpi.Find() == nil {
		procAdjustWindowRectExDpi.Call(uintptr(unsafe.Pointer(&rc)), uintptr(style), 0, uintptr(exStyle), 96)
	} else {
		procAdjustWindowRectEx.Call(uintptr(unsafe.Pointer(&rc)), uintptr(style), 0, uintptr(exStyle))
	}
	winW := rc.width()
	winH := rc.height()
	screenW, _, _ := procGetSystemMetrics.Call(0)
	screenH, _, _ := procGetSystemMetrics.Call(1)
	x := (int32(screenW) - winW) / 2
	y := (int32(screenH) - winH) / 2
	if x < 16 {
		x = 16
	}
	if y < 16 {
		y = 16
	}

	clsName, _ := windows.UTF16PtrFromString(consentWindowClassName)
	titlePtr, _ := windows.UTF16PtrFromString(state.titleText)
	hwnd, _, _ := procCreateWindowExW.Call(
		uintptr(exStyle),
		uintptr(unsafe.Pointer(clsName)),
		uintptr(unsafe.Pointer(titlePtr)),
		uintptr(style),
		uintptr(x), uintptr(y), uintptr(winW), uintptr(winH),
		0, 0, 0, 0,
	)
	runtime.KeepAlive(clsName)
	runtime.KeepAlive(titlePtr)
	if hwnd == 0 {
		return false
	}

	state.hwnd = hwnd
	if procGetDpiForWindow.Find() == nil {
		if dpi, _, _ := procGetDpiForWindow.Call(hwnd); dpi >= 96 && dpi <= 768 {
			state.dpiScale = float64(dpi) / 96.0
			if state.dpiScale > 1.01 {
				scaledRc := rectI{0, 0, scalePx(float64(clientW), state.dpiScale), scalePx(float64(clientH), state.dpiScale)}
				if procAdjustWindowRectExDpi.Find() == nil {
					procAdjustWindowRectExDpi.Call(uintptr(unsafe.Pointer(&scaledRc)), uintptr(style), 0, uintptr(exStyle), dpi)
				}
				sw := scaledRc.width()
				sh := scaledRc.height()
				sx := (int32(screenW) - sw) / 2
				sy := (int32(screenH) - sh) / 2
				procSetWindowPos.Call(hwnd, 0, uintptr(sx), uintptr(sy), uintptr(sw), uintptr(sh), 0x0014)
			}
		}
	}

	consentWndMu.Lock()
	consentWndMap[hwnd] = state
	consentWndMu.Unlock()

	applyConsentWindowTheme(hwnd, state.palette)
	procShowWindow.Call(hwnd, swShowNormal)
	procUpdateWindow.Call(hwnd)
	procSetForegroundWindow.Call(hwnd)
	procSetFocus.Call(hwnd)

	var m winMsg
	receivedQuit := false
	var quitCode uintptr
	for !state.done {
		alive, _, _ := procIsWindow.Call(hwnd)
		if alive == 0 {
			state.finish(false)
			break
		}
		r, _, _ := procGetMessageW.Call(uintptr(unsafe.Pointer(&m)), 0, 0, 0)
		if int32(r) == 0 {
			receivedQuit = true
			quitCode = m.wParam
			state.finish(false)
			break
		}
		if int32(r) < 0 {
			state.finish(false)
			break
		}
		procTranslateMessage.Call(uintptr(unsafe.Pointer(&m)))
		procDispatchMessageW.Call(uintptr(unsafe.Pointer(&m)))
	}

	alive, _, _ := procIsWindow.Call(hwnd)
	if alive != 0 {
		procDestroyWindow.Call(hwnd)
	}
	consentWndMu.Lock()
	delete(consentWndMap, hwnd)
	consentWndMu.Unlock()

	if receivedQuit {
		procPostQuitMessage.Call(quitCode)
	}
	return state.accepted
}
