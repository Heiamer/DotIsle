package ui

import (
	"bytes"
	"container/list"
	"encoding/binary"
	"errors"
	"image"
	"image/color"
	_ "image/jpeg"
	_ "image/png"
	"os"
	"path/filepath"
	"strings"
	"sync"

	"dotisle/settings/prefs"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

const (
	clipThumbMaxWidth  = 112
	clipThumbMaxHeight = 72
	clipThumbMaxBytes  = 16 * 1024 * 1024
)

type clipThumbEntry struct {
	key string
	bmp *ui.Bitmap
}

type clipThumbCache struct {
	mu           sync.Mutex
	maxCap       int
	failedMaxCap int
	order        *list.List // front = MRU, back = LRU
	entries      map[string]*list.Element
	inFlight     map[string]bool
	failedOrder  *list.List // front = MRU, back = LRU
	failed       map[string]*list.Element
}

var (
	// 每次重建都会读取整份历史，容量小于列表时会反复淘汰、解码并触发重建。
	clipThumbMaxEntries  = int(prefs.CanonicalNumericBounds["ClipboardMaxItems"].Max)
	clipThumbDecodeSlots = make(chan struct{}, 2)
	globalClipThumbCache = newClipThumbCache(clipThumbMaxEntries)
	// clipThumbRunOnMain 保证所有 GPU 位图创建（ui.NewBitmap）严格在主线程执行；单元测试可注入同步派发器校验线程边界。
	clipThumbRunOnMain = func(fn func()) {
		mygo.RunOnMain(fn)
	}
	// clipThumbNewBitmap 仅在主线程回调中调用，单元测试可替换以验证不在后台协程中建位图。
	clipThumbNewBitmap = func(img image.Image) *ui.Bitmap {
		return ui.NewBitmap(img)
	}
)

func newClipThumbCache(maxCap int) *clipThumbCache {
	if maxCap <= 0 {
		maxCap = clipThumbMaxEntries
	}
	failedCap := max(64, maxCap*2)
	return &clipThumbCache{
		maxCap:       maxCap,
		failedMaxCap: failedCap,
		order:        list.New(),
		entries:      make(map[string]*list.Element, maxCap),
		inFlight:     make(map[string]bool),
		failedOrder:  list.New(),
		failed:       make(map[string]*list.Element),
	}
}

func (c *clipThumbCache) get(key string) (*ui.Bitmap, bool) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if elem, ok := c.entries[key]; ok {
		c.order.MoveToFront(elem)
		return elem.Value.(*clipThumbEntry).bmp, true
	}
	return nil, false
}

func (c *clipThumbCache) put(key string, bmp *ui.Bitmap) {
	c.mu.Lock()
	defer c.mu.Unlock()
	delete(c.inFlight, key)
	if failedElem, ok := c.failed[key]; ok {
		c.failedOrder.Remove(failedElem)
		delete(c.failed, key)
	}
	if elem, ok := c.entries[key]; ok {
		elem.Value.(*clipThumbEntry).bmp = bmp
		c.order.MoveToFront(elem)
		return
	}
	elem := c.order.PushFront(&clipThumbEntry{key: key, bmp: bmp})
	c.entries[key] = elem
	for c.order.Len() > c.maxCap {
		tail := c.order.Back()
		if tail == nil {
			break
		}
		evicted := tail.Value.(*clipThumbEntry)
		delete(c.entries, evicted.key)
		c.order.Remove(tail)
	}
}

func (c *clipThumbCache) clearInFlight(key string) {
	c.mu.Lock()
	delete(c.inFlight, key)
	c.mu.Unlock()
}

func (c *clipThumbCache) markFailed(key string) {
	c.mu.Lock()
	defer c.mu.Unlock()
	delete(c.inFlight, key)
	if elem, ok := c.failed[key]; ok {
		c.failedOrder.MoveToFront(elem)
		return
	}
	elem := c.failedOrder.PushFront(key)
	c.failed[key] = elem
	for c.failedOrder.Len() > c.failedMaxCap {
		tail := c.failedOrder.Back()
		if tail == nil {
			break
		}
		evictedKey := tail.Value.(string)
		delete(c.failed, evictedKey)
		c.failedOrder.Remove(tail)
	}
}

func (c *clipThumbCache) tryBegin(key string) bool {
	c.mu.Lock()
	defer c.mu.Unlock()
	if _, ok := c.entries[key]; ok {
		return false
	}
	if _, failed := c.failed[key]; failed || c.inFlight[key] {
		return false
	}
	c.inFlight[key] = true
	return true
}

