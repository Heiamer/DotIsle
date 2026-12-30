// DotIsle control center, MyGo Native UI front-end (formal instruction: native UI
// only, no WebView). The Go layer renders and routes; every semantic goes through
// the island's settings pipe or the local JSON stores, exactly like the Rust UI.
package main

import (
	"errors"
	"flag"
	"fmt"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"runtime/debug"
	"strings"
	"sync/atomic"
	"time"

	"dotisle/settings/consent"
	"dotisle/settings/desktop"
	"dotisle/settings/diagnostics"
	"dotisle/settings/island"
	"dotisle/settings/localapi"
	"dotisle/settings/lyrics"
	"dotisle/settings/prefs"
	"dotisle/settings/ui"
	"github.com/egoist/mygo"
)

// tuneGC keeps the resident process small: its live heap is a few megabytes, but
// the default GOGC=100 keeps a target of twice that plus the churn of a frame
// build every 90 ms while music plays. A lower percentage pulls the target close
// to live data, and the soft limit only bites on a pathological page; the runtime
// still exceeds it rather than fail an allocation.
func openCrashBundleDirectory(bundlePath string) error {
	clean := filepath.Clean(strings.TrimSpace(bundlePath))
	if clean == "" || clean == "." {
		return errors.New("诊断包路径为空")
	}
	if info, err := os.Stat(clean); err == nil && !info.IsDir() {
		return exec.Command("explorer.exe", "/select,"+clean).Start()
	}
	parent := filepath.Dir(clean)
	if info, err := os.Stat(parent); err == nil && info.IsDir() {
		return exec.Command("explorer.exe", parent).Start()
	}
	return fmt.Errorf("诊断包目录不存在：%s", parent)
}

func tuneGC() {
	debug.SetGCPercent(50)
	debug.SetMemoryLimit(96 << 20)
}

