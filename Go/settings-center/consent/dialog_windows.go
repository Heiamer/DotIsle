//go:build windows

package consent

import (
	"math"
	"runtime"
	"strings"
	"sync"
	"unsafe"

	"dotisle/settings/windialog"
	"golang.org/x/sys/windows"
)

var (
	consentUser32              = windows.NewLazySystemDLL("user32.dll")
	consentGdi32               = windows.NewLazySystemDLL("gdi32.dll")
	consentDwmapi              = windows.NewLazySystemDLL("dwmapi.dll")
	procRegisterClassExW       = consentUser32.NewProc("RegisterClassExW")
	procCreateWindowExW        = consentUser32.NewProc("CreateWindowExW")
	procDefWindowProcW         = consentUser32.NewProc("DefWindowProcW")
	procDestroyWindow          = consentUser32.NewProc("DestroyWindow")
	procShowWindow             = consentUser32.NewProc("ShowWindow")
	procUpdateWindow           = consentUser32.NewProc("UpdateWindow")
	procSetForegroundWindow    = consentUser32.NewProc("SetForegroundWindow")
	procInvalidateRect         = consentUser32.NewProc("InvalidateRect")
	procGetMessageW            = consentUser32.NewProc("GetMessageW")
	procTranslateMessage       = consentUser32.NewProc("TranslateMessage")
	procDispatchMessageW       = consentUser32.NewProc("DispatchMessageW")
	procPostQuitMessage        = consentUser32.NewProc("PostQuitMessage")
	procBeginPaint             = consentUser32.NewProc("BeginPaint")
	procEndPaint               = consentUser32.NewProc("EndPaint")
	procFillRect               = consentUser32.NewProc("FillRect")
	procDrawTextW              = consentUser32.NewProc("DrawTextW")
	procLoadCursorW            = consentUser32.NewProc("LoadCursorW")
	procGetSystemMetrics       = consentUser32.NewProc("GetSystemMetrics")
	procGetDpiForWindow        = consentUser32.NewProc("GetDpiForWindow")
	procScreenToClient         = consentUser32.NewProc("ScreenToClient")
	procSetCapture             = consentUser32.NewProc("SetCapture")
	procReleaseCapture         = consentUser32.NewProc("ReleaseCapture")
	procCreateCompatibleDC     = consentGdi32.NewProc("CreateCompatibleDC")
	procCreateCompatibleBitmap = consentGdi32.NewProc("CreateCompatibleBitmap")
	procSelectObject           = consentGdi32.NewProc("SelectObject")
	procDeleteObject           = consentGdi32.NewProc("DeleteObject")
	procDeleteDC               = consentGdi32.NewProc("DeleteDC")
	procBitBlt                 = consentGdi32.NewProc("BitBlt")
	procCreateSolidBrush       = consentGdi32.NewProc("CreateSolidBrush")
	procCreatePen              = consentGdi32.NewProc("CreatePen")
	procRoundRect              = consentGdi32.NewProc("RoundRect")
	procCreateFontW            = consentGdi32.NewProc("CreateFontW")
	procSetBkMode              = consentGdi32.NewProc("SetBkMode")
	procSetTextColor           = consentGdi32.NewProc("SetTextColor")
	procIntersectClipRect      = consentGdi32.NewProc("IntersectClipRect")
	procSaveDC                 = consentGdi32.NewProc("SaveDC")
	procRestoreDC              = consentGdi32.NewProc("RestoreDC")
	procMoveToEx               = consentGdi32.NewProc("MoveToEx")
	procLineTo                 = consentGdi32.NewProc("LineTo")
	procDwmSetWindowAttr       = consentDwmapi.NewProc("DwmSetWindowAttribute")
)

type winRect struct {
	Left, Top, Right, Bottom int32
}

type winPoint struct {
	X, Y int32
}

type winMsg struct {
	Hwnd    uintptr
	Message uint32
	WParam  uintptr
	LParam  uintptr
	Time    uint32
	Pt      winPoint
}