func (c *clipThumbCache) len() int {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.order.Len()
}

func (c *clipThumbCache) failedLen() int {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.failedOrder.Len()
}

func (c *clipThumbCache) clear() {
	c.mu.Lock()
	c.order.Init()
	clear(c.entries)
	clear(c.inFlight)
	c.failedOrder.Init()
	clear(c.failed)
	c.mu.Unlock()
}

func (a *App) resolveClipboardImagePath(relOrAbs string) string {
	cleaned := strings.TrimSpace(relOrAbs)
	if cleaned == "" {
		return ""
	}
	if !filepath.IsLocal(cleaned) {
		return ""
	}
	if strings.TrimSpace(a.Data) == "" {
		return ""
	}
	joined := filepath.Clean(filepath.Join(a.Data, filepath.FromSlash(cleaned)))
	base := filepath.Clean(a.Data)
	rel, err := filepath.Rel(base, joined)
	if err != nil || strings.HasPrefix(rel, "..") {
		return ""
	}
	return joined
}

// clipboardThumbnailBitmap 返回缓存的剪贴板图片缩略图；未命中时在后台协程解码并缩放为 RGBA，
// 再通过主线程派发器调用 ui.NewBitmap 创建 GPU 位图并触发刷新（严禁后台协程建位图）。
func (a *App) clipboardThumbnailBitmap(relPath, hash string) *ui.Bitmap {
	fullPath := a.resolveClipboardImagePath(relPath)
	if fullPath == "" {
		return nil
	}
	cacheKey := fullPath
	if hash != "" {
		cacheKey = fullPath + "#" + hash
	}
	if bmp, ok := globalClipThumbCache.get(cacheKey); ok {
		return bmp
	}
	if !globalClipThumbCache.tryBegin(cacheKey) {
		return nil
	}
	a.startAsync(func() {
		clipThumbDecodeSlots <- struct{}{}
		defer func() { <-clipThumbDecodeSlots }()
		rgba, err := decodeClipboardThumbFile(fullPath, clipThumbMaxWidth, clipThumbMaxHeight)
		if err != nil || rgba == nil {
			globalClipThumbCache.markFailed(cacheKey)
			return
		}
		dispatch := clipThumbRunOnMain
		if a.onApplyAsync != nil {
			dispatch = a.onApplyAsync
		}
		dispatch(func() {
			if a.isCenterHidden() {
				globalClipThumbCache.clearInFlight(cacheKey)
				return
			}
			bmp := clipThumbNewBitmap(rgba)
			if bmp == nil {
				globalClipThumbCache.markFailed(cacheKey)
				return
			}
			globalClipThumbCache.put(cacheKey, bmp)
			a.Refresh()
		})
	})
	return nil
}

func decodeClipboardThumbFile(path string, maxW, maxH int) (*image.RGBA, error) {
	info, err := os.Stat(path)
	if err != nil || !info.Mode().IsRegular() || info.Size() <= 0 || info.Size() > clipThumbMaxBytes {
		return nil, errors.New("invalid clipboard image file")
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var src image.Image
	if len(raw) >= 54 && raw[0] == 'B' && raw[1] == 'M' {
		src, err = decodeSimpleBMP(raw)
	} else {
		cfg, _, configErr := image.DecodeConfig(bytes.NewReader(raw))
		if configErr != nil || cfg.Width <= 0 || cfg.Height <= 0 || cfg.Width > 8192 || cfg.Height > 8192 || cfg.Width*cfg.Height > clipThumbMaxBytes/4 {
			return nil, errors.New("invalid clipboard image dimensions")
		}
		src, _, err = image.Decode(bytes.NewReader(raw))
	}
	if err != nil || src == nil {
		return nil, errors.New("decode clipboard image failed")
	}
	return scaleImageToThumbRGBA(src, maxW, maxH), nil
}

// decodeSimpleBMP 解码 C++ ClipboardHistory 缓存的 24/32 位未压缩 BMP 图像。
func decodeSimpleBMP(raw []byte) (*image.RGBA, error) {
	if len(raw) < 54 || raw[0] != 'B' || raw[1] != 'M' {
		return nil, errors.New("not a bmp")
	}
	dataOffset := int(binary.LittleEndian.Uint32(raw[10:14]))
	dibSize := int(binary.LittleEndian.Uint32(raw[14:18]))
	if dibSize < 40 || dataOffset < 54 || dataOffset >= len(raw) {
		return nil, errors.New("unsupported bmp header")
	}
	w := int(int32(binary.LittleEndian.Uint32(raw[18:22])))
	hRaw := int(int32(binary.LittleEndian.Uint32(raw[22:26])))
	bpp := int(binary.LittleEndian.Uint16(raw[28:30]))
	compression := binary.LittleEndian.Uint32(raw[30:34])
	topDown := hRaw < 0
	h := hRaw
	if topDown {
		h = -h
	}
	if w <= 0 || h <= 0 || w > 8192 || h > 8192 || (bpp != 24 && bpp != 32) || (compression != 0 && compression != 3) {
		return nil, errors.New("unsupported bmp format")
	}
	bytesPerPixel := bpp / 8
	rowStride := ((w*bytesPerPixel + 3) / 4) * 4
	if dataOffset+rowStride*h > len(raw) {
		return nil, errors.New("truncated bmp payload")
	}
	dst := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		srcY := h - 1 - y
		if topDown {
			srcY = y
		}
		rowOff := dataOffset + srcY*rowStride
		for x := 0; x < w; x++ {
			off := rowOff + x*bytesPerPixel
			b := raw[off]
			g := raw[off+1]
			r := raw[off+2]
			a := uint8(255)
			if bytesPerPixel == 4 && raw[off+3] != 0 {
				a = raw[off+3]
			}
			dst.SetRGBA(x, y, color.RGBA{R: r, G: g, B: b, A: a})
		}
	}
	return dst, nil
}

