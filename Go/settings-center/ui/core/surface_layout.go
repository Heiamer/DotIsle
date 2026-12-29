package core

import "math"

// MicaSurfacePolicy 描述控制中心顶层画布与侧边栏的材质透传策略。
type MicaSurfacePolicy struct {
	UseMicaBackdrop bool
	CanvasAlpha     float32 // 0 表示完全透明透出 DWM Mica，1 表示实色底板
	SidebarAlpha    float32 // 半透明微染层或 1 表示实色侧边栏
}

// ResolveMicaSurface 仅以 DwmGetWindowAttribute 探测到的真实 backdropMica 为唯一真相源，
// 决议画布与侧边栏透明度：
// - 高对比度模式或未激活 Mica 时严格保持 1.0 实色底板（零假回退、零黑底穿帮）；
// - 真实激活 Mica 时，主画布完全透明透出原生 Mica 材质，侧边栏叠加以受控半透明微染层形成清晰层级。
func ResolveMicaSurface(backdropMica, dark, highContrast bool) MicaSurfacePolicy {
	if !backdropMica || highContrast {
		return MicaSurfacePolicy{
			UseMicaBackdrop: false,
			CanvasAlpha:     1.0,
			SidebarAlpha:    1.0,
		}
	}
	sidebarAlpha := float32(0.52)
	if dark {
		sidebarAlpha = 0.48
	}
	return MicaSurfacePolicy{
		UseMicaBackdrop: true,
		CanvasAlpha:     0.0,
		SidebarAlpha:    sidebarAlpha,
	}
}

// ClampBodyWidth 计算右侧主内容区宽度，严格保证 bodyW <= max(0, winW - sideW)，
// 杜绝窄窗下固定最小宽度导致内容区向右溢出。
func ClampBodyWidth(winW, sideW float32) float32 {
	avail := winW - sideW
	if avail < 0 {
		return 0
	}
	return avail
}

// SponsorDialogLayout 描述赞助弹窗在任意视口高度下的无重叠几何布局。
type SponsorDialogLayout struct {
	DialogW      float32
	DialogH      float32
	HeaderH      float32
	BodyTop      float32
	BodyH        float32
	BodyContentH float32
	NeedsScroll  bool
	NoticeTop    float32
	NoticeH      float32
	QRTop        float32
	QRCardH      float32
	HonorTop     float32
	HonorH       float32
	CloseBtnTop  float32
	CloseBtnH    float32
	FooterGap    float32
}

// ComputeSponsorDialogLayout 按视口宽高计算赞助弹窗各区块几何坐标，
// 保证底部关闭按钮与答谢名单之间始终存在严格非负安全间隙（>= 12px）；
// 当视口较矮无法同时展示全部内容时，自动启用中间内容区内部滚动。
func ComputeSponsorDialogLayout(viewW, viewH float32) SponsorDialogLayout {
	const (
		idealW    float32 = 620
		idealH    float32 = 560
		headerH   float32 = 56
		footerH   float32 = 58
		closeBtnH float32 = 34
		footerGap float32 = 12
		noticeTop float32 = 0
		noticeH   float32 = 40
		qrGap     float32 = 12
		qrCardH   float32 = 288
		honorGap  float32 = 12
		honorH    float32 = 78
		bottomPad float32 = 8
	)
	dw := min(idealW, max(float32(360), viewW-40))
	if viewW > 0 && dw > viewW-16 {
		dw = max(float32(280), viewW-16)
	}
	dh := min(idealH, max(float32(280), viewH-40))
	if viewH > 0 && dh > viewH-16 {
		dh = max(float32(240), viewH-16)
	}

	closeBtnTop := dh - 50
	if closeBtnTop < headerH+60 {
		closeBtnTop = max(headerH+16, dh-closeBtnH-12)
	}
	bodyTop := headerH
	bodyH := max(float32(60), closeBtnTop-footerGap-bodyTop)

	qrTop := noticeTop + noticeH + qrGap
	honorTop := qrTop + qrCardH + honorGap
	contentH := honorTop + honorH + bottomPad

	return SponsorDialogLayout{
		DialogW:      dw,
		DialogH:      dh,
		HeaderH:      headerH,
		BodyTop:      bodyTop,
		BodyH:        bodyH,
		BodyContentH: contentH,
		NeedsScroll:  contentH > bodyH,
		NoticeTop:    noticeTop,
		NoticeH:      noticeH,
		QRTop:        qrTop,
		QRCardH:      qrCardH,
		HonorTop:     honorTop,
		HonorH:       honorH,
		CloseBtnTop:  closeBtnTop,
		CloseBtnH:    closeBtnH,
		FooterGap:    closeBtnTop - (bodyTop + bodyH),
	}
}

// EstimateTextWidth 按中英文字符宽度估算单行文本逻辑像素宽度。
func EstimateTextWidth(text string, fontSize float32) float32 {
	units := 0
	for _, r := range text {
		if r > 0x2E80 {
			units += 2
		} else {
			units++
		}
	}
	return float32(units) * fontSize * 0.55
}

// EstimateWrappedLines 估算文本在 maxW 宽度限制下折行后的行数（至少 1 行）。
func EstimateWrappedLines(text string, maxW, fontSize float32) int {
	if text == "" {
		return 1
	}
	if maxW <= 0 || fontSize <= 0 {
		return 1
	}
	// 预留少量字形测量余量，避免中英文混排或长路径换行导致最后一行与下方控件重叠。
	effectiveW := maxW * 0.92
	if effectiveW < fontSize {
		effectiveW = fontSize
	}
	totalW := EstimateTextWidth(text, fontSize)
	lines := int(math.Ceil(float64(totalW) / float64(effectiveW)))
	if lines < 1 {
		lines = 1
	}
	return lines
}

// WrappedTextHeight 计算多行折行文本占用的总高度。
func WrappedTextHeight(text string, maxW, fontSize, lineHeight float32) float32 {
	if lineHeight <= 0 {
		lineHeight = fontSize * 1.45
	}
	return float32(EstimateWrappedLines(text, maxW, fontSize)) * lineHeight
}
