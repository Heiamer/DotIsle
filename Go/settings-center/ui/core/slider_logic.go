package core

import "math"

// Clamp01 将浮点数夹紧在 [0, 1] 区间，同时安全处理 NaN。
func Clamp01(v float64) float64 {
	if math.IsNaN(v) || v < 0 {
		return 0
	}
	if v > 1 {
		return 1
	}
	return v
}

// SliderVisualMetrics 描述细轨滑块的填充宽度与旋钮中心偏移。
type SliderVisualMetrics struct {
	FillWidth float32
	KnobX     float32
	DotSize   float32
}

// ComputeSliderVisualMetrics 根据滑块宽度、归一化进度与按压状态计算轨道填充与旋钮坐标。
func ComputeSliderVisualMetrics(w, trackH float32, fraction float64, pressed bool) SliderVisualMetrics {
	if w < 0 {
		w = 0
	}
	frac := float32(Clamp01(fraction))
	dotSize := float32(14)
	if pressed {
		dotSize = 16
	}
	fillW := w * frac
	if fillW < trackH {
		fillW = trackH
	}
	if fillW > w {
		fillW = w
	}
	maxKX := w - dotSize
	if maxKX < 0 {
		maxKX = 0
	}
	kx := w*frac - dotSize/2
	if kx < 0 {
		kx = 0
	}
	if kx > maxKX {
		kx = maxKX
	}
	return SliderVisualMetrics{
		FillWidth: fillW,
		KnobX:     kx,
		DotSize:   dotSize,
	}
}

// LeafFraction 将 [minV, maxV] 区间的值归一化为 [0, 1]。
func LeafFraction(value, minV, maxV float64) float64 {
	if maxV <= minV {
		return 0
	}
	return Clamp01((value - minV) / (maxV - minV))
}

// RoundSliderCommit 将归一化分数映射回 [minV, maxV] 并四舍五入为目标提交整数值。
func RoundSliderCommit(fraction, minV, maxV float64) float64 {
	if maxV <= minV {
		return minV
	}
	f := Clamp01(fraction)
	v := math.Round(minV + (maxV-minV)*f)
	if v < minV {
		v = minV
	}
	if v > maxV {
		v = maxV
	}
	return v
}

// StepSliderValue 计算键盘方向键微调后的新值与归一化分数，保证严格落在 [minV, maxV] 内。
func StepSliderValue(current, minV, maxV, step float64, dir int) (nextVal float64, nextFrac float64) {
	if maxV <= minV {
		return minV, 0
	}
	if step <= 0 {
		step = 1
	}
	nextVal = current + float64(dir)*step
	if nextVal < minV {
		nextVal = minV
	}
	if nextVal > maxV {
		nextVal = maxV
	}
	return nextVal, LeafFraction(nextVal, minV, maxV)
}

// ShouldBypassClickGuard 判定当前是否处于显式声明的连续拖拽通道。
// 普通按钮点击期间返回 false（保持 clickGuard 防止按下-抬起之间重建吞掉点击）；
// 当取色器色板/色相条、AI 额度时间轴或布局编辑器滑块处于主动拖拽态时返回 true，
// 允许 requestRebuild() 立即刷新视图，彻底消除拖拽冻结。
func ShouldBypassClickGuard(padDragging, quotaDragging, editorDragging bool) bool {
	return padDragging || quotaDragging || editorDragging
}
