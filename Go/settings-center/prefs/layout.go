package prefs

import (
	"os"
)

// CenterLayout belongs only to the Go control center, outside schema 3.
// OverviewView/OverviewCards are the DotIsle 1.0 overview preferences: the
// card/scroll presentation and the ordered set of visible cards.
type CenterLayout struct {
	Sidebar         string          `json:"sidebar"`
	OverviewView    string          `json:"overviewView,omitempty"`
	OverviewCards   []string        `json:"overviewCards"`
	DisabledModules map[string]bool `json:"disabledModules,omitempty"`
}

func LoadCenterLayout(path string) (CenterLayout, error) {
	p := CenterLayout{Sidebar: "auto", OverviewView: "cards"}
	raw, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		ClearCorrupt(path)
		return p, nil
	}
	if err != nil {
		MarkCorrupt(path, "布局配置读取失败，原文件已保留："+err.Error())
		return p, err
	}
	if len(raw) > 4096 {
		reason := "布局配置过大，已保留原文件"
		MarkCorrupt(path, reason)
		return p, ErrPrefs(reason)
	}
	if _, err := UnmarshalJSONObject(raw, &p); err != nil {
		MarkCorrupt(path, "布局配置读取失败，原文件已保留："+err.Error())
		return CenterLayout{Sidebar: "auto", OverviewView: "cards"}, err
	}
	if p.Sidebar != "expanded" && p.Sidebar != "collapsed" {
		p.Sidebar = "auto"
	}
	if p.OverviewView != "scroll" {
		p.OverviewView = "cards"
	}
	ClearCorrupt(path)
	return p, nil
}

func SaveCenterLayout(path string, p CenterLayout) error { return atomicSave(path, p) }