type paintStruct struct {
	Hdc         uintptr
	FErase      int32
	RcPaint     winRect
	FRestore    int32
	FIncUpdate  int32
	RgbReserved [32]byte
}

type wndClassExW struct {
	CbSize        uint32
	Style         uint32
	LpfnWndProc   uintptr
	CbClsExtra    int32
	CbWndExtra    int32
	HInstance     uintptr
	HIcon         uintptr
	HCursor       uintptr
	HbrBackground uintptr
	LpszMenuName  *uint16
	LpszClassName *uint16
	HIconSm       uintptr
}

type consentModalState struct {
	copy            Copy
	layout          DialogLayout
	hwnd            uintptr
	dpiScale        float32
	dark            bool
	hover           DialogHit
	draggingThumb   bool
	dragStartY      float32
	dragStartScroll float32
	accepted        bool
	done            bool
	bodyTextUTF16   []uint16
}

var (
	consentStateMu sync.Mutex
	activeConsent  *consentModalState
)

func rgbColor(r, g, b uint32) uintptr {
	return uintptr(r | (g << 8) | (b << 16))
}

func (s *consentModalState) px(dip float32) int32 {
	return int32(math.Round(float64(dip * s.dpiScale)))
}

func (s *consentModalState) toWinRect(r RectF) winRect {
	return winRect{
		Left:   s.px(r.Left),
		Top:    s.px(r.Top),
		Right:  s.px(r.Right),
		Bottom: s.px(r.Bottom),
	}
}

func (s *consentModalState) makeFont(dipSize float32, weight int32) uintptr {
	face, _ := windows.UTF16PtrFromString("Microsoft YaHei UI")
	height := -s.px(dipSize)
	hFont, _, _ := procCreateFontW.Call(
		uintptr(height), 0, 0, 0,
		uintptr(weight), 0, 0, 0,
		1, // DEFAULT_CHARSET
		0, 0,
		5, // CLEARTYPE_QUALITY
		0,
		uintptr(unsafe.Pointer(face)),
	)
	runtime.KeepAlive(face)
	return hFont
}

func (s *consentModalState) measureBodyHeight(hdc uintptr) {
	if s.layout.ContentHeight > 0 || len(s.bodyTextUTF16) == 0 {
		return
	}
	bodyFont := s.makeFont(13.5, 400)
	if bodyFont != 0 {
		old, _, _ := procSelectObject.Call(hdc, bodyFont)
		defer func() {
			procSelectObject.Call(hdc, old)
			procDeleteObject.Call(bodyFont)
		}()
	}
	tr := s.toWinRect(s.layout.TextRect())
	calc := winRect{Left: 0, Top: 0, Right: tr.Right - tr.Left, Bottom: 0}
	const dtCalcRect = 0x0400
	const dtWordBreak = 0x0010
	const dtNoPrefix = 0x0800
	procDrawTextW.Call(hdc, uintptr(unsafe.Pointer(&s.bodyTextUTF16[0])), uintptr(len(s.bodyTextUTF16)-1), uintptr(unsafe.Pointer(&calc)), dtCalcRect|dtWordBreak|dtNoPrefix)
	contentDip := float32(calc.Bottom)/s.dpiScale + 24
	s.layout.SetContentHeight(contentDip)
}

func fillRounded(hdc uintptr, r winRect, radius int32, fillCol, borderCol uintptr, drawBorder bool) {
	brush, _, _ := procCreateSolidBrush.Call(fillCol)
	defer procDeleteObject.Call(brush)
	var pen uintptr
	if drawBorder {
		pen, _, _ = procCreatePen.Call(0, 1, borderCol) // PS_SOLID
	} else {
		pen, _, _ = procCreatePen.Call(5, 0, 0) // PS_NULL
	}
	defer procDeleteObject.Call(pen)
	oldB, _, _ := procSelectObject.Call(hdc, brush)
	oldP, _, _ := procSelectObject.Call(hdc, pen)
	procRoundRect.Call(hdc, uintptr(r.Left), uintptr(r.Top), uintptr(r.Right), uintptr(r.Bottom), uintptr(radius*2), uintptr(radius*2))
	procSelectObject.Call(hdc, oldB)
	procSelectObject.Call(hdc, oldP)
}

