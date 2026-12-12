#include "host.h"
#include "media.h"
#include "renderer.h"
#include "system.h"
#include "displays.h"
#include "quick.h"
#include <dbt.h>
#include <filesystem>
#include <dxgi.h>
#include <d2d1.h>
#include <psapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <winrt/base.h>

namespace island {
using Clock = std::chrono::steady_clock;
static float elapsed(Clock::time_point start) {
    return std::chrono::duration<float>(Clock::now()-start).count();
}

static bool fullscreenOn(HWND window) {
    HWND foreground = GetForegroundWindow();
    if (!foreground || foreground==window || foreground==GetShellWindow() || IsIconic(foreground)) return false;
    wchar_t name[128]{};
    GetClassNameW(foreground,name,ARRAYSIZE(name));
    if (!wcscmp(name,L"Progman") || !wcscmp(name,L"WorkerW") || !wcscmp(name,L"Shell_TrayWnd")) return false;
    RECT rect{};
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTOPRIMARY),&info) || !GetClientRect(foreground,&rect)) return false;
    MapWindowPoints(foreground,nullptr,reinterpret_cast<POINT*>(&rect),2);
    auto monitor = info.rcMonitor;
    return rect.left<=monitor.left && rect.top<=monitor.top && rect.right>=monitor.right && rect.bottom>=monitor.bottom;
}

static void report(float cpu, float total, unsigned frames, float seconds) {
    PROCESS_MEMORY_COUNTERS_EX2 memory{};
    memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory));
    char line[256];
    sprintf_s(line,"[DotIsle] %.1f fps, mean submit %.3f ms, mean interval %.3f ms, private WS %.2f MiB, private bytes %.2f MiB\n",
        frames/seconds,frames ? cpu/frames : 0, frames ? total/frames : 0, memory.PrivateWorkingSetSize/1048576.0,memory.PrivateUsage/1048576.0);
    OutputDebugStringA(line);
    std::fputs(line,stdout);
    std::fflush(stdout);
}

struct BottomHint {
    HWND window{};
    Renderer renderer;
    std::shared_ptr<const Activity> displayed;
    UINT resolution = 0;

    void clear() {
        if (window) {
            ShowWindow(window,SW_HIDE);
            renderer.SuspendRenderer();
            DestroyWindow(window);
            window = nullptr;
        }
        displayed.reset();
    }

    ~BottomHint() { clear(); }

    void update(HWND anchor,UINT dpi,const std::shared_ptr<const Activity>& notice,const Renderer& mainRenderer) {
        if (!notice) { clear(); return; }
        if (resolution!=dpi) clear();
        if (displayed==notice) return;
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromWindow(anchor,MONITOR_DEFAULTTOPRIMARY),&monitor)) return;
        auto area = monitor.rcWork;
        int width = MulDiv(272,dpi,96), height = MulDiv(80,dpi,96);
        int left = area.left+(area.right-area.left-width)/2;
        int upper = area.bottom-height-MulDiv(40,dpi,96);
        if (!window) {
            window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT,
                L"STATIC",L"点屿 · 系统状态",WS_POPUP,left,upper,width,height,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            if (!window) return;
            resolution = dpi;
            renderer.ResumeRenderer(window,dpi,&mainRenderer);
        }
        Frame hint;
        hint.bottom = true;
        hint.activity = notice;
        hint.age = 8;
        hint.width = 240;
        hint.height = 44;
        hint.radius = 22;
        renderer.draw(hint);
        SetWindowPos(window,HWND_TOPMOST,left,upper,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        displayed = notice;
    }
};

struct Host {
    static constexpr UINT trayMessage = WM_APP+50;
    NOTIFYICONDATAW icon{};
    UINT trayCreated = RegisterWindowMessageW(L"TaskbarCreated");
    bool demoDual = false, hovering = false;
    bool dragging = false, positioning = false;
    POINT down{}, grab{};
    Volume volume;
    int wheel = 0;
    unsigned delivered = 0;
    HICON trayIcon{};
    HWND window{};
    Renderer renderer;
    BottomHint bottom;
    Settings settings;
    QuickDialog quick{settings};
    std::shared_ptr<Media>& media = settings.media;
    Frame frame;
    Spring width{250},height{42},radius{21};
    float candidate = 250;
    Clock::time_point candidateSince{};
    bool manual = false, dirty = true, reset = false, closing = false, opening = true;
    bool morphing = false, regionDual = false;
    UINT dpi = 96;
    Clock::time_point activity = Clock::now(), track = activity-std::chrono::seconds(2);
    Clock::time_point sampled = activity;
    Clock::time_point missing = activity;

