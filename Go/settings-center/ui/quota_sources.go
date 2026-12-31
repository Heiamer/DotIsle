package ui

import (
	"context"
	"crypto/rand"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"
	"unsafe"

	"github.com/egoist/mygo/style"
	"github.com/egoist/mygo/ui"
	"golang.org/x/sys/windows"
)

type quotaSourcePanel struct {
	direct                                                             bool // 从来源页直接打开某一项，完成或返回时关闭
	cancel                                                             context.CancelFunc
	open, busy                                                         bool
	page, triggerPage                                                  int
	editingTrigger, editingProvider, trigger, suggestedAgent           string
	selected, mode, title, name, site, accessKey, secret, code, status string
	authKind                                                           string
	requiresDpapi, supportsLocalToggle, samplerImplemented             bool
}

// Cancel 幂等取消进行中的 AI 额度浏览器/Cookie 登录上下文并清空句柄。
func (v *quotaSourcePanel) Cancel() {
	if v == nil {
		return
	}
	if v.cancel != nil {
		cancel := v.cancel
		v.cancel = nil
		cancel()
	}
	v.busy = false
}

func (a *App) setQuotaLoginCancel(cancel context.CancelFunc) uint64 {
	if a == nil {
		return 0
	}
	a.quotaLoginMu.Lock()
	prev := a.quotaLoginCancel
	a.quotaLoginGen++
	gen := a.quotaLoginGen
	a.quotaLoginCancel = cancel
	a.quotaLoginMu.Unlock()
	if prev != nil {
		prev()
	}
	return gen
}

func (a *App) clearQuotaLoginCancel(gen uint64) {
	if a == nil {
		return
	}
	a.quotaLoginMu.Lock()
	if a.quotaLoginGen == gen {
		a.quotaLoginCancel = nil
	}
	a.quotaLoginMu.Unlock()
}

// CancelQuotaLogin 可在任意协程（包括宿主退出、ownerWatcher 与 WM_ENDSESSION 链路）
// 安全取消进行中的 AI 额度浏览器登录上下文，确保子浏览器进程终止并清理临时 Profile 目录。
func (a *App) CancelQuotaLogin() {
	if a == nil {
		return
	}
	a.quotaLoginMu.Lock()
	cancel := a.quotaLoginCancel
	a.quotaLoginCancel = nil
	a.quotaLoginMu.Unlock()
	if cancel != nil {
		cancel()
	}
}

func (v *quotaSourcePanel) resolvedCap(state map[string]any) quotaProviderCap {
	if v.authKind != "" || v.requiresDpapi || v.supportsLocalToggle || v.samplerImplemented {
		return quotaProviderCap{
			ID:                  v.selected,
			Name:                v.title,
			Mode:                v.mode,
			AuthKind:            v.authKind,
			RequiresDpapi:       v.requiresDpapi,
			SupportsLocalToggle: v.supportsLocalToggle,
			SamplerImplemented:  v.samplerImplemented,
		}
	}
	if cap, ok := quotaCatalogCap(state, v.selected); ok {
		return cap
	}
	return parseQuotaProviderCap(map[string]any{"id": v.selected, "name": v.title, "mode": v.mode})
}

var quotaAgentOptions = [...]struct{ id, name string }{
	{"", "不上岛"}, {"codex", "Codex"}, {"claude", "Claude"},
	{"zcode", "ZCode"}, {"cursor", "Cursor"}, {"dsh", "DeepSeek Harness"},
	{"antigravity", "Antigravity"}, {"opencode", "OpenCode"},
	{"grokbot", "Grok Bot"}, {"kimi", "Kimi Code"}, {"codeagent", "CodeAgent"}, {"commandcode", "Command Code"},
	{"workbuddy", "WorkBuddy"}, {"workbuddy-ai", "WorkBuddy AI"}, {"mimo", "Xiaomi MiMo"}, {"qoder", "Qoder"},
	{"qoder-cn", "Qoder CN"}, {"qwenwork", "QwenWork"}, {"qwenwork-cn", "千问办公"}, {"trae", "TRAE"},
	{"trae-cn", "TRAE CN"}, {"doubao", "豆包"}, {"dola", "Dola"},
}