func drawTextCentered(hdc uintptr, text string, r winRect, color uintptr, font uintptr) {
	u16, err := windows.UTF16FromString(text)
	if err != nil || len(u16) <= 1 {
		return
	}
	oldF, _, _ := procSelectObject.Call(hdc, font)
	procSetTextColor.Call(hdc, color)
	const dtCenter = 0x0001
	const dtVCenter = 0x0004
	const dtSingleLine = 0x0020
	const dtNoPrefix = 0x0800
	procDrawTextW.Call(hdc, uintptr(unsafe.Pointer(&u16[0])), uintptr(len(u16)-1), uintptr(unsafe.Pointer(&r)), dtCenter|dtVCenter|dtSingleLine|dtNoPrefix)
	procSelectObject.Call(hdc, oldF)
	runtime.KeepAlive(u16)
}

func drawTextLeft(hdc uintptr, text string, r winRect, color uintptr, font uintptr, singleLine bool) {
	u16, err := windows.UTF16FromString(text)
	if err != nil || len(u16) <= 1 {
		return
	}
	oldF, _, _ := procSelectObject.Call(hdc, font)
	procSetTextColor.Call(hdc, color)
	flags := uintptr(0x0010 | 0x0800) // DT_WORDBREAK | DT_NOPREFIX
	if singleLine {
		flags = 0x0004 | 0x0020 | 0x0800 // DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX
	}
	procDrawTextW.Call(hdc, uintptr(unsafe.Pointer(&u16[0])), uintptr(len(u16)-1), uintptr(unsafe.Pointer(&r)), flags)
	procSelectObject.Call(hdc, oldF)
	runtime.KeepAlive(u16)
}