    void preview() {
        auto request = settings.preview.exchange(nullptr);
        if (!request) return;
        std::wstring png;
        if ((renderer.active() || request->progress || request->layout) && !settings.fullscreen && !settings.locked && !manual) {
            Frame sample = frame;
            if (request->layout) { sample.activity = request->layout; sample.layoutPreview = true; sample.age = 8; }
            sample.dual = request->mode==1;
            sample.width = request->mode==2 ? 404.f : sample.dual ? 288.f : 250.f;
            sample.height = request->mode==2 ? 168.f : request->mini ? 14.f : 42.f;
            sample.radius = std::min(sample.height/2,request->radius);
            sample.previewGap = request->gap;
            sample.hover = sample.pressed = Control::none;
            sample.rippleAge = 2;
            try {
                if (request->mode!=2 && !request->progress) sample.width = renderer.compactWidth(sample);
                png = renderer.preview(sample,request->progress);
            }
            catch (HRESULT result) {
                if (result==D2DERR_RECREATE_TARGET || result==DXGI_ERROR_DEVICE_REMOVED || result==DXGI_ERROR_DEVICE_RESET) reset = true;
            } catch (...) {}
        }
        request->image.set_value(std::move(png));
    }

    void refreshActivity(bool animate) {
        auto next = settings.activity.load();
        if (!next) return;
        auto old = frame.activity;
        if (!old || old->id!=next->id || old->card!=next->card || old->panel!=next->panel) {
            if (GetCapture()==window) ReleaseCapture();
            frame.hover = frame.pressed = Control::none;
            animate = true;
        }
        frame.activity = next;
        frame.dual = next->hasSatellite() || (demoDual && next->satelliteEnabled && !next->mini && next->card==Card::music);
        if (!old || old->center!=next->center || old->topmost!=next->topmost || old->gap!=next->gap ||
            old->display!=next->display || old->floating!=next->floating || old->topFraction!=next->topFraction) position(false);
        if (animate) {
            activity = Clock::now();
            opening = settings.tier!=0;
        }
        dirty = true;
    }

