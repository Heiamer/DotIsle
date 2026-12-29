package ui

import (
	"context"
	"crypto/rand"
	"dotisle/settings/i18n"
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

func (a *App) setQuotaLoginCancel(cancel context.CancelFunc) {
	if a == nil {
		return
	}
	a.quotaLoginMu.Lock()
	prev := a.quotaLoginCancel
	a.quotaLoginCancel = cancel
	a.quotaLoginMu.Unlock()
	if prev != nil {
		prev()
	}
}

func (a *App) clearQuotaLoginCancel() {
	if a == nil {
		return
	}
	a.quotaLoginMu.Lock()
	a.quotaLoginCancel = nil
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
	{"", tr(i18n.KeyUiQuotaSources2109fee0)}, {"codex", "Codex"}, {"claude", "Claude"},
	{"zcode", "ZCode"}, {"cursor", "Cursor"}, {"dsh", "DeepSeek Harness"},
	{"antigravity", "Antigravity"}, {"opencode", "OpenCode"},
	{"grokbot", "Grok Bot"}, {"kimi", "Kimi Code"}, {"codeagent", "CodeAgent"}, {"commandcode", "Command Code"},
	{"workbuddy", "WorkBuddy"}, {"workbuddy-ai", "WorkBuddy AI"}, {"mimo", "Xiaomi MiMo"}, {"qoder", "Qoder"},
	{"qoder-cn", "Qoder CN"}, {"qwenwork", "QwenWork"}, {"qwenwork-cn", tr(i18n.KeyUiQuotaSourcesBd63c3a8)}, {"trae", "TRAE"},
	{"trae-cn", "TRAE CN"}, {"doubao", tr(i18n.KeyUiQuotaSources0e00b819)}, {"dola", "Dola"},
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
	Label(tr(i18n.KeyUiQuotaSources433531de), x, y, 14, p.Scheme.OnSurface, true, w)
	Label(tr(i18n.KeyUiQuotaSources8d899046), x, y+23, 12, p.Scheme.OnSurfaceVariant, false, w)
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
		Button(p, tr(i18n.KeyUiQuotaSources2a4dd356)+option.name, x+float32(i%columns)*(cell+gap), y+48+40*float32(i/columns), cell, 34,
			option.name, "", v.trigger != option.id, !v.busy, func() { v.trigger = option.id; a.Refresh() })
	}
	if pages > 1 {
		IconButton(p, tr(i18n.KeyUiQuotaSourcesD110a200), x, y+132, 28, 28, "arrow_back", false, page > 0, func() { v.triggerPage--; a.Refresh() })
		Label(fmt.Sprintf("%d / %d", page+1, pages), x+38, y+137, 12, p.Scheme.OnSurfaceVariant, false, 42)
		IconButton(p, tr(i18n.KeyUiQuotaSourcesAfaecec5), x+83, y+132, 28, 28, "arrow_forward", false, page+1 < pages, func() { v.triggerPage++; a.Refresh() })
	}
}