func (s *consentModalState) paint(hdc uintptr) {
	w := s.px(s.layout.Width)
	h := s.px(s.layout.Height)
	memDC, _, _ := procCreateCompatibleDC.Call(hdc)
	if memDC == 0 {
		return
	}
	defer procDeleteDC.Call(memDC)
	bmp, _, _ := procCreateCompatibleBitmap.Call(hdc, uintptr(w), uintptr(h))
	if bmp == 0 {
		return
	}
	defer procDeleteObject.Call(bmp)
	oldBmp, _, _ := procSelectObject.Call(memDC, bmp)
	defer procSelectObject.Call(memDC, oldBmp)

	procSetBkMode.Call(memDC, 1) // TRANSPARENT
	s.measureBodyHeight(memDC)

	bgCol := rgbColor(0xf7, 0xf9, 0xfc)
	cardCol := rgbColor(0xff, 0xff, 0xff)
	borderCol := rgbColor(0xd0, 0xd6, 0xe2)
	fgCol := rgbColor(0x15, 0x1a, 0x24)
	mutedCol := rgbColor(0x5c, 0x66, 0x7a)
	readyCol := rgbColor(0x15, 0x80, 0x3d)
	accentCol := rgbColor(0x25, 0x63, 0xeb)
	accentHoverCol := rgbColor(0x1d, 0x4e, 0xd8)
	secBg := rgbColor(0xe9, 0xee, 0xf6)
	secHover := rgbColor(0xdc, 0xe3, 0xef)
	thumbCol := rgbColor(0xb4, 0xbe, 0xd0)
	if s.dark {
		bgCol = rgbColor(0x14, 0x18, 0x21)
		cardCol = rgbColor(0x1c, 0x22, 0x30)
		borderCol = rgbColor(0x34, 0x3c, 0x4f)
		fgCol = rgbColor(0xf1, 0xf5, 0xf9)
		mutedCol = rgbColor(0x9a, 0xa4, 0xb8)
		readyCol = rgbColor(0x4a, 0xde, 0x80)
		accentCol = rgbColor(0x3b, 0x82, 0xf6)
		accentHoverCol = rgbColor(0x60, 0xa5, 0xfa)
		secBg = rgbColor(0x27, 0x2e, 0x3f)
		secHover = rgbColor(0x33, 0x3c, 0x52)
		thumbCol = rgbColor(0x4f, 0x5b, 0x75)
	}

	fullRect := winRect{0, 0, w, h}
	bgBrush, _, _ := procCreateSolidBrush.Call(bgCol)
	procFillRect.Call(memDC, uintptr(unsafe.Pointer(&fullRect)), bgBrush)
	procDeleteObject.Call(bgBrush)

	titleFont := s.makeFont(17, 700)
	subFont := s.makeFont(12, 400)
	bodyFont := s.makeFont(13.5, 400)
	btnFont := s.makeFont(13, 600)
	defer procDeleteObject.Call(titleFont)
	defer procDeleteObject.Call(subFont)
	defer procDeleteObject.Call(bodyFont)
	defer procDeleteObject.Call(btnFont)

	// 顶部标题与说明
	drawTextLeft(memDC, s.copy.WindowTitle, s.toWinRect(RectF{s.layout.Pad, 18, s.layout.Width - 60, 46}), fgCol, titleFont, true)
	hintText := s.copy.ScrollHintPending
	hintCol := mutedCol
	if s.layout.ReachedBottom {
		hintText = s.copy.ScrollHintReady
		hintCol = readyCol
	}
	drawTextLeft(memDC, hintText, s.toWinRect(RectF{s.layout.Pad, 48, s.layout.Width - 60, 72}), hintCol, subFont, true)

	// 右上角关闭按钮
	closeR := s.toWinRect(s.layout.CloseRect())
	if s.hover == HitClose {
		fillRounded(memDC, closeR, s.px(7), secHover, borderCol, false)
	}
	pen, _, _ := procCreatePen.Call(0, uintptr(max(1, s.px(1.5))), mutedCol)
	oldPen, _, _ := procSelectObject.Call(memDC, pen)
	cx := (closeR.Left + closeR.Right) / 2
	cy := (closeR.Top + closeR.Bottom) / 2
	d := s.px(5)
	procMoveToEx.Call(memDC, uintptr(cx-d), uintptr(cy-d), 0)
	procLineTo.Call(memDC, uintptr(cx+d), uintptr(cy+d))
	procMoveToEx.Call(memDC, uintptr(cx+d), uintptr(cy-d), 0)
	procLineTo.Call(memDC, uintptr(cx-d), uintptr(cy+d))
	procSelectObject.Call(memDC, oldPen)
	procDeleteObject.Call(pen)

	// 正文圆角卡片
	bodyBox := s.toWinRect(s.layout.BodyBox())
	fillRounded(memDC, bodyBox, s.px(12), cardCol, borderCol, true)

	// 裁剪并绘制可滚动免责声明正文
	textR := s.toWinRect(s.layout.TextRect())
	saved, _, _ := procSaveDC.Call(memDC)
	procIntersectClipRect.Call(memDC, uintptr(textR.Left), uintptr(textR.Top), uintptr(textR.Right), uintptr(textR.Bottom))
	if len(s.bodyTextUTF16) > 1 {
		oldF, _, _ := procSelectObject.Call(memDC, bodyFont)
		procSetTextColor.Call(memDC, fgCol)
		scrollPx := s.px(s.layout.ScrollY)
		drawR := winRect{
			Left:   textR.Left,
			Top:    textR.Top - scrollPx,
			Right:  textR.Right,
			Bottom: textR.Top - scrollPx + s.px(s.layout.ContentHeight+40),
		}
		procDrawTextW.Call(memDC, uintptr(unsafe.Pointer(&s.bodyTextUTF16[0])), uintptr(len(s.bodyTextUTF16)-1), uintptr(unsafe.Pointer(&drawR)), 0x0010|0x0800)
		procSelectObject.Call(memDC, oldF)
	}
	procRestoreDC.Call(memDC, saved)

	// 极简滚动条滑块
	if thumb := s.layout.ThumbRect(); thumb.Width() > 0 {
		fillRounded(memDC, s.toWinRect(thumb), s.px(3), thumbCol, thumbCol, false)
	}

	// 底部操作按钮：不同意并退出（默认安全选项）+ 同意并继续（滚到底部解锁）
	declineBg := secBg
	if s.hover == HitDecline {
		declineBg = secHover
	}
	declineR := s.toWinRect(s.layout.DeclineRect())
	fillRounded(memDC, declineR, s.px(9), declineBg, borderCol, false)
	drawTextCentered(memDC, s.copy.DeclineButton, declineR, fgCol, btnFont)

	acceptR := s.toWinRect(s.layout.AcceptRect())
	acceptBg := secBg
	acceptFg := mutedCol
	if s.layout.CanAccept() {
		acceptBg = accentCol
		if s.hover == HitAccept {
			acceptBg = accentHoverCol
		}
		acceptFg = rgbColor(0xff, 0xff, 0xff)
	}
	fillRounded(memDC, acceptR, s.px(9), acceptBg, borderCol, false)
	drawTextCentered(memDC, s.copy.AcceptButton, acceptR, acceptFg, btnFont)

	// 外框细描边
	framePen, _, _ := procCreatePen.Call(0, 1, borderCol)
	oldFrameP, _, _ := procSelectObject.Call(memDC, framePen)
	nullBrush, _, _ := procCreateSolidBrush.Call(bgCol)
	// 仅绘制最外层边界线
	procMoveToEx.Call(memDC, 0, 0, 0)
	procLineTo.Call(memDC, uintptr(w-1), 0)
	procLineTo.Call(memDC, uintptr(w-1), uintptr(h-1))
	procLineTo.Call(memDC, 0, uintptr(h-1))
	procLineTo.Call(memDC, 0, 0)
	procSelectObject.Call(memDC, oldFrameP)
	procDeleteObject.Call(framePen)
	procDeleteObject.Call(nullBrush)

	procBitBlt.Call(hdc, 0, 0, uintptr(w), uintptr(h), memDC, 0, 0, 0x00CC0020) // SRCCOPY
}