    void trayMenu() {
        POINT cursor{};
        GetCursorPos(&cursor);
        auto menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu,MF_STRING,1,L"控制中心");
        AppendMenuW(menu,MF_STRING,2,frame.activity->enabled ? L"隐藏灵动岛" : L"显示灵动岛");
        AppendMenuW(menu,MF_STRING,3,L"切换活动");
        AppendMenuW(menu,MF_STRING,9,L"一句话提醒");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_STRING,4,L"开始番茄钟");
        AppendMenuW(menu,MF_STRING,5,L"开始秒表");
        AppendMenuW(menu,MF_STRING,6,L"倒计时 5 分钟");
        if (frame.activity->card==Card::timer) AppendMenuW(menu,MF_STRING,7,L"移除当前计时器");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_STRING,8,L"退出点屿");
        SetForegroundWindow(window);
        auto result = TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,cursor.x,cursor.y,0,window,nullptr);
        DestroyMenu(menu);
        PostMessageW(window,WM_NULL,0,0);
        switch (result) {
        case 1: settings.send(L"settings"); break;
        case 2: settings.send(L"toggleVisibility"); break;
        case 3: settings.send(L"islandCycle"); break;
        case 4: settings.send(L"timerCreate",L"pomodoro"); break;
        case 5: settings.send(L"timerCreate",L"stopwatch"); break;
        case 6: settings.send(L"timerCreate",L"countdown"); break;
        case 7: settings.send(L"delete",frame.activity->id,frame.activity->revision); break;
        case 8: closing = true; break;
        case 9: PostMessageW(window,Settings::quickOpen,0,0); break;
        }
    }

    void syncProgress() {
        if (!frame.live || frame.pressed==Control::seek) return;
        double extra = frame.playing ? std::min(0.12f,elapsed(sampled))*frame.live->rate : 0.;
        frame.wordFraction = static_cast<float>(std::clamp(frame.live->wordFraction+(frame.live->wordDuration>0 ? extra/frame.live->wordDuration : 0),0.,1.));
        frame.progress = frame.duration ? static_cast<float>(std::min(1.,(frame.live->position+extra)/frame.live->duration)) : 0.f;
    }

    void audio(int delta,bool toggle) {
        if (!media || settings.name.starts_with(L"LyricIsland.Settings.test.")) return;
        volume.apply(delta,toggle);
        frame.volume = volume.level;
        frame.muted = volume.muted;
        dirty = true;
    }

    void scroll(int delta) {
        wheel += delta;
        int steps = wheel/WHEEL_DELTA;
        wheel %= WHEEL_DELTA;
        if (!steps) return;
        if (frame.hover==Control::audio) audio(steps*2,false);
        else settings.send(L"islandCycle",L"",steps>0 ? -1 : 1);
    }

    void refreshMedia() {
        if (!media) return;
        auto current = media->latest.load();
        if (!current || current==frame.live) {
            SetEvent(settings.wake.value);
            return;
        }
        const auto& old = *frame.live;
        bool changed = current->key!=old.key;
        bool content = changed || current->title!=old.title || current->artist!=old.artist || current->line!=old.line || current->translation!=old.translation || current->nextLine!=old.nextLine ||
            current->artwork!=old.artwork || current->playing!=old.playing || current->canSeek!=old.canSeek ||
            current->duration!=old.duration || current->ready!=old.ready || current->failed!=old.failed;
        bool tick = static_cast<int>(current->position)!=static_cast<int>(old.position);
        bool highlighting = frame.activity->wordHighlight && (old.wordStart!=current->wordStart || old.wordEnd!=current->wordEnd || old.wordFraction!=current->wordFraction);
        if (changed) {
            if (GetCapture()==window) ReleaseCapture();
            if (!current->key.empty()) activity = track = Clock::now();
        }
        if (frame.pressed==Control::seek && !current->canSeek) ReleaseCapture();
        frame.live = current;
        settings.live.store(current);
        if (content) settings.send(L"refresh");
        frame.playing = current->playing;
        frame.duration = static_cast<float>(current->duration);
        sampled = Clock::now();
        if (frame.activity->card==Card::music && (content || (tick && settings.tier!=0) || highlighting)) dirty = true;
        if (content || tick) SetEvent(settings.wake.value);
    }

    void action(int id) {
        if (media && id>5) return;
        switch (id) {
        case 1:
            settings.tier = (settings.tier+1)%3;
            opening = settings.tier!=0;
            frame.hover = Control::none;
            break;
        case 2:
            if (media) return;
            settings.alternate = frame.alternate = !frame.alternate;
            settings.liked = frame.liked = false;
            settings.seconds = 0;
            frame.progress = 0;
            track = Clock::now();
            break;
        case 3: manual = !manual; settings.manual = manual; settings.send(L"refresh"); break;
        case 4:
            if (media) { settings.send(L"islandCycle"); return; }
            demoDual = !demoDual;
            refreshActivity(false);
            if (settings.tier==0) opening = frame.dual;
            break;
        case 5: closing = true; break;
        case 6: settings.playing = frame.playing = !frame.playing; break;
        case 7: settings.liked = frame.liked = !frame.liked; break;
        case 8: settings.muted = frame.muted = !frame.muted; break;
        default: return;
        }
        dirty = true;
        activity = Clock::now();
        SetEvent(settings.wake.value);
    }

    void pointer(UINT message, LPARAM param) {
        const float scale = dpi/96.f;
        const float xpos = GET_X_LPARAM(param)/scale - (canvasWidth-frame.width)/2;
        const float ypos = GET_Y_LPARAM(param)/scale - top;
        MusicLayout layout(frame.width,scale);
        const auto& card = *frame.activity;
        bool music = card.card==Card::music;
        auto hit = Control::surface;
        if (settings.tier==2 && frame.height>154) {
            if (!music) hit = ActivityLayout::hit(xpos,ypos,!card.primary.empty());
            else hit = card.panel ? panelHit(*card.panel,xpos,ypos) : layout.hit(xpos,ypos);
        }
        if (settings.tier==0 && frame.dual && frame.height==42 && Satellite::contains(frame.width,xpos,ypos)) hit = Control::cycle;
        if (music && media && hit!=Control::cycle && hit!=Control::settings && hit!=Control::translation && (hit==Control::like || (hit==Control::seek && !frame.live->canSeek) ||
            (hit!=Control::surface && frame.live->key.empty()))) hit = Control::none;
        if (message==WM_LBUTTONDOWN) {
            SetCapture(window);
            dragging = false;
            grab = down = {GET_X_LPARAM(param),GET_Y_LPARAM(param)};
            ClientToScreen(window,&down);
            frame.pressed = hit;
            dirty = true;
        }
        if (frame.pressed==Control::surface && GetCapture()==window && message!=WM_LBUTTONDOWN && card.card!=Card::notice) {
            POINT cursor{GET_X_LPARAM(param),GET_Y_LPARAM(param)};
            ClientToScreen(window,&cursor);
            float horizontal = (cursor.x-down.x)/scale, vertical = (cursor.y-down.y)/scale;
            if (card.floating && (dragging || std::hypot(horizontal,vertical)>6)) {
                dragging = true;
                if (message==WM_MOUSEMOVE) {
                    SetWindowPos(window,nullptr,cursor.x-grab.x,cursor.y-grab.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
                } else {
                    dragging = false;
                    ReleaseCapture();
                    settings.send(L"placement");
                }
                return;
            }
            if (card.swipe && std::abs(horizontal)>12 && std::abs(horizontal)>std::abs(vertical)*1.3f) {
                if (message==WM_LBUTTONUP) {
                    ReleaseCapture();
                    if (std::abs(horizontal)>=42) settings.send(L"islandCycle",{},horizontal<0 ? 1 : -1);
                }
                return;
            }
        }
        if (frame.hover != hit) {
            TRACKMOUSEEVENT trackMouse{sizeof(trackMouse),TME_LEAVE,window,0};
            TrackMouseEvent(&trackMouse);
            frame.hover = hit;
            if (hit==Control::audio) audio(0,false);
            dirty = true;
            if (message==WM_MOUSEMOVE && hit==Control::surface && card.hoverExpand && settings.tier==0 && frame.pressed==Control::none) {
                hovering = true;
                settings.send(L"expand");
            }
        }
        if (frame.pressed==Control::seek) {
            float left = card.panel ? card.panel->boxes[6].left+4 : layout.railLeft;
            float length = card.panel ? card.panel->boxes[6].width-8 : layout.railWidth;
            frame.progress = std::clamp((xpos-left)/std::max(length,1.f),0.f,1.f);
            if (!media) settings.seconds = static_cast<int>(std::round(frame.progress*frame.duration));
            dirty = true;
        }
        if (message!=WM_LBUTTONUP) return;
        auto pressed = frame.pressed;
        frame.pressed = Control::none;
        ReleaseCapture();
        dirty = true;
        if (pressed==Control::seek) {
            if (media) media->enqueue(pressed,*frame.live,frame.progress*frame.duration);
            SetEvent(settings.wake.value);
            return;
        }
        if (pressed!=hit) return;
        if (media && (hit==Control::previous || hit==Control::next || hit==Control::play)) {
            media->enqueue(hit,*frame.live);
            activity = Clock::now();
            return;
        }
        switch (hit) {
        case Control::translation: settings.send(L"translation"); break;
        case Control::settings: settings.send(L"settings"); break;
        case Control::cycle: settings.send(L"islandCycle"); break;
        case Control::primary: case Control::auxiliary:
            settings.send(hit==Control::primary ? card.primary : card.auxiliary,card.id,card.revision);
            break;
        case Control::like: action(7); break;
        case Control::previous: case Control::next: action(2); break;
        case Control::play: action(6); break;
        case Control::audio: if (media) audio(0,true); else action(8); break;
        case Control::surface:
            if (settings.tier!=0 || card.clickAnywhere || (!card.mini && xpos>=10 && xpos<=40 && ypos>=6 && ypos<=36)) action(1);
            break;
        default: break;
        }
    }

    void position(bool recreate = true) {
        if (positioning || dragging) return;
        auto list = displays();
        const auto& card = frame.activity;
        auto screen = resolveDisplay(list,card ? card->display : L"");
        if (!screen) return;
        auto bounds = placement(screen->area,screen->dpi,card && card->floating,card ? card->center : 0.5,
            card ? card->topFraction : 0.,card ? card->gap : 3.);
        positioning = true;
        SetWindowPos(window,!card || card->topmost ? HWND_TOPMOST : HWND_NOTOPMOST,bounds.left,bounds.top,
            bounds.right-bounds.left,bounds.bottom-bounds.top,SWP_NOACTIVATE);
        positioning = false;
        auto resolution = GetDpiForWindow(window);
        reset |= recreate || resolution!=dpi;
        dpi = resolution;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM key, LPARAM param) {
        auto host = reinterpret_cast<Host*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (host) {
            if (message==host->trayCreated && host->icon.hWnd) Shell_NotifyIconW(NIM_ADD,&host->icon);
            switch (message) {
            case Settings::quickOpen:
                if (!host->settings.locked && !host->settings.fullscreen && !host->manual) host->quick.open();
                return 0;
            case Settings::quickReady: host->quick.receive(); return 0;
            case Settings::previewMessage: host->preview(); return 0;
            case WM_POWERBROADCAST:
                if (key==PBT_APMRESUMEAUTOMATIC) host->settings.send(L"devicesReset");
                return TRUE;
            case Settings::deviceChanged: case WM_DEVICECHANGE:
                if (message==Settings::deviceChanged || key==DBT_DEVICEARRIVAL || key==DBT_DEVICEREMOVECOMPLETE || key==DBT_DEVNODES_CHANGED)
                    host->settings.send(L"devicesChanged");
                return TRUE;
            case Settings::changed: host->refreshActivity(key!=0); return 0;
            case WM_WTSSESSION_CHANGE:
                if (key==WTS_SESSION_LOCK || key==WTS_SESSION_UNLOCK) {
                    host->settings.locked = key==WTS_SESSION_LOCK;
                    host->settings.send(key==WTS_SESSION_LOCK ? L"lock" : L"unlock");
                }
                return 0;
            case trayMessage:
                if (param==WM_RBUTTONUP) host->trayMenu();
                if (param==WM_LBUTTONUP) host->settings.send(L"settings");
                return 0;
            case Media::changed: host->refreshMedia(); return 0;
            case WM_CLOSE: host->closing = true; return 0;
            case WM_DPICHANGED:
                if (host->dragging) {
                    auto rect = reinterpret_cast<RECT*>(param);
                    host->grab.x = MulDiv(host->grab.x,LOWORD(key),host->dpi);
                    host->grab.y = MulDiv(host->grab.y,LOWORD(key),host->dpi);
                    host->dpi = LOWORD(key);
                    host->reset = true;
                    SetWindowPos(hwnd,nullptr,rect->left,rect->top,rect->right-rect->left,rect->bottom-rect->top,SWP_NOZORDER|SWP_NOACTIVATE);
                } else host->position();
                host->settings.send(L"displays");
                return 0;
            case WM_DISPLAYCHANGE: case WM_SETTINGCHANGE:
                if (message==WM_DISPLAYCHANGE || key==SPI_SETWORKAREA) {
                    host->position();
                    host->settings.send(L"displays");
                }
                break;
            case WM_HOTKEY: host->action(static_cast<int>(key)); return 0;
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_MOUSEWHEEL: host->scroll(GET_WHEEL_DELTA_WPARAM(key)); return 0;
            case WM_RBUTTONUP:
                if (host->media || host->frame.activity->card!=Card::music) host->trayMenu();
                else host->action(2);
                return 0;
            case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEMOVE: host->pointer(message,param); return 0;
            case WM_MOUSELEAVE:
                host->frame.hover = Control::none;
                if (host->hovering) {
                    host->hovering = false;
                    host->settings.tier = 0;
                    host->opening = false;
                    host->activity = Clock::now();
                }
                host->dirty = true;
                return 0;
            case WM_CAPTURECHANGED:
                if (host->dragging) { host->dragging = false; host->position(false); }
                host->frame.pressed = Control::none; host->dirty = true; return 0;
            }
        }
        return DefWindowProcW(hwnd,message,key,param);
    }

    void updateInputRegion(bool moving) {
        constexpr int guard = 2;
        const float scale = dpi/96.f;
        const float span = moving ? canvasWidth : frame.width;
        const float depth = moving ? 168.f : frame.height;
        const float corner = moving ? 8.f : frame.radius;
        const int left = static_cast<int>(std::floor((canvasWidth-span)*0.5f*scale))-guard;
        const int right = static_cast<int>(std::ceil((canvasWidth+span)*0.5f*scale))+guard;
        const int upper = static_cast<int>(std::floor(top*scale))-guard;
        const int lower = static_cast<int>(std::ceil((top+depth)*scale))+guard;
        const int diameter = std::lround(corner*2*scale)+2*guard;
        auto region = CreateRoundRectRgn(left,upper,right+1,lower+1,diameter,diameter);
        if (region && !moving && frame.dual && frame.height==42) {
            float center = Satellite::center(span);
            int start = static_cast<int>(std::floor((center-Satellite::radius)*scale))-guard;
            int end = static_cast<int>(std::ceil((center+Satellite::radius)*scale))+guard;
            if (auto circle = CreateEllipticRgn(start,upper,end+1,lower+1)) {
                CombineRgn(region,region,circle,RGN_OR);
                DeleteObject(circle);
            }
        }
        if (region && !SetWindowRgn(window,region,FALSE)) DeleteObject(region);
        morphing = moving;
        regionDual = frame.dual;
    }

    void open(bool standalone) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = procedure;
        wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
        wc.lpszClassName = L"DotIsle.Core.Poc";
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) throw HRESULT_FROM_WIN32(GetLastError());
        window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            wc.lpszClassName,L"DotIsle POC",WS_POPUP,0,0,480,260,nullptr,nullptr,wc.hInstance,nullptr);
        if (!window) throw HRESULT_FROM_WIN32(GetLastError());
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        position();
        if (!settings.start(window,standalone)) { closing = true; return; }
        refreshActivity(false);
        WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
        if (!settings.name.starts_with(L"LyricIsland.Settings.test.")) {
            icon.cbSize = sizeof(icon);
            icon.uID = 1;
            icon.hWnd = window;
            icon.uFlags = NIF_MESSAGE|NIF_ICON|NIF_TIP;
            icon.uCallbackMessage = trayMessage;
            wchar_t path[32768]{};
            GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
            auto image = std::filesystem::path(path).parent_path()/L"Assets"/L"DotIsle-Tray.ico";
            trayIcon = static_cast<HICON>(LoadImageW(nullptr,image.c_str(),IMAGE_ICON,0,0,LR_LOADFROMFILE|LR_DEFAULTSIZE));
            icon.hIcon = trayIcon ? trayIcon : LoadIconW(nullptr,IDI_APPLICATION);
            wcscpy_s(icon.szTip,L"点屿 · DotIsle");
            Shell_NotifyIconW(NIM_ADD,&icon);
        }
        frame.live = settings.live.load();
        if (frame.live) {
            frame.playing = false;
            frame.progress = frame.duration = 0;
            media->start(window,settings);
        }
        for (int id=1; id<=5; ++id) {
            if (media && id==2) continue;
            if (!RegisterHotKey(window,id,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_F6+id))
                std::fprintf(stderr,"Hotkey Ctrl+Alt+F%d unavailable\n",id+6);
        }
        std::printf("pipe=%ls Ctrl+Alt+F7 tier, %sF9 suspend, F10 dual, F11 exit\n",settings.name.c_str(),media ? "live media, " : "F8 track, ");
        std::fflush(stdout);
    }

    ~Host() {
        quick.close();
        bottom.clear();
        if (settings.worker.joinable()) {
            SetEvent(settings.stop.value);
            settings.worker.join();
        }
        media.reset();
        renderer.SuspendRenderer();
        if (window) {
            if (icon.hWnd) Shell_NotifyIconW(NIM_DELETE,&icon);
            if (trayIcon) DestroyIcon(trayIcon);
            WTSUnRegisterSessionNotification(window);
            for (int id=1; id<=5; ++id) UnregisterHotKey(window,id);
            DestroyWindow(window);
            UnregisterClassW(L"DotIsle.Core.Poc",GetModuleHandleW(nullptr));
        }
    }

    void loop() {
        Handle timer(CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS));
        if (!timer.value) timer.value = CreateWaitableTimerExW(nullptr,nullptr,0,TIMER_ALL_ACCESS);
        if (!timer.value) throw HRESULT_FROM_WIN32(GetLastError());
        auto last = Clock::now(), sample = last, probe = last, next = last;
        float cpu = 0, total = 0;
        unsigned frames = 0, failures = 0;
        bool animate = true;
        bool mediaPaused = false;
        while (!closing) {
            MSG message{};
            while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if (message.message==WM_QUIT) closing = true;
                if (quick.translate(message)) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (closing) break;
            auto now = Clock::now();
            if (now>=probe || reset) {
                bool full = fullscreenOn(window);
                if (settings.fullscreen.exchange(full)!=full) {
                    std::fprintf(stderr,"Fullscreen: %d\n",static_cast<int>(full));
                    settings.send(L"refresh");
                    SetEvent(settings.wake.value);
                }
                bool monitor = media && !settings.name.starts_with(L"LyricIsland.Settings.test.") && frame.activity->enabled &&
                    settings.osdEnabled && !manual && !settings.locked && !full;
                if (monitor) {
                    int bits = (GetKeyState(VK_CAPITAL)&1) | ((GetKeyState(VK_NUMLOCK)&1)<<1);
                    int previous = settings.locks.exchange(bits);
                    if (previous>=0) {
                        if ((previous^bits)&1) settings.send(L"caps",bits&1 ? L"on" : L"off");
                        if ((previous^bits)&2) settings.send(L"num",bits&2 ? L"on" : L"off");
                    }
                } else settings.locks = -1;
                probe = now+std::chrono::milliseconds(200);
            }
            auto snapshot = frame.activity;
            const auto& card = *snapshot;
            bool suspended = manual || (settings.fullscreen && card.hideFullscreen) || settings.locked || !card.enabled;
            if (manual || settings.fullscreen || settings.locked) quick.close();
            if (reset || suspended || settings.fullscreen || !settings.osdEnabled) bottom.clear();
            else {
                try { bottom.update(window,dpi,settings.bottom.load(),renderer); }
                catch (...) { bottom.clear(); }
            }
            bool bottomShown = bottom.window && IsWindowVisible(bottom.window);
            if (settings.bottomVisible.exchange(bottomShown)!=bottomShown) SetEvent(settings.wake.value);
            bool quiet = media && card.card==Card::music && !card.keepVisible && frame.live->ready &&
                (frame.live->key.empty() || (!frame.playing && card.hidePaused));
            if (!quiet) missing = now;
            bool paused = suspended || (quiet && elapsed(missing)>3 && elapsed(activity)>3 && settings.tier==0);
            if (media && mediaPaused!=suspended) {
                mediaPaused = suspended;
                media->suspend(suspended);
            }
            if (reset || paused) {
                if (renderer.active()) {
                    if (paused || !dragging) {
                        if (GetCapture()==window) ReleaseCapture();
                        frame.hover = frame.pressed = Control::none;
                        ShowWindow(window,SW_HIDE);
                    }
                    renderer.SuspendRenderer();
                    settings.visible = false;
                    SetEvent(settings.wake.value);
                }
                reset = false;
            }
            if (!paused && (!renderer.active() || dirty || (animate && now>=next))) {
                try {
                    if (!renderer.active()) {
                        renderer.ResumeRenderer(window,dpi);
                        ++settings.generation;
                        last = now = Clock::now();
                        dirty = true;
                    }
                    const float frameInterval = std::chrono::duration<float>(now-last).count();
                    const float dt = frameInterval>0.25f ? 0.f : frameInterval;
                    last = now;
                    unsigned tier = card.card==Card::notice ? 1 : settings.tier.load();
                    float desired = renderer.compactWidth(frame);
                    float compact = settings.compactTarget.load();
                    bool pending = false;
                    if (desired!=candidate) {
                        candidate = desired;
                        candidateSince = now;
                    }
                    if (card.autoCompact && card.animation && frame.live && card.card==Card::music && !tier && settings.visible &&
                        (!frame.dual || compact<=376)) {
                        if (std::abs(desired-compact)*dpi/96<2) desired = compact;
                        else pending = now-candidateSince<std::chrono::milliseconds(desired<compact ? 300 : 80);
                    }
                    if (!pending) compact = desired;
                    settings.compactTarget = compact;
                    double destination = tier ? 404. : compact;
                    double depth = tier==2 ? 168. : tier==1 ? 92. : card.mini ? 14. : 42.;
                    double corner = tier ? std::min<double>(card.radius,depth/2) : depth/2;
                    if (!card.animation) {
                        width = Spring{destination};
                        height = Spring{depth};
                        radius = Spring{corner};
                    }
                    bool moving = width.step(destination,dt,opening,card.motion);
                    moving |= height.step(depth,dt,opening,card.motion);
                    moving |= radius.step(corner,dt,opening,card.motion);
                    frame.width = static_cast<float>(width.position);
                    settings.compactWidth = tier ? compact : frame.width;
                    frame.height = static_cast<float>(height.position);
                    frame.radius = std::min(frame.height*0.5f,static_cast<float>(radius.position));
                    frame.age = card.animation ? elapsed(activity) : 8.f;
                    frame.rippleAge = card.animation && card.card==Card::music ? elapsed(track) : 2.f;
                    syncProgress();
                    if (!media && frame.playing && frame.age<8 && frame.pressed!=Control::seek) {
                        frame.progress = std::min(1.f,frame.progress+dt/frame.duration);
                        settings.seconds = static_cast<int>(frame.progress*frame.duration);
                    }
                    if (moving!=morphing || frame.dual!=regionDual || !settings.visible || (!card.animation && dirty)) updateInputRegion(moving);
                    auto start = Clock::now();
                    renderer.draw(frame);
                    cpu += elapsed(start)*1000;
                    total += frameInterval*1000;
                    ++frames;
                    ++settings.frames;
                    failures = 0;
                    if (!settings.visible.exchange(true)) {
                        ShowWindow(window,SW_SHOWNOACTIVATE);
                        SetEvent(settings.wake.value);
                    }
                    if (card.delivery && delivered!=card.delivery && !settings.fullscreen && !settings.locked) {
                        delivered = card.delivery;
                        settings.send(L"delivered",card.id,delivered);
                    }
                    constexpr auto interval = std::chrono::nanoseconds(8333333);
                    if (dirty || now-next>=interval) next = now;
                    next += interval;
                    dirty = false;
                    bool karaoke = frame.live && frame.playing && card.card==Card::music && card.wordHighlight && card.animation &&
                        frame.height>=42 && frame.live->wordDuration>0 && frame.wordFraction<1 && elapsed(sampled)<0.12f;
                    animate = moving || pending || frame.age<8 || frame.rippleAge<0.820f || karaoke;
                } catch (HRESULT result) {
                    if (++failures>3 || (result!=D2DERR_RECREATE_TARGET && result!=DXGI_ERROR_DEVICE_REMOVED &&
                        result!=DXGI_ERROR_DEVICE_RESET && result!=DXGI_ERROR_DEVICE_HUNG)) throw;
                    reset = true;
                    continue;
                }
            }
            if (elapsed(sample)>=1) {
                report(cpu,total,frames,elapsed(sample));
                frames = 0;
                total = cpu = 0;
                sample = Clock::now();
            }
            bool paced = !paused && animate;
            if (paced) {
                LARGE_INTEGER due{};
                due.QuadPart = -std::max<INT64>(1,std::chrono::duration_cast<std::chrono::nanoseconds>(next-Clock::now()).count()/100);
                if (!SetWaitableTimer(timer.value,&due,0,nullptr,nullptr,FALSE)) throw HRESULT_FROM_WIN32(GetLastError());
            }
            if (MsgWaitForMultipleObjectsEx(paced ? 1 : 0,&timer.value,200,QS_ALLINPUT,MWMO_INPUTAVAILABLE)==WAIT_FAILED)
                throw HRESULT_FROM_WIN32(GetLastError());
        }
    }
};

int run(bool standalone) noexcept {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT init = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    HRESULT error = S_OK;
    try {
        check(init);
        Host host;
        host.open(standalone);
        host.loop();
    } catch (HRESULT result) { error = result; }
      catch (const winrt::hresult_error& exception) { error = exception.code(); }
      catch (...) { error = E_FAIL; }
    if (SUCCEEDED(init)) CoUninitialize();
    if (previous) SetThreadDpiAwarenessContext(previous);
    if (FAILED(error)) {
        char line[128];
        sprintf_s(line,"DotIsle POC failed: 0x%08lX\n",static_cast<unsigned long>(error));
        OutputDebugStringA(line);
        std::fputs(line,stderr);
        return 1;
    }
    return 0;
}
}
