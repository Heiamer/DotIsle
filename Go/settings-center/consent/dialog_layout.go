package consent

// RectF 描述逻辑像素（DIP）坐标系下的矩形区域。
type RectF struct {
	Left   float32
	Top    float32
	Right  float32
	Bottom float32
}

// Width 返回矩形宽度。
func (r RectF) Width() float32 { return r.Right - r.Left }

// Height 返回矩形高度。
func (r RectF) Height() float32 { return r.Bottom - r.Top }

// Contains 判断逻辑坐标 (x, y) 是否落在矩形内部。
func (r RectF) Contains(x, y float32) bool {
	return x >= r.Left && x <= r.Right && y >= r.Top && y <= r.Bottom
}

// DialogHit 表示首启合规弹窗的交互命中区域。
type DialogHit int

const (
	HitNone DialogHit = iota
	HitClose
	HitDecline
	HitAccept
	HitHeaderDrag
	HitScrollbarThumb
	HitBody
)

// DialogLayout 管理圆角自绘首启合规弹窗的几何布局与滚动状态（纯 Go，零 Win32 依赖）。
type DialogLayout struct {
	Width         float32
	Height        float32
	HeaderH       float32
	FooterH       float32
	Pad           float32
	ContentHeight float32
	ScrollY       float32
	MaxScroll     float32
	ReachedBottom bool
}

// NewDialogLayout 创建与 C++23 自绘免责声明窗一致的 580x620 逻辑尺寸布局。
func NewDialogLayout() DialogLayout {
	return DialogLayout{
		Width:   580,
		Height:  620,
		HeaderH: 82,
		FooterH: 78,
		Pad:     24,
	}
}

// BodyBox 返回正文卡片区域。
func (l DialogLayout) BodyBox() RectF {
	return RectF{l.Pad, l.HeaderH, l.Width - l.Pad, l.Height - l.FooterH}
}

// TextRect 返回正文内部文字排版区域（预留内边距与右侧滚动条）。
func (l DialogLayout) TextRect() RectF {
	b := l.BodyBox()
	return RectF{b.Left + 18, b.Top + 14, b.Right - 24, b.Bottom - 14}
}

// CloseRect 返回右上角关闭按钮区域。
func (l DialogLayout) CloseRect() RectF {
	return RectF{l.Width - 46, 18, l.Width - 16, 48}
}

// DeclineRect 返回“不同意并退出”按钮区域。
func (l DialogLayout) DeclineRect() RectF {
	const btnW float32 = 136
	const gap float32 = 12
	return RectF{l.Width - l.Pad - btnW - gap - btnW, l.Height - 56, l.Width - l.Pad - btnW - gap, l.Height - 20}
}

// AcceptRect 返回“同意并继续”按钮区域。
func (l DialogLayout) AcceptRect() RectF {
	const btnW float32 = 136
	return RectF{l.Width - l.Pad - btnW, l.Height - 56, l.Width - l.Pad, l.Height - 20}
}

// HeaderRect 返回顶部可拖拽标题栏区域。
func (l DialogLayout) HeaderRect() RectF {
	return RectF{0, 0, l.Width, l.HeaderH}
}

// ThumbRect 返回极简圆角滚动条滑块区域；无需滚动时返回零矩形。
func (l DialogLayout) ThumbRect() RectF {
	b := l.BodyBox()
	trackH := b.Height() - 20
	viewH := l.TextRect().Height()
	if l.MaxScroll <= 1 || l.ContentHeight <= viewH {
		return RectF{}
	}
	thumbH := trackH * (viewH / l.ContentHeight)
	if thumbH < 34 {
		thumbH = 34
	}
	ratio := l.ScrollY / l.MaxScroll
	if ratio < 0 {
		ratio = 0
	} else if ratio > 1 {
		ratio = 1
	}
	y0 := b.Top + 10 + (trackH-thumbH)*ratio
	return RectF{b.Right - 10, y0, b.Right - 4, y0 + thumbH}
}

// SetContentHeight 根据实际排版高度计算最大滚动距离，并在内容无需滚动时自动标记已读至文末。
func (l *DialogLayout) SetContentHeight(contentH float32) {
	l.ContentHeight = contentH
	viewH := l.TextRect().Height()
	if contentH > viewH {
		l.MaxScroll = contentH - viewH
	} else {
		l.MaxScroll = 0
	}
	if l.MaxScroll <= 1 {
		l.ReachedBottom = true
		l.ScrollY = 0
	} else if l.ScrollY > l.MaxScroll {
		l.ScrollY = l.MaxScroll
	}
}

// ScrollTo 更新滚动偏移量并在到达底部阈值内解锁“同意并继续”。
func (l *DialogLayout) ScrollTo(next float32) {
	if next < 0 {
		next = 0
	}
	if next > l.MaxScroll {
		next = l.MaxScroll
	}
	l.ScrollY = next
	if l.MaxScroll <= 1 || l.ScrollY >= l.MaxScroll-6 {
		l.ReachedBottom = true
	}
}

// ScrollBy 按增量滚动。
func (l *DialogLayout) ScrollBy(delta float32) {
	l.ScrollTo(l.ScrollY + delta)
}

// CanAccept 返回当前是否允许用户确认同意。
func (l DialogLayout) CanAccept() bool {
	return l.ReachedBottom
}

// HitTest 判断给定逻辑坐标命中的交互控件。
func (l DialogLayout) HitTest(x, y float32) DialogHit {
	if l.CloseRect().Contains(x, y) {
		return HitClose
	}
	if l.AcceptRect().Contains(x, y) {
		return HitAccept
	}
	if l.DeclineRect().Contains(x, y) {
		return HitDecline
	}
	if thumb := l.ThumbRect(); thumb.Width() > 0 && thumb.Contains(x, y) {
		return HitScrollbarThumb
	}
	if l.BodyBox().Contains(x, y) {
		return HitBody
	}
	if l.HeaderRect().Contains(x, y) {
		return HitHeaderDrag
	}
	return HitNone
}