func consentWndProc(hwnd, msg, wp, lp uintptr) uintptr {
	consentStateMu.Lock()
	s := activeConsent
	consentStateMu.Unlock()
	if s == nil {
		r, _, _ := procDefWindowProcW.Call(hwnd, msg, wp, lp)
		return r
	}

	const (
		wmDestroy     = 0x0002
		wmPaint       = 0x000F
		wmClose       = 0x0010
		wmEraseBkgnd  = 0x0014
		wmNcHitTest   = 0x0084
		wmKeyDown     = 0x0100
		wmMouseMove   = 0x0200
		wmLButtonDown = 0x0201
		wmLButtonUp   = 0x0202
		wmMouseWheel  = 0x020A
		htClient      = 1
		htCaption     = 2
	)

	switch msg {
	case wmEraseBkgnd:
		return 1
	case wmPaint:
		var ps paintStruct
		hdc, _, _ := procBeginPaint.Call(hwnd, uintptr(unsafe.Pointer(&ps)))
		if hdc != 0 {
			s.paint(hdc)
			procEndPaint.Call(hwnd, uintptr(unsafe.Pointer(&ps)))
		}
		return 0
	case wmNcHitTest:
		pt := winPoint{
			X: int32(int16(lp & 0xFFFF)),
			Y: int32(int16((lp >> 16) & 0xFFFF)),
		}
		procScreenToClient.Call(hwnd, uintptr(unsafe.Pointer(&pt)))
		if s.layout.HitTest(float32(pt.X)/s.dpiScale, float32(pt.Y)/s.dpiScale) == HitHeaderDrag {
			return htCaption
		}
		return htClient
	case wmMouseMove:
		x := float32(int16(lp&0xFFFF)) / s.dpiScale
		y := float32(int16((lp>>16)&0xFFFF)) / s.dpiScale
		if s.draggingThumb && s.layout.MaxScroll > 1 {
			trackH := s.layout.BodyBox().Height() - 20 - s.layout.ThumbRect().Height()
			if trackH > 1 {
				delta := (y - s.dragStartY) / trackH * s.layout.MaxScroll
				s.layout.ScrollTo(s.dragStartScroll + delta)
				procInvalidateRect.Call(hwnd, 0, 0)
			}
			return 0
		}
		hit := s.layout.HitTest(x, y)
		if hit != s.hover {
			s.hover = hit
			procInvalidateRect.Call(hwnd, 0, 0)
		}
		return 0
	case wmLButtonDown:
		x := float32(int16(lp&0xFFFF)) / s.dpiScale
		y := float32(int16((lp>>16)&0xFFFF)) / s.dpiScale
		if s.layout.HitTest(x, y) == HitScrollbarThumb {
			s.draggingThumb = true
			s.dragStartY = y
			s.dragStartScroll = s.layout.ScrollY
			procSetCapture.Call(hwnd)
			return 0
		}
		return 0
	case wmLButtonUp:
		if s.draggingThumb {
			s.draggingThumb = false
			procReleaseCapture.Call()
			return 0
		}
		x := float32(int16(lp&0xFFFF)) / s.dpiScale
		y := float32(int16((lp>>16)&0xFFFF)) / s.dpiScale
		switch s.layout.HitTest(x, y) {
		case HitClose, HitDecline:
			s.accepted = false
			procDestroyWindow.Call(hwnd)
		case HitAccept:
			if s.layout.CanAccept() {
				s.accepted = true
				procDestroyWindow.Call(hwnd)
			}
		}
		return 0
	case wmMouseWheel:
		delta := int16((wp >> 16) & 0xFFFF)
		s.layout.ScrollBy(-float32(delta) / 120.0 * 48.0)
		procInvalidateRect.Call(hwnd, 0, 0)
		return 0
	case wmKeyDown:
		switch wp {
		case 0x1B: // VK_ESCAPE
			s.accepted = false
			procDestroyWindow.Call(hwnd)
		case 0x26: // VK_UP
			s.layout.ScrollBy(-40)
			procInvalidateRect.Call(hwnd, 0, 0)
		case 0x28: // VK_DOWN
			s.layout.ScrollBy(40)
			procInvalidateRect.Call(hwnd, 0, 0)
		case 0x21: // VK_PRIOR (PageUp)
			s.layout.ScrollBy(-s.layout.TextRect().Height() * 0.85)
			procInvalidateRect.Call(hwnd, 0, 0)
		case 0x22: // VK_NEXT (PageDown)
			s.layout.ScrollBy(s.layout.TextRect().Height() * 0.85)
			procInvalidateRect.Call(hwnd, 0, 0)
		case 0x24: // VK_HOME
			s.layout.ScrollTo(0)
			procInvalidateRect.Call(hwnd, 0, 0)
		case 0x23: // VK_END
			s.layout.ScrollTo(s.layout.MaxScroll)
			procInvalidateRect.Call(hwnd, 0, 0)
		}
		return 0
	case wmClose:
		s.accepted = false
		procDestroyWindow.Call(hwnd)
		return 0
	case wmDestroy:
		s.done = true
		procPostQuitMessage.Call(0)
		return 0
	}
	r, _, _ := procDefWindowProcW.Call(hwnd, msg, wp, lp)
	return r
}