func storeQuotaKey(dir, id, provider, site, token string) error {
	if dir == "" || len(id) != 32 || len(token) < 1 || len(token) > 8192 {
		return errors.New(tr(i18n.KeyUiQuotaSourcesC958fa33))
	}
	if _, err := hex.DecodeString(id); err != nil {
		return errors.New(tr(i18n.KeyUiQuotaSources03e24e62))
	}
	for _, c := range token {
		if c <= 0x20 || c >= 0x7f {
			return errors.New(tr(i18n.KeyUiQuotaSources3cafc1c9))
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
		v.status = tr(i18n.KeyUiQuotaSources5fae9047)
		a.Refresh()
		return
	}
	if !cap.SamplerImplemented {
		v.status = tr(i18n.KeyUiQuotaSources8f793319)
		a.Refresh()
		return
	}
	browser := cap.AuthKind == "browser"
	script := cap.AuthKind == "script"
	cloudAK := cap.AuthKind == "cloud-ak"
	requiresDpapi := cap.RequiresDpapi
	if requiresDpapi && !browser && !script && strings.TrimSpace(v.secret) == "" {
		v.status = tr(i18n.KeyUiQuotaSources40c72841)
		a.Refresh()
		return
	}
	var bytes [16]byte
	if _, err := rand.Read(bytes[:]); err != nil {
		v.status = tr(i18n.KeyUiQuotaSourcesEde782a7)
		a.Refresh()
		return
	}
	id, kind, site, title, secret := hex.EncodeToString(bytes[:]), v.selected, strings.TrimSpace(v.site), strings.TrimSpace(v.name), strings.TrimSpace(v.secret)
	if cap.Mode != "relay" && !script {
		site = ""
	}
	if cap.Mode == "relay" && site == "" {
		v.status = tr(i18n.KeyUiQuotaSourcesE650aeaa)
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
			v.status = tr(i18n.KeyUiQuotaSources3c05b364)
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
	v.status = tr(i18n.KeyUiQuotaSourcesBb56228f)
	var ctx context.Context
	var cancel context.CancelFunc
	if browser {
		ctx, cancel = context.WithTimeout(context.Background(), 10*time.Minute)
		v.cancel = cancel
		a.setQuotaLoginCancel(cancel)
		v.status = tr(i18n.KeyUiQuotaSources9946c00f)
	}
	a.startAsync(func() {
		status := tr(i18n.KeyUiQuotaSources3e55ea22)
		ok := false
		wroteDpapi := false
		if browser {
			defer func() {
				a.clearQuotaLoginCancel()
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
						v.status = tr(i18n.KeyUiQuotaSources4ca46f92)
					}
				})
				return nil
			}, func() {
				a.applyAsync(func() {
					if ctx.Err() == nil {
						v.status = tr(i18n.KeyUiQuotaSourcesC6be3f56)
					}
				})
			})
			if ctx.Err() != nil {
				status = tr(i18n.KeyUiQuotaSourcesE78ac89b)
			} else if err != nil {
				status = err.Error()
			}
			// Disable cancellation once committing the source and DPAPI file.
			commitStatus := tr(i18n.KeyUiQuotaSourcesBb56228f)
			if status != tr(i18n.KeyUiQuotaSources3e55ea22) {
				commitStatus = status
			}
			a.applyAsync(func() { v.cancel = nil; v.status = commitStatus })
		}
		if status == tr(i18n.KeyUiQuotaSources3e55ea22) && requiresDpapi {
			if secret == "" {
				status = tr(i18n.KeyUiQuotaSources50dc695e)
			} else if err := storeQuotaKey(data, id, kind, site, secret); err != nil {
				status = tr(i18n.KeyUiQuotaSources3e1ea856)
			} else {
				wroteDpapi = true
			}
		} else if status == tr(i18n.KeyUiQuotaSources3e55ea22) && secret != "" {
			if err := storeQuotaKey(data, id, kind, site, secret); err != nil {
				status = tr(i18n.KeyUiQuotaSources3e1ea856)
			} else {
				wroteDpapi = true
			}
		}
		var addReply map[string]any
		var addErr error
		calledAdd := false
		if status == tr(i18n.KeyUiQuotaSources3e55ea22) {
			request := map[string]any{"id": id, "provider": kind, "name": title, "site": site}
			if trigger != "" {
				request["agent"] = trigger
			}
			calledAdd = true
			addReply, addErr = a.requestIslandAsync("aiQuotaSourceAdd", request)
			if addErr != nil {
				status = tr(i18n.KeyUiQuotaSourcesD22387d9)
				// 管道断开/超时同样属于未确认失败：已落盘的加密凭据必须一并清理，
				// 否则 ai-quota/ 目录会随每次失败重试积累孤儿 .dpapi 文件。
				if wroteDpapi {
					_ = os.Remove(filepath.Join(data, "ai-quota", id+".dpapi"))
				}
			} else if addReply["success"] != true {
				status = stateString(addReply, tr(i18n.KeyUiQuotaSourcesFd04c2bf), "message")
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
			}
			a.Refresh()
		})
	}, func(any) {
		v.busy = false
		v.cancel = nil
		v.status = tr(i18n.KeyUiQuotaSources0f6424e2)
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
			Label(tr(i18n.KeyUiQuotaSourcesD38a9b4c), 24, 22, 21, s.OnSurface, true, w-110)
			IconButton(p, tr(i18n.KeyUiQuotaSources104f9dce), w-67, 14, 44, 44, "close", false, !v.busy, dismiss)
			if v.editingTrigger != "" {
				Button(p, tr(i18n.KeyUiQuotaSourcesA1a18920), 24, 72, 116, 34, tr(i18n.KeyUiQuotaSources53505b1f), "", false, true, func() {
					v.editingTrigger, v.trigger = "", ""
					a.Refresh()
				})
				quotaLogo(p.Dark, 24, 121, 26, v.editingProvider)
				Label(v.title, 60, 124, 17, s.OnSurface, true, w-276)
				if v.suggestedAgent != "" {
					Button(p, tr(i18n.KeyUiQuotaSources88e8417d), w-193, 111, 169, 34, tr(i18n.KeyUiQuotaSources88e8417d), "", false, a.Connected, func() {
						v.trigger = v.suggestedAgent
						v.triggerPage = quotaAgentPage(v.trigger)
						a.Refresh()
					})
				}
				a.quotaAgentPicker(24, 163, w-48, true)
				Button(p, tr(i18n.KeyUiQuotaSourcesF647d26b), w-168, h-58, 144, 36, tr(i18n.KeyUiQuotaSourcesA01ab676), "", true, a.Connected, func() {
					a.command("aiQuotaSourceTrigger", map[string]any{"id": v.editingTrigger, "agent": quotaTriggerValue(v.trigger)})
					v.editingTrigger, v.trigger = "", ""
					a.Refresh()
				})
				return
			}
			// TODO(mygo 1.0): this if runs once, as the view is made: if it depends on state, use ui.Show, ui.For or ui.Dynamic
			if v.selected != "" {
				Button(p, tr(i18n.KeyUiQuotaSourcesA1a18920), 24, 72, 116, 34, tr(i18n.KeyUiQuotaSources53505b1f), "", false, !v.busy, func() {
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
					a.Refresh()
				})
				quotaLogo(p.Dark, 24, 121, 26, v.selected)
				Label(v.title, 60, 124, 17, s.OnSurface, true, w-84)
				if !selectedCap.SamplerImplemented && !selectedCap.SupportsLocalToggle {
					// 防御性门禁：无论从哪个入口预选，未完成原生转译的来源一律不渲染
					// 表单与提交按钮——addQuotaSource 必然拒绝，避免用户白填后失败。
					Label(tr(i18n.KeyUiQuotaSourcesAcf5d408), 24, 168, 13, s.OnSurfaceVariant, false, w-48)
					Label(v.status, 24, h-52, 12, s.OnSurfaceVariant, false, w-48)
					return
				}
				if selectedCap.AuthKind == "script" {
					Label(tr(i18n.KeyUiQuotaSourcesB3edcb3b), 24, 153, 12, s.OnSurfaceVariant, false, w-48)
					const firstFieldY float32 = 175
					const fieldStep = dialogFieldHeight + 12
					const scriptLabelY = firstFieldY + 2*fieldStep + dialogFieldHeight + 12
					a.dialogFieldInput(p, 24, firstFieldY, w-48, tr(i18n.KeyUiQuotaSources5c87b314), &v.name, 50, false, v.busy)
					a.dialogFieldInput(p, 24, firstFieldY+fieldStep, w-48, tr(i18n.KeyUiQuotaSources6cdc3aec), &v.site, 512, false, v.busy)
					a.dialogFieldInput(p, 24, firstFieldY+2*fieldStep, w-48, tr(i18n.KeyUiQuotaSourcesCb4c94e4), &v.secret, 1024, true, v.busy)
					Label("JavaScript · fetchUsage(ctx)", 24, scriptLabelY, 13, s.OnSurface, true, w-48)
					codeSig := ui.NewSignal(v.code)
					ui.Effect(func() { v.code = codeSig.Get() })
					field := ui.TextArea(codeSig).Placeholder("async function fetchUsage(ctx) { … }").Style(style.Position(style.Absolute), style.Left(24), style.Top(scriptLabelY+22), style.Width(w-48), style.Height(88)).Label(tr(i18n.KeyUiQuotaSources6530123b))
					fieldStyle(&field, p)
					field.Disabled(v.busy)
					Label(v.status, 24, h-52, 12, s.OnSurfaceVariant, false, w-198)
					Button(p, tr(i18n.KeyUiQuotaSourcesC987e409), w-160, h-58, 136, 36, tr(i18n.KeyUiQuotaSources3453cee8), "", false, !v.busy, a.addQuotaSource)
					return
				}
				if !selectedCap.RequiresDpapi {
					Label(tr(i18n.KeyUiQuotaSourcesCac1ed27)+v.title+tr(i18n.KeyUiQuotaSources632ba7a0), 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				} else if selectedCap.AuthKind == "browser" {
					Label(tr(i18n.KeyUiQuotaSources4c4cc939), 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				} else if selectedCap.AuthKind == "cloud-ak" {
					hint := tr(i18n.KeyUiQuotaSources8689b490)
					if v.selected == "aliyun-bss" {
						hint = tr(i18n.KeyUiQuotaSources2860b348)
					}
					Label(hint, 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				} else {
					Label(tr(i18n.KeyUiQuotaSourcesF100ed42), 24, 157, 12, s.OnSurfaceVariant, false, w-48)
				}
				a.dialogField(p, 24, 186, w-48, tr(i18n.KeyUiQuotaSources5c87b314), &v.name, 50)
				const secondFieldY = 186 + dialogFieldHeight + 12
				top := secondFieldY
				if selectedCap.Mode == "relay" {
					a.dialogField(p, 24, secondFieldY, w-48, tr(i18n.KeyUiQuotaSources5a6b1879), &v.site, 512)
					top = secondFieldY + dialogFieldHeight + 12
				}
				if selectedCap.RequiresDpapi && selectedCap.AuthKind != "browser" {
					label := tr(i18n.KeyUiQuotaSourcesC06e0243)
					if selectedCap.AuthKind == "cloud-ak" {
						a.dialogField(p, 24, secondFieldY, w-48, tr(i18n.KeyUiQuotaSources782f1156), &v.accessKey, 256)
						label = tr(i18n.KeyUiQuotaSources78642fcc)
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
					Button(p, tr(i18n.KeyUiQuotaSources36663bb5), w-160, h-58, 136, 36, tr(i18n.KeyUiQuotaSourcesE09af564), "", false, true, func() {
						if v.cancel != nil {
							v.cancel()
						}
					})
				} else {
					label := tr(i18n.KeyUiCoui201fb2e289)
					if selectedCap.AuthKind == "browser" {
						label = tr(i18n.KeyUiQuotaSources69954044)
					}
					Button(p, tr(i18n.KeyUiQuotaSourcesB925484f), w-160, h-58, 136, 36, label, "", false, !v.busy, a.addQuotaSource)
				}
				return
			}
			if v.status != "" {
				Label(v.status, 24, 61, 12, s.OnSurfaceVariant, false, w-48)
			} else {
				Label(tr(i18n.KeyUiQuotaSourcesAe629aec), 24, 61, 12, s.OnSurfaceVariant, false, w-48)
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
					summary := tr(i18n.KeyUiQuotaSourcesB99c09ef)
					if entry.agent != "" {
						summary = quotaAgentName(entry.agent) + tr(i18n.KeyUiQuotaSources2fec8d78)
					}
					Label(summary, 61, y+20, 12, s.OnSurfaceVariant, false, w-334)
				} else {
					Label(entry.title, 61, y+9, 14, s.OnSurface, true, w-231)
				}
				switch entry.kind {
				case "saved":
					{
						Button(p, tr(i18n.KeyUiQuotaSourcesA7d7c0f5)+entry.title, w-254, y, 110, 35, tr(i18n.KeyUiQuotaSources6235a23c), "", false, a.Connected, func() {
							v.editingTrigger, v.trigger, v.title = entry.id, entry.agent, entry.title
							v.editingProvider = entry.provider
							v.suggestedAgent = entry.suggested
							v.triggerPage = quotaAgentPage(v.trigger)
							a.Refresh()
						})
					}
					Button(p, tr(i18n.KeyUiQuotaSourcesE8b09d21)+entry.title, w-136, y, 112, 35, tr(i18n.KeyUiQuotaSourcesDea922bc), "", false, a.Connected, func() { a.command("aiQuotaSourceRemove", map[string]any{"id": entry.id}) })
				case "local":
					Label(tr(i18n.KeyUiQuotaSources8f09403f), w-144, y+9, 12, s.OnSurfaceVariant, false, 120)
				case "pending":
					Label(tr(i18n.KeyUiQuotaSourcesA4e4d2ee), w-144, y+9, 12, s.OnSurfaceVariant, false, 120)
				default:
					Button(p, tr(i18n.KeyUiQuotaSourcesEf01cc2c)+entry.title, w-136, y, 112, 35, tr(i18n.KeyUiModulesHubD7d7ce79), "", false, a.Connected, func() {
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
			Label(fmt.Sprintf(tr(i18n.KeyUiQuotaSources8e6ec249), page+1, lastPage+1), 24, h-46, 12, s.OnSurfaceVariant, false, 160)
			IconButton(p, tr(i18n.KeyUiQuotaSources54c3c078), w-110, h-58, 36, 36, "arrow_back", false, page > 0, func() { v.page = page - 1; a.Refresh() })
			IconButton(p, tr(i18n.KeyUiQuotaSources95bc1bcd), w-64, h-58, 36, 36, "arrow_forward", false, page < lastPage, func() { v.page = page + 1; a.Refresh() })
		})
	})
	if !open && !v.busy {
		*v = quotaSourcePanel{}
	}
}

func packQuotaScript(code, site, bearer string) (string, error) {
	if strings.TrimSpace(code) == "" || len(code) > 4096 || strings.ContainsRune(code, 0) {
		return "", errors.New(tr(i18n.KeyUiQuotaSources679467e3))
	}
	if bearer != "" && (site == "" || !quotaLoginField(bearer, 1024)) {
		return "", errors.New(tr(i18n.KeyUiQuotaSources5392dc17))
	}
	raw, err := json.Marshal(map[string]string{"code": code, "bearer": bearer})
	if err != nil {
		return "", errors.New(tr(i18n.KeyUiQuotaSources1c735603))
	}
	defer clear(raw)
	packed := base64.RawURLEncoding.EncodeToString(raw)
	if len(packed) > 8192 {
		return "", errors.New(tr(i18n.KeyUiQuotaSources74529743))
	}
	return packed, nil
}