func quotaAgentName(id string) string {
	for _, option := range quotaAgentOptions {
		if option.id == id {
			return option.name
		}
	}
	return quotaAgentOptions[0].name
}

func quotaAgentPage(id string) int {
	for i, option := range quotaAgentOptions {
		if option.id == id {
			return i / 8
		}
	}
	return 0
}

func quotaRelaySource(provider, mode string) bool { return mode == "relay" || provider == "openrouter" }

func quotaTriggerValue(id string) any {
	if id == "" {
		return nil
	}
	return id
}

func (a *App) quotaAgentPicker(x, y, w float32, paged bool) {
	v, p := &a.quotaSources, &a.Palette
	Label("上岛触发方式", x, y, 14, p.Scheme.OnSurface, true, w)
	Label("绑定后随指定 Agent 启动检测并上岛；选「不上岛」只定时检测。", x, y+23, 12, p.Scheme.OnSurfaceVariant, false, w)
	const gap = 8
	const columns = 4
	cell := (w - (columns-1)*gap) / columns
	const perPage = columns * 2
	options := quotaAgentOptions[:]
	if !paged {
		options = options[:perPage]
	}
	pages := (len(options) + perPage - 1) / perPage
	page := 0
	if paged {
		page = min(max(v.triggerPage, 0), pages-1)
	}
	for i, option := range options[page*perPage : min((page+1)*perPage, len(options))] {
		Button(p, "上岛触发："+option.name, x+float32(i%columns)*(cell+gap), y+48+40*float32(i/columns), cell, 34,
			option.name, "", v.trigger != option.id, !v.busy, func() { v.trigger = option.id; a.Refresh() })
	}
	if pages > 1 {
		IconButton(p, "上一页 Agent", x, y+132, 28, 28, "arrow_back", false, page > 0, func() { v.triggerPage--; a.Refresh() })
		Label(fmt.Sprintf("%d / %d", page+1, pages), x+38, y+137, 12, p.Scheme.OnSurfaceVariant, false, 42)
		IconButton(p, "下一页 Agent", x+83, y+132, 28, 28, "arrow_forward", false, page+1 < pages, func() { v.triggerPage++; a.Refresh() })
	}
}

