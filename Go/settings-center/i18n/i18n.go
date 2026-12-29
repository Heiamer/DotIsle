package i18n

import (
	"fmt"
	"strconv"
	"strings"
	"sync/atomic"
)

// Locale 表示 DotIsle 支持的界面语言标识。
type Locale string

const (
	LocaleZhCN Locale = "zh-CN"
	LocaleEnUS Locale = "en-US"
)

// Key 是构建期生成的强类型双语词典键。
type Key uint32

// Arg 表示命名占位符插值参数（对应词典中的 {name}）。
type Arg struct {
	Name  string
	Value string
}

// A 构造字符串命名占位符参数。
func A(name, value string) Arg {
	return Arg{Name: name, Value: value}
}

// AInt 构造整数命名占位符参数。
func AInt(name string, value int) Arg {
	return Arg{Name: name, Value: strconv.Itoa(value)}
}

var activeLocaleCode atomic.Int32 // 0 = zh-CN, 1 = en-US

// NormalizeLocale 将任意语言配置字符串归一化为支持的双语枚举。
// 缺失或非法值在配置边界统一回落为 zh-CN。
func NormalizeLocale(raw string) Locale {
	norm := strings.ToLower(strings.TrimSpace(strings.ReplaceAll(raw, "_", "-")))
	if norm == "en" || strings.HasPrefix(norm, "en-") {
		return LocaleEnUS
	}
	return LocaleZhCN
}

// ResolveLocale 优先采用显式配置的 Language，为空时回退系统语言，最终默认 zh-CN。
func ResolveLocale(configured, system string) Locale {
	if strings.TrimSpace(configured) != "" {
		return NormalizeLocale(configured)
	}
	if strings.TrimSpace(system) != "" {
		return NormalizeLocale(system)
	}
	return LocaleZhCN
}

// ActiveLocale 返回当前进程活动的界面语言（竞态安全）。
func ActiveLocale() Locale {
	if activeLocaleCode.Load() == 1 {
		return LocaleEnUS
	}
	return LocaleZhCN
}

// SetActiveLocale 更新当前进程活动的界面语言（竞态安全）。
func SetActiveLocale(loc Locale) {
	if NormalizeLocale(string(loc)) == LocaleEnUS {
		activeLocaleCode.Store(1)
		return
	}
	activeLocaleCode.Store(0)
}

// Text 按指定语言查询强类型词典文案；越界键将显式触发 panic 以阻断静默错漏。
func Text(loc Locale, key Key) string {
	idx := int(key)
	if idx < 0 || idx >= len(catalogZhCN) {
		panic(fmt.Sprintf("i18n: invalid key %d (max %d)", idx, len(catalogZhCN)-1))
	}
	if NormalizeLocale(string(loc)) == LocaleEnUS {
		return catalogEnUS[idx]
	}
	return catalogZhCN[idx]
}

// T 使用当前活动语言查询词典文案。
func T(key Key) string {
	return Text(ActiveLocale(), key)
}

// Format 按指定语言查询词典并执行命名占位符 {name} 替换。
func Format(loc Locale, key Key, args ...Arg) string {
	tmpl := Text(loc, key)
	if len(args) == 0 {
		return tmpl
	}
	pairs := make([]string, 0, len(args)*2)
	for _, a := range args {
		pairs = append(pairs, "{"+a.Name+"}", a.Value)
	}
	return strings.NewReplacer(pairs...).Replace(tmpl)
}

// F 使用当前活动语言查询词典并执行命名占位符替换。
func F(key Key, args ...Arg) string {
	return Format(ActiveLocale(), key, args...)
}

// KeyCount 返回词典总键数。
func KeyCount() int {
	return len(catalogZhCN)
}

// KeyName 返回键对应的语义名称（供单测与诊断使用）。
func KeyName(key Key) string {
	idx := int(key)
	if idx < 0 || idx >= len(catalogKeyNames) {
		return ""
	}
	return catalogKeyNames[idx]
}