var consentWndProcCallback = windows.NewCallback(consentWndProc)

// documentDialogWithCopy 使用现代自绘圆角模态窗口展示首次启动免责声明（取代裸 GDI DLGTEMPLATE）。
// 默认拒绝；未阅读至文末前禁止同意，关闭窗口绝不记录同意状态。
func documentDialogWithCopy(copy Copy) bool {
	normalized := strings.ReplaceAll(strings.ReplaceAll(copy.DisclaimerText, "\r\n", "\n"), "\n", "\r\n")
	bodyU16, _ := windows.UTF16FromString(normalized)

	state := &consentModalState{
		copy:          copy,
		layout:        NewDialogLayout(),
		dpiScale:      1.0,
		dark:          windialog.IsSystemDarkTheme(),
		bodyTextUTF16: bodyU16,
	}

	className, _ := windows.UTF16PtrFromString("DotIsleModernConsentWindow")
	titlePtr, _ := windows.UTF16PtrFromString(copy.WindowTitle)
	cursor, _, _ := procLoadCursorW.Call(0, 32512) // IDC_ARROW

	wc := wndClassExW{
		CbSize:        uint32(unsafe.Sizeof(wndClassExW{})),
		Style:         0x0002 | 0x0001 | 0x00020000, // CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW
		LpfnWndProc:   consentWndProcCallback,
		HCursor:       cursor,
		LpszClassName: className,
	}
	procRegisterClassExW.Call(uintptr(unsafe.Pointer(&wc)))

	screenW, _, _ := procGetSystemMetrics.Call(0) // SM_CXSCREEN
	screenH, _, _ := procGetSystemMetrics.Call(1) // SM_CYSCREEN
	initW := int32(state.layout.Width)
	initH := int32(state.layout.Height)
	posX := (int32(screenW) - initW) / 2
	posY := (int32(screenH) - initH) / 2

	consentStateMu.Lock()
	activeConsent = state
	consentStateMu.Unlock()
	defer func() {
		consentStateMu.Lock()
		if activeConsent == state {
			activeConsent = nil
		}
		consentStateMu.Unlock()
	}()

	const wsPopup = 0x80000000
	const wsClipChildren = 0x02000000
	hwnd, _, _ := procCreateWindowExW.Call(
		0,
		uintptr(unsafe.Pointer(className)),
		uintptr(unsafe.Pointer(titlePtr)),
		wsPopup|wsClipChildren,
		uintptr(posX), uintptr(posY), uintptr(initW), uintptr(initH),
		0, 0, 0, 0,
	)
	runtime.KeepAlive(className)
	runtime.KeepAlive(titlePtr)
	if hwnd == 0 {
		return false
	}
	state.hwnd = hwnd

	if procGetDpiForWindow.Find() == nil {
		if dpi, _, _ := procGetDpiForWindow.Call(hwnd); dpi >= 96 {
			state.dpiScale = float32(dpi) / 96.0
			scaledW := state.px(state.layout.Width)
			scaledH := state.px(state.layout.Height)
			sx := (int32(screenW) - scaledW) / 2
			sy := (int32(screenH) - scaledH) / 2
			consentUser32.NewProc("SetWindowPos").Call(hwnd, 0, uintptr(sx), uintptr(sy), uintptr(scaledW), uintptr(scaledH), 0x0004) // SWP_NOZORDER
		}
	}

	// 启用 DWM 原生圆角与深色模式边框属性
	if procDwmSetWindowAttr.Find() == nil {
		corner := uint32(2) // DWMWCP_ROUND
		procDwmSetWindowAttr.Call(hwnd, 33, uintptr(unsafe.Pointer(&corner)), unsafe.Sizeof(corner))
		darkVal := int32(0)
		if state.dark {
			darkVal = 1
		}
		if hr, _, _ := procDwmSetWindowAttr.Call(hwnd, 20, uintptr(unsafe.Pointer(&darkVal)), unsafe.Sizeof(darkVal)); hr != 0 {
			procDwmSetWindowAttr.Call(hwnd, 19, uintptr(unsafe.Pointer(&darkVal)), unsafe.Sizeof(darkVal))
		}
	}

	procShowWindow.Call(hwnd, 1) // SW_SHOWNORMAL
	procUpdateWindow.Call(hwnd)
	procSetForegroundWindow.Call(hwnd)

	var msg winMsg
	for !state.done {
		ret, _, _ := procGetMessageW.Call(uintptr(unsafe.Pointer(&msg)), 0, 0, 0)
		if int32(ret) <= 0 {
			break
		}
		procTranslateMessage.Call(uintptr(unsafe.Pointer(&msg)))
		procDispatchMessageW.Call(uintptr(unsafe.Pointer(&msg)))
	}
	return state.accepted
}