func main() {
	if len(os.Args) == 2 && os.Args[1] == "--lyrics-worker" {
		if lyrics.Serve(os.Stdin, os.Stdout) != nil {
			os.Exit(1)
		}
		return
	}
	tuneGC()
	dataFlag := flag.String("data-dir", "", "island data directory")
	warm := flag.Bool("warm", false, "start desktop widgets without showing the center")
	widgetHost := flag.Bool(desktop.HostFlag, false, "run the desktop widget renderer")
	verify := flag.String("verify", "", "capture the packaged control center and desktop renderer")
	health := flag.String("module-health", "", "check embedded renderer and theme interfaces")
	checkRenderer := flag.Bool("check-renderer-build", false, "require the production MyGo hardware renderer patch")
	flag.Parse()
	if *widgetHost {
		if err := desktop.RunHost(island.DataDir(*dataFlag)); err != nil {
			log.Print(err)
			os.Exit(1)
		}
		return
	}
	startupMark("main")
	if *checkRenderer {
		if !ui.HasHardwareRenderer() {
			log.Print("missing production MyGo renderer patch")
			os.Exit(1)
		}
		os.Stdout.WriteString("DOTISLE_HARDWARE_RENDERER=1\n")
		return
	}
	if *verify != "" || *health != "" {
		output := *health
		if *verify != "" {
			output = *verify
		}
		if err := verifyCenter(output, *verify != ""); err != nil {
			log.Print(err)
			os.Exit(1)
		}
		return
	}

	data := island.DataDir(*dataFlag)
	if !acquireSingleInstance(data) {
		// A center for this data directory is already resident: raise it instead of
		// leaving the user with a click that appears to do nothing.
		signalCenterShow(data)
		return
	}
	if !consent.Ensure(data) {
		return
	}
	prefsPath, _, _ := prefs.Paths(data)
	p, startupRec, err := prefs.LoadWithRecovery(prefsPath)
	var startupRecErr error
	var prefsLoadErr error
	prefsReadOnly := false
	if err != nil {
		log.Printf("preferences: %v", err)
		prefsLoadErr = err
		prefsReadOnly = prefs.IsCorrupt(prefsPath)
		if startupRec.HadPendingTransaction && !startupRec.Recovered {
			startupRecErr = err
		}
		if p.Schema == 0 {
			p = prefs.Default()
		}
	}

	app := &ui.App{
		Prefs:              p,
		PrefsReadOnly:      prefsReadOnly,
		PrefsLoadErr:       prefsLoadErr,
		Data:               data,
		StartupRecovery:    startupRec,
		StartupRecoveryErr: startupRecErr,
		ConnTracker:        diagnostics.NewConnStatusTracker(),
		ErrorRing:          diagnostics.NewErrorRingBuffer(64),
		Shell60:            true,
		Page:               ui.PageHome,
		SettingsTab:        ui.TabRoot,
		EnableCityPrompt:   true,
	}
	app.InitScrollStates()
	if prefsLoadErr != nil {
		app.RecordRuntimeError(diagnostics.CategoryPrefs, "PREFS_STARTUP_LOAD_FAILED", prefsLoadErr.Error(), "startup")
	}
	app.SyncPrefsDiagnostics()
	app.LoadStartupSettings()
	defer app.CancelQuotaLogin()
	defer app.StopMail()

	host := desktop.New(data)
	defer host.Stop()
	pumpCtrl := island.NewPumpControl(!*warm)
	defer pumpCtrl.Close()
	app.OnLaunchCore = func() error {
		return island.LaunchCore(data)
	}
	app.OnReconnect = pumpCtrl.Wake
	app.OnResetCrashCircuit = func() error {
		return pumpCtrl.ResetCircuit()
	}
	app.OnOpenCrashBundleDir = openCrashBundleDirectory
	center := &centerWindow{
		app:          app,
		released:     *warm,
		onVisibility: pumpCtrl.SetWindowVisible,
	}
	center.SetAllowIdleExit(os.Getenv("DOTISLE_CENTER_IDLE_EXIT") == "1")
	apiLifecycle := &localAPILifecycle{
		startFn: func() (localAPIService, error) {
			srv, err := localapi.Start(data, island.Request)
			if err != nil {
				return nil, err
			}
			srv.SetSubscriberObserver(pumpCtrl.SetHasSubscribers)
			srv.SetDiagnosticsProvider(app.BuildDiagnosticBundle)
			return srv, nil
		},
		onStarted: func() {
			center.SetAllowIdleExit(false)
		},
	}
	closeAPI := apiLifecycle.Close
	// Start localapi eagerly so offline diagnostics (/api/v1/diagnostics & /export)
	// remain reachable even if LyricIsland.exe never connects or trips the crash circuit breaker.
	if _, err := apiLifecycle.EnsureStarted(nil); err != nil {
		log.Printf("local API eager start: %v", err)
	}
	publishAPI := func(state *island.State) {
		if _, err := apiLifecycle.PublishRaw(state.RawJSON, state.Raw, nil); err != nil {
			log.Printf("local API: %v", err)
		}
	}
	defer closeAPI()
	var mainLoopRunning atomic.Bool
	shutdown := &sessionShutdown{
		dataDir:  data,
		closeAPI: closeAPI,
		stopHost: host.Stop,
		cancelBackground: func() {
			app.CancelMailWorkers()
			app.CancelQuotaLogin()
		},
		runOnMain: func(fn func()) {
			if !mainLoopRunning.Load() {
				return
			}
			go mygo.RunOnMain(fn)
		},
		stopMail: app.StopMail,
		quitApp:  mygo.App.Quit,
	}
	stopSessionWatcher := startSessionWatcher(shutdown)
	defer stopSessionWatcher()
	// Connect while the native window and fonts initialize. The buffered pump
	// retains its first snapshot until the UI thread can apply it.
	snapshots := island.RunWithControl(data, pumpCtrl)
	// A missing settings pipe can take several retries. Watch the active owner
	// independently so closing the island releases the singleton immediately,
	// while re-attaching automatically if the owner crashes and restarts with a new PID.
	ownerWatcher := island.NewOwnerWatcher(func() {
		// 当主进程正常退出或被用户从任务管理器/任务栏终止时，立即切断状态泵阻止抢跑自愈复活，
		// 并立刻关闭本地 API、后台邮箱/登录子进程与桌面小组件子进程，500ms 内保证控制中心彻底退出零残留。
		pumpCtrl.Close()
		closeAPI()
		host.Stop()
		app.CancelMailWorkers()
		app.CancelQuotaLogin()
		time.AfterFunc(500*time.Millisecond, func() { os.Exit(0) })
		if mainLoopRunning.Load() {
			mygo.RunOnMain(func() {
				app.StopMail()
				mygo.App.Quit()
			})
		}
	})
	watchOwner := ownerWatcher.Watch
	startupMark("preferences")

	mygo.App.WhenReady(func() {
		mainLoopRunning.Store(true)
		startupMark("ready")
		app.ShowCenter = center.show
		// Closing the last MyGo window must not stop active background work.
		mygo.App.OnWindowAllClosed(func() {})
		if !*warm {
			app.StartSignature()
			center.show()
		}
		// Window creation also overlaps the pipe read. Install any ready packet
		// before returning to the first frame, without waiting for a slow backend.
		var initial *island.State
		select {
		case initial = <-snapshots:
			if initial != nil {
				if initial.Exited && !initial.CircuitOpen {
					// No matching native process owns this center. Quit may arrive
					// before the native event loop starts, so end this stray host now.
					closeAPI()
					host.Stop()
					app.CancelQuotaLogin()
					app.StopMail()

					os.Exit(0)
				}
				if initial.CircuitOpen || initial.RecoveryNotice != "" || initial.CrashBundlePath != "" {
					app.ApplyCrashRecoveryState(initial.CircuitOpen, initial.CrashBundlePath, initial.RecoveryNotice)
				}
				if initial.Err == "" {
					watchOwner(initial.ProcessID)
					publishAPI(initial)
					app.ApplyPacketWithError(cloneSnapshot(initial.Raw), true, "", nil)
					startupMark("first-state")
				} else {
					app.ApplyPacketWithError(nil, false, initial.Err, initial.ConnError)
				}
			}
		default:
		}
		watchCenterShow(data, func() { mygo.RunOnMain(center.show) })
		startupMark("watch")

		// The pump and desktop host keep running even when there is no window.
		go func() {
			firstState := initial == nil || initial.Err != ""
			if initial != nil && initial.Err == "" {
				mygo.RunOnMain(func() {
					if err := host.Apply(initial.Raw); err != nil {
						log.Printf("desktop bridge: %v", err)
						app.ReportError(err.Error())
					}
				})
			}
			for st := range snapshots {
				island.PumpTrace("update enter err=%q", st.Err)
				mygo.RunOnMain(func() {
					// The owner is gone: a resident (idle-exit) center must quit
					// instead of staying alive with a dead pipe connection, because
					// it keeps the single-instance mutex and swallows the next
					// show request. This check has to come before idleExit.
					if st.CircuitOpen {
						app.ApplyCrashRecoveryState(true, st.CrashBundlePath, st.RecoveryNotice)
						app.ApplyPacketWithError(nil, false, st.Err, st.ConnError)
						return
					}
					if st.Exited {
						closeAPI()
						host.Stop()
						app.CancelQuotaLogin()
						app.StopMail()
						mygo.App.Quit()
						return
					}
					if center.idleExit {
						return
					}
					if st.RecoveryNotice != "" || st.CrashBundlePath != "" {
						app.ApplyCrashRecoveryState(false, st.CrashBundlePath, st.RecoveryNotice)
					}
					if st.Err != "" {
						app.ApplyPacketWithError(nil, false, st.Err, st.ConnError)
					} else {
						watchOwner(st.ProcessID)
						publishAPI(st)
						app.ApplyPacketWithError(cloneSnapshot(st.Raw), true, "", nil)
						if firstState {
							startupMark("first-state")
							firstState = false
						}
						if err := host.Apply(st.Raw); err != nil {
							log.Printf("desktop bridge: %v", err)
							app.ReportError(err.Error())
						}
					}
					island.PumpTrace("update applied")
					center.tryIdleExit()
				})
			}
		}()
	})
	runErr := mygo.App.Run()
	mainLoopRunning.Store(false)
	if runErr != nil {
		log.Print(runErr)
		closeAPI()
		os.Exit(1)
	}
	if center.idleExit {
		closeAPI()
		host.Stop()
		os.Exit(35) // lyric-native replays an open request that raced this exit.
	}
}