func storeQuotaKey(dir, id, provider, site, token string) error {
	if dir == "" || len(id) != 32 || len(token) < 1 || len(token) > 8192 {
		return errors.New("额度凭据无效")
	}
	if _, err := hex.DecodeString(id); err != nil {
		return errors.New("额度来源 ID 无效")
	}
	for _, c := range token {
		if c <= 0x20 || c >= 0x7f {
			return errors.New("密钥含有无效字符")
		}
	}
	raw, err := json.Marshal(map[string]string{"provider": provider, "site": site, "token": token})
	if err != nil {
		return err
	}
	defer clear(raw)
	in := windows.DataBlob{Data: &raw[0], Size: uint32(len(raw))}
	var enc windows.DataBlob
	if err := windows.CryptProtectData(&in, nil, nil, 0, nil, 1, &enc); err != nil {
		return err
	}
	defer windows.LocalFree(windows.Handle(uintptr(unsafe.Pointer(enc.Data))))
	dir = filepath.Join(dir, "ai-quota")
	if err := os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	f, err := os.CreateTemp(dir, "key-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, wr := f.Write(unsafe.Slice(enc.Data, int(enc.Size)))
	closeErr := f.Close()
	if err := errors.Join(wr, closeErr); err != nil {
		return err
	}
	return os.Rename(f.Name(), filepath.Join(dir, id+".dpapi"))
}

func (a *App) addQuotaSource() {
	v := &a.quotaSources
	if v.busy || v.selected == "" {
		return
	}
	state, _ := a.quotaState60()
	cap := v.resolvedCap(state)
	if cap.SupportsLocalToggle {
		v.status = "该来源为内置本机检测，请直接开启本机开关。"
		a.Refresh()
		return
	}
	if !cap.SamplerImplemented {
		v.status = "该来源暂未完成原生转译，暂不支持添加。"
		a.Refresh()
		return
	}
	browser := cap.AuthKind == "browser"
	script := cap.AuthKind == "script"
	cloudAK := cap.AuthKind == "cloud-ak"
	requiresDpapi := cap.RequiresDpapi
	if requiresDpapi && !browser && !script && strings.TrimSpace(v.secret) == "" {
		v.status = "请填写额度 API 密钥。"
		a.Refresh()
		return
	}
	var bytes [16]byte
	if _, err := rand.Read(bytes[:]); err != nil {
		v.status = "无法创建额度来源。"
		a.Refresh()
		return
	}
	id, kind, site, title, secret := hex.EncodeToString(bytes[:]), v.selected, strings.TrimSpace(v.site), strings.TrimSpace(v.name), strings.TrimSpace(v.secret)
	if cap.Mode != "relay" && !script {
		site = ""
	}
	if cap.Mode == "relay" && site == "" {
		v.status = "请填写中转站地址。"
		a.Refresh()
		return
	}
	if script {
		var err error
		secret, err = packQuotaScript(v.code, site, secret)
		if err != nil {
			v.status = err.Error()
			a.Refresh()
			return
		}
	}
	if cloudAK {
		access := strings.TrimSpace(v.accessKey)
		if access == "" || strings.Contains(secret, ":") || strings.Contains(access, ":") {
			v.status = "请分别填写云访问密钥 ID 和密钥。"
			a.Refresh()
			return
		}
		secret = access + ":" + secret
	}
	trigger := v.trigger
	data := a.Data
	v.busy = true
	v.secret = ""
	v.accessKey = ""
	v.status = "正在保存来源…"
	var ctx context.Context
	var cancel context.CancelFunc
	var loginGen uint64
	if browser {
		ctx, cancel = context.WithTimeout(context.Background(), 10*time.Minute)
		v.cancel = cancel
		loginGen = a.setQuotaLoginCancel(cancel)
		v.status = "正在准备官网授权…"
	}
	a.startAsync(func() {
		status := "额度来源已添加。"
		ok := false
		wroteDpapi := false
		if browser {
			defer func() {
				a.clearQuotaLoginCancel(loginGen)
				cancel()
			}()
			var err error
			secret, err = quotaBrowserLogin(ctx, kind, func(address string) error {
				if ctx.Err() != nil {
					return ctx.Err()
				}
				if err := quotaOpenLogin(address); err != nil {
					return err
				}
				a.applyAsync(func() {
					if ctx.Err() == nil {
						v.status = "请在默认浏览器完成授权，授权结果会自动返回。"
					}
				})
				return nil
			}, func() {
				a.applyAsync(func() {
					if ctx.Err() == nil {
						v.status = "请在独立浏览器窗口登录；不会读取日常浏览器的登录。"
					}
				})
			})
			if ctx.Err() != nil {
				status = "官网授权已取消或超时。"
			} else if err != nil {
				status = err.Error()
			}
			// Disable cancellation once committing the source and DPAPI file.
			commitStatus := "正在保存来源…"
			if status != "额度来源已添加。" {
				commitStatus = status
			}
			a.applyAsync(func() { v.cancel = nil; v.status = commitStatus })
		}
		if status == "额度来源已添加。" && requiresDpapi {
			if secret == "" {
				status = "缺少有效凭据，无法保存来源。"
			} else if err := storeQuotaKey(data, id, kind, site, secret); err != nil {
				status = "无法加密并保存凭据，请检查密钥格式与数据目录。"
			} else {
				wroteDpapi = true
			}
		} else if status == "额度来源已添加。" && secret != "" {
			if err := storeQuotaKey(data, id, kind, site, secret); err != nil {
				status = "无法加密并保存凭据，请检查密钥格式与数据目录。"
			} else {
				wroteDpapi = true
			}
		}
		var addReply map[string]any
		var addErr error
		calledAdd := false
		if status == "额度来源已添加。" {
			request := map[string]any{"id": id, "provider": kind, "name": title, "site": site}
			if trigger != "" {
				request["agent"] = trigger
			}
			calledAdd = true
			addReply, addErr = a.requestIslandAsync("aiQuotaSourceAdd", request)
			if addErr != nil {
				status = "控制中心没有收到保存确认，请刷新后检查来源。"
				// 管道断开/超时同样属于未确认失败：已落盘的加密凭据必须一并清理，
				// 否则 ai-quota/ 目录会随每次失败重试积累孤儿 .dpapi 文件。
				if wroteDpapi {
					_ = os.Remove(filepath.Join(data, "ai-quota", id+".dpapi"))
				}
			} else if addReply["success"] != true {
				status = stateString(addReply, "额度来源保存失败。", "message")
				if wroteDpapi {
					_ = os.Remove(filepath.Join(data, "ai-quota", id+".dpapi"))
				}
			} else {
				ok = true
			}
		}
		a.applyAsync(func() {
			v.busy = false
			v.cancel = nil
			v.status = status
			if calledAdd {
				a.applyCommandReply("aiQuotaSourceAdd", addReply, addErr)
			}
			if ok {
				v.selected = ""
				v.mode = ""
				v.authKind = ""
				v.requiresDpapi = false
				v.supportsLocalToggle = false
				v.samplerImplemented = false
				v.trigger = ""
				v.name = ""
				v.site = ""
				v.code = ""
				a.pushToast(status)
				if v.direct {
					*v = quotaSourcePanel{}
				}
			}
			a.Refresh()
		})
	}, func(any) {
		v.busy = false
		v.cancel = nil
		v.status = "保存额度来源时发生内部异常，请重试"
		a.pushToast(v.status)
	})
}

func (a *App) quotaSourcesDialog() {
	v, p := &a.quotaSources, &a.Palette
	s := &p.Scheme
	state, _ := a.State["aiQuota"].(map[string]any)
	catalog, _ := state["catalog"].([]any)
	profiles, _ := state["profiles"].([]any)
	open := true
	dismiss := func() {
		if !v.busy {
			*v = quotaSourcePanel{}
			a.requestRebuild()
		}
	}
	const w float32 = 660
	h := float32(514)
	selectedCap := v.resolvedCap(state)
	if v.selected != "" && (selectedCap.AuthKind == "script" || quotaRelaySource(v.selected, selectedCap.Mode)) {
		h = 616
	} else if v.editingTrigger != "" {
		h = 402
	}
	// TODO(mygo 1.0): ui.DialogBase takes a signal in 1.0, not a pointer: keep open in a *ui.Signal and pass it
	dialogBaseCompat(&open, dismiss, func(backdrop, panel ui.Element) {
		// TODO(mygo 1.0): .Background is an attribute now: put s.Background(…) in the element's Style, given a signal or a function of the state
		backdrop.Style(style.Background(AlphaCol(0, .42)))
		// TODO(mygo 1.0): .Height is an attribute now: put s.Height(…) in the element's Style, given a signal or a function of the state
		// TODO(mygo 1.0): .Width is an attribute now: put s.Width(…) in the element's Style, given a signal or a function of the state
		panel.Style(style.Width(w)).Style(style.Height(h))
		overlayStyle(&panel, p)
		panel.Children(func() {
			Label("AI 额度来源", 24, 22, 21, s.OnSurface, true, w-110)
			IconButton(p, "关闭额度来源", w-67, 14, 44, 44, "close", false, !v.busy, dismiss)
			if v.editingTrigger != "" {
				Button(p, "返回来源列表", 24, 72, 116, 34, boolText(v.direct, "返回", "返回列表"), "", false, true, func() {
					v.editingTrigger, v.trigger = "", ""
					v.open = !v.direct
					a.Refresh()
				})
				quotaLogo(p.Dark, 24, 121, 26, v.editingProvider)
				Label(v.title, 60, 124, 17, s.OnSurface, true, w-276)
				if v.suggestedAgent != "" {
					Button(p, "跟随本渠道客户端", w-193, 111, 169, 34, "跟随本渠道客户端", "", false, a.Connected, func() {
						v.trigger = v.suggestedAgent
						v.triggerPage = quotaAgentPage(v.trigger)
						a.Refresh()
					})
				}
				a.quotaAgentPicker(24, 163, w-48, true)
				Button(p, "保存上岛触发方式", w-168, h-58, 144, 36, "保存上岛设置", "", true, a.Connected, func() {
					a.command("aiQuotaSourceTrigger", map[string]any{"id": v.editingTrigger, "agent": quotaTriggerValue(v.trigger)})
					v.editingTrigger, v.trigger = "", ""
					v.open = !v.direct
					a.Refresh()
				})
				return
			}
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if v.selected != "" {
				Button(p, "返回来源列表", 24, 72, 116, 34, boolText(v.direct, "返回", "返回列表"), "", false, !v.busy, func() {
					v.selected = ""
					v.mode = ""
					v.authKind = ""
					v.requiresDpapi = false
					v.supportsLocalToggle = false
					v.samplerImplemented = false
					v.trigger = ""
					v.secret = ""
					v.accessKey = ""
					v.code = ""
					v.status = ""
					v.open = !v.direct
					a.Refresh()
				})
				quotaLogo(p.Dark, 24, 121, 26, v.selected)
				Label(v.title, 60, 124, 17, s.OnSurface, true, w-84)
				if !selectedCap.SamplerImplemented && !selectedCap.SupportsLocalToggle {
					// 防御性门禁：无论从哪个入口预选，未完成原生转译的来源一律不渲染
					// 表单与提交按钮——addQuotaSource 必然拒绝，避免用户白填后失败。
					Label("该来源待原生转译，暂不支持添加。", 24, 168, 13, s.OnSurfaceVariant, false, w-48)
					Label(v.status, 24, h-52, 12, s.OnSurfaceVariant, false, w-48)
					return
				}
				if selectedCap.AuthKind == "script" {
					Label("只运行你信任的脚本；脚本只看指定接口的 JSON，不读取密钥。", 24, 153, 12, s.OnSurfaceVariant, false, w-48)
					const firstFieldY float32 = 175
					const fieldStep = dialogFieldHeight + 12
					const scriptLabelY = firstFieldY + 2*fieldStep + dialogFieldHeight + 12
					a.dialogFieldInput(p, 24, firstFieldY, w-48, "显示名（可选）", &v.name, 50, false, v.busy)
					a.dialogFieldInput(p, 24, firstFieldY+fieldStep, w-48, "指定 HTTPS JSON 地址（可选）", &v.site, 512, false, v.busy)
					a.dialogFieldInput(p, 24, firstFieldY+2*fieldStep, w-48, "仅发往该地址的 Bearer 密钥（可选）", &v.secret, 1024, true, v.busy)
					Label("JavaScript · fetchUsage(ctx)", 24, scriptLabelY, 13, s.OnSurface, true, w-48)
					codeSig := ui.NewSignal(v.code)
					ui.Effect(func() { v.code = codeSig.Get() })
					field := ui.TextArea(codeSig).Placeholder("async function fetchUsage(ctx) { … }").Style(style.Position(style.Absolute), style.Left(24), style.Top(scriptLabelY+22), style.Width(w-48), style.Height(88)).Label("自定义额度脚本")
					fieldStyle(&field, p)
					field.Disabled(v.busy)
					Label(v.status, 24, h-52, 12, s.OnSurfaceVariant, false, w-198)
					Button(p, "保存并运行额度脚本", w-160, h-58, 136, 36, "保存并运行", "", false, !v.busy, a.addQuotaSource)
					return
				}
				if !selectedCap.RequiresDpapi {
					Label("添加后读取 "+v.title+" 的本机登录或已保存的凭据。", 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				} else if selectedCap.AuthKind == "browser" {
					Label("在官网授权后读取额度。凭据由当前 Windows 用户加密保存。", 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				} else if selectedCap.AuthKind == "cloud-ak" {
					hint := "填写有权查询套餐与余额的云访问密钥，不是模型 API Key。"
					if v.selected == "aliyun-bss" {
						hint = "填写只读云访问密钥，不是模型 API Key；RAM 用户需授予 AliyunBSSReadOnlyAccess。"
					}
					Label(hint, 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				} else {
					Label("密钥由 Windows 用户级加密保存，不通过设置管道传输。", 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				}
				a.dialogField(p, 24, 186, w-48, "显示名（可选）", &v.name, 50)
				const secondFieldY = 186 + dialogFieldHeight + 12
				top := secondFieldY
				if selectedCap.Mode == "relay" {
					a.dialogField(p, 24, secondFieldY, w-48, "API 站点 · 使用 HTTPS，本机可用 HTTP", &v.site, 512)
					top = secondFieldY + dialogFieldHeight + 12
				}
				if selectedCap.RequiresDpapi && selectedCap.AuthKind != "browser" {
					label := "额度 API 密钥"
					if selectedCap.AuthKind == "cloud-ak" {
						a.dialogField(p, 24, secondFieldY, w-48, "云 Access Key ID", &v.accessKey, 256)
						label = "云 Secret Access Key（加密保存）"
						top = secondFieldY + dialogFieldHeight + 12
					}
					secretSig := ui.NewSignal(v.secret)
					ui.Effect(func() { v.secret = secretSig.Get() })
					field := ui.TextInput(secretSig).Placeholder(label).Password(true).Style(style.Position(style.Absolute), style.Left(24), style.Top(top), style.Width(w-48), style.Height(40)).Label(label)
					fieldStyle(&field, p)
					field.Disabled(v.busy)
				}
				if quotaRelaySource(v.selected, selectedCap.Mode) {
					a.quotaAgentPicker(24, 399, w-48, true)
				}
				Label(v.status, 24, h-52, 12, s.OnSurfaceVariant, false, w-198)
				if v.cancel != nil {
					Button(p, "取消官网授权", w-160, h-58, 136, 36, "取消授权", "", false, true, func() {
						if v.cancel != nil {
							v.cancel()
						}
					})
				} else {
					label := "添加来源"
					if selectedCap.AuthKind == "browser" {
						label = "前往官网授权"
					}
					Button(p, "添加此额度来源", w-160, h-58, 136, 36, label, "", false, !v.busy, a.addQuotaSource)
				}
				return
			}
			if v.status != "" {
				Label(v.status, 24, 61, 12, s.OnSurfaceVariant, false, w-48)
			} else {
				Label("全部来源目录 · 选择渠道配置；只读取已启用并授权的来源。", 24, 61, 12, s.OnSurfaceVariant, false, w-48)
			}
			type item struct {
				id, provider, title, kind, agent, suggested string
				configured                                  bool
				cap                                         quotaProviderCap
			}
			rows := make([]item, 0, len(profiles)+len(catalog))
			names := make(map[string]string, len(catalog))
			suggested := make(map[string]string, len(catalog))
			for _, raw := range catalog {
				row, _ := raw.(map[string]any)
				cap := parseQuotaProviderCap(row)
				names[cap.ID] = cap.Name
				suggested[cap.ID] = cap.SuggestedAgent
			}
			for _, raw := range profiles {
				row, _ := raw.(map[string]any)
				key := stateString(row, "", "provider")
				rows = append(rows, item{id: stateString(row, "", "id"), provider: key, title: stateString(row, names[key], "name"), kind: "saved", agent: stateString(row, "", "agent"), suggested: suggested[key], configured: true})
			}
			for _, raw := range catalog {
				row, _ := raw.(map[string]any)
				cap := parseQuotaProviderCap(row)
				kind := cap.Mode
				if cap.SupportsLocalToggle {
					kind = "local"
				} else if !cap.SamplerImplemented {
					kind = "pending"
				}
				rows = append(rows, item{id: cap.ID, provider: cap.ID, title: cap.Name, kind: kind, cap: cap})
			}
			const perPage = 7
			lastPage := max(len(rows)-1, 0) / perPage
			page := min(max(v.page, 0), lastPage)
			for i, entry := range rows[min(page*perPage, len(rows)):min((page+1)*perPage, len(rows))] {
				y := float32(102 + i*49)
				quotaLogo(p.Dark, 24, y+4, 27, entry.provider)
				if entry.configured {
					Label(entry.title, 61, y-1, 14, s.OnSurface, true, w-334)
					summary := "定时检测 · 不上岛"
					if entry.agent != "" {
						summary = quotaAgentName(entry.agent) + " · 启动时上岛"
					}
					Label(summary, 61, y+20, 12, s.OnSurfaceVariant, false, w-334)
				} else {
					Label(entry.title, 61, y+9, 14, s.OnSurface, true, w-231)
				}
				switch entry.kind {
				case "saved":
					{
						Button(p, "修改检测方式 "+entry.title, w-254, y, 110, 35, "检测方式", "", false, a.Connected, func() {
							v.editingTrigger, v.trigger, v.title = entry.id, entry.agent, entry.title
							v.editingProvider = entry.provider
							v.suggestedAgent = entry.suggested
							v.triggerPage = quotaAgentPage(v.trigger)
							a.Refresh()
						})
					}
					Button(p, "移除已配置来源 "+entry.title, w-136, y, 112, 35, "移除来源", "", false, a.Connected, func() { a.command("aiQuotaSourceRemove", map[string]any{"id": entry.id}) })
				case "local":
					Label("内置本机读取", w-144, y+9, 12, s.OnSurfaceVariant, false, 120)
				case "pending":
					Label("待原生转译", w-144, y+9, 12, s.OnSurfaceVariant, false, 120)
				default:
					Button(p, "配置 "+entry.title, w-136, y, 112, 35, "配置", "", false, a.Connected, func() {
						v.selected = entry.id
						v.trigger = ""
						v.triggerPage = 0
						v.mode = entry.cap.Mode
						v.authKind = entry.cap.AuthKind
						v.requiresDpapi = entry.cap.RequiresDpapi
						v.supportsLocalToggle = entry.cap.SupportsLocalToggle
						v.samplerImplemented = entry.cap.SamplerImplemented
						v.title = entry.title
						v.name = ""
						v.site = ""
						v.accessKey = ""
						v.secret = ""
						v.code = ""
						v.status = ""
						a.Refresh()
					})
				}
			}
			Label(fmt.Sprintf("第 %d / %d 页", page+1, lastPage+1), 24, h-46, 12, s.OnSurfaceVariant, false, 160)
			IconButton(p, "上一页额度来源", w-110, h-58, 36, 36, "arrow_back", false, page > 0, func() { v.page = page - 1; a.Refresh() })
			IconButton(p, "下一页额度来源", w-64, h-58, 36, 36, "arrow_forward", false, page < lastPage, func() { v.page = page + 1; a.Refresh() })
		})
	})
	if !open && !v.busy {
		*v = quotaSourcePanel{}
	}
}

func packQuotaScript(code, site, bearer string) (string, error) {
	if strings.TrimSpace(code) == "" || len(code) > 4096 || strings.ContainsRune(code, 0) {
		return "", errors.New("请输入 1–4096 字节的 JavaScript。")
	}
	if bearer != "" && (site == "" || !quotaLoginField(bearer, 1024)) {
		return "", errors.New("填写密钥时必须指定 HTTPS 地址。")
	}
	raw, err := json.Marshal(map[string]string{"code": code, "bearer": bearer})
	if err != nil {
		return "", errors.New("无法保存脚本。")
	}
	defer clear(raw)
	packed := base64.RawURLEncoding.EncodeToString(raw)
	if len(packed) > 8192 {
		return "", errors.New("脚本或密钥过长，请精简后重试。")
	}
	return packed, nil
}