func scaleImageToThumbRGBA(src image.Image, maxW, maxH int) *image.RGBA {
	bounds := src.Bounds()
	sw, sh := bounds.Dx(), bounds.Dy()
	if sw <= 0 || sh <= 0 {
		return nil
	}
	tw, th := sw, sh
	if tw > maxW {
		th = max(1, th*maxW/tw)
		tw = maxW
	}
	if th > maxH {
		tw = max(1, tw*maxH/th)
		th = maxH
	}
	dst := image.NewRGBA(image.Rect(0, 0, tw, th))
	for y := 0; y < th; y++ {
		sy := bounds.Min.Y + y*sh/th
		for x := 0; x < tw; x++ {
			sx := bounds.Min.X + x*sw/tw
			dst.Set(x, y, src.At(sx, sy))
		}
	}
	return dst
}

// isLongClipboardText 判断剪贴板文本是否超过单行预览阈值或包含多行内容，适合提供展开/折叠。
func isLongClipboardText(text string) bool {
	trimmed := strings.TrimSpace(text)
	if trimmed == "" {
		return false
	}
	if strings.ContainsAny(trimmed, "\r\n") {
		return true
	}
	return len([]rune(trimmed)) > 64
}

// wrapClipboardFullLines 将长文本按行宽折行，最多返回 maxLines 行用于展开卡片高度计算与逐行渲染。
func wrapClipboardFullLines(text string, textW float32, maxLines int) []string {
	if maxLines <= 0 {
		maxLines = 10
	}
	charsPerLine := max(18, int(textW/13.0))
	normalized := strings.ReplaceAll(strings.TrimSpace(text), "\r\n", "\n")
	rawLines := strings.Split(normalized, "\n")
	out := make([]string, 0, min(maxLines, len(rawLines)+2))
	for _, rl := range rawLines {
		runes := []rune(rl)
		if len(runes) == 0 {
			out = append(out, "")
			if len(out) >= maxLines {
				break
			}
			continue
		}
		for len(runes) > 0 {
			n := min(len(runes), charsPerLine)
			out = append(out, string(runes[:n]))
			runes = runes[n:]
			if len(out) >= maxLines {
				if len(runes) > 0 {
					last := []rune(out[len(out)-1])
					if len(last) > 1 {
						out[len(out)-1] = string(last[:len(last)-1]) + "…"
					}
				}
				return out
			}
		}
	}
	return out
}

func (a *App) isClipboardItemExpanded(id string) bool {
	if id == "" || a.clipExpanded60 == nil {
		return false
	}
	return a.clipExpanded60[id]
}

func (a *App) toggleClipboardItemExpanded(id string) bool {
	if id == "" {
		return false
	}
	if a.clipExpanded60 == nil {
		a.clipExpanded60 = make(map[string]bool)
	}
	next := !a.clipExpanded60[id]
	if next {
		a.clipExpanded60[id] = true
	} else {
		delete(a.clipExpanded60, id)
	}
	return next
}
