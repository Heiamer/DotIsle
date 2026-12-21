// DotIsle control center, MyGo Native UI front-end (formal instruction: native UI
// only, no WebView). The Go layer renders and routes; every semantic goes through
// the island's settings pipe or the local JSON stores, and also serves the
// headless --lyrics-worker JSON-RPC mode.
package main

import (
	"flag"
	"io"
	"log"
	"maps"
	"os"
	"path/filepath"
	"runtime/debug"
	"time"

	"dotisle/settings/applog"
	"dotisle/settings/consent"
	"dotisle/settings/desktop"
	"dotisle/settings/i18n"
	"dotisle/settings/island"
	"dotisle/settings/localapi"
	"dotisle/settings/lyrics"
	"dotisle/settings/prefs"
	"dotisle/settings/ui"
	"github.com/egoist/mygo"
	"golang.org/x/sys/windows"
)

// tryRunLyricsWorker handles the headless `--lyrics-worker` mode before any
// GUI or single-instance setup runs. It returns handled=true and an exit code
// when args requests the worker, or handled=false for interactive GUI launch.
func tryRunLyricsWorker(args []string, stdin io.Reader, stdout io.Writer, worker func(io.Reader, io.Writer) error) (handled bool, exitCode int) {
	if len(args) == 1 && args[0] == "--lyrics-worker" {
		if worker(stdin, stdout) != nil {
			return true, 1
		}
		return true, 0
	}
	return false, 0
}

// tuneGC keeps the resident process small: its live heap is a few megabytes, but
// the default GOGC=100 keeps a target of twice that plus the churn of a frame
// build every 90 ms while music plays. A lower percentage pulls the target close
// to live data, and the soft limit only bites on a pathological page; the runtime
// still exceeds it rather than fail an allocation.
func tuneGC() {
	debug.SetGCPercent(50)
	debug.SetMemoryLimit(96 << 20)
}

func main() {
	if handled, code := tryRunLyricsWorker(os.Args[1:], os.Stdin, os.Stdout, lyrics.Serve); handled {
		if code != 0 {
			os.Exit(code)
		}
		return
	}
	tuneGC()
	dataFlag := flag.String("data-dir", "", "island data directory")
	pageFlag := flag.String("page", "", "control center page route to open")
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
	if logCloser, err := applog.SetupDefault(data); err == nil {
		defer logCloser.Close()
	}
	if *pageFlag != "" {
		writePendingPage(data, *pageFlag)
	}
	if !acquireSingleInstance(data) {
		// A center for this data directory is already resident: raise it instead of
		// leaving the user with a click that appears to do nothing.
		signalCenterShow(data)
		return
	}
	initialRoute := consumePendingPage(data)
	if *pageFlag != "" {
		initialRoute = *pageFlag
	}
	i18n.Init("", i18n.LangAuto)
	if !consent.Ensure(data) {
		return
	}
	prefsPath, _, _ := prefs.Paths(data)
	p, err := prefs.Load(prefsPath)
	invalidPrefs := false
	if err != nil {
		log.Printf("preferences: %v", err)
		p = prefs.Default()
		invalidPrefs = true
	}
	i18n.SetLanguage(p.Language)

	migratedLegacySettings, err := prefs.MigrateLegacySettingsFile(data)
	if err != nil {
		log.Printf("settings migration: %v", err)
	}
	app := &ui.App{Prefs: p, InvalidPrefs: invalidPrefs, Data: data, Page: ui.PageOverview60, SettingsTab: ui.TabRoot, EnableCityPrompt: true}
	if initialRoute != "" {
		app.NavigateRoute(initialRoute)
	}
	app.LoadStartupSettings()
	defer app.StopMail()

	host := desktop.New(data)
	defer host.Stop()
	host.OnCommandError = func(command, detail string) {
		log.Printf("desktop widget command %s failed: %s", command, detail)
		mygo.RunOnMain(func() {
			app.ReportErrorFrom("桌面组件", detail)
		})
	}
	toUIHostHealth := func(st desktop.HostStatus) ui.HostHealth {
		return ui.HostHealth{
			Running:             st.Running,
			Tripped:             st.Tripped,
			ConsecutiveFailures: st.ConsecutiveFailures,
			LastError:           st.LastError,
			NextRetryAt:         st.NextRetryAt,
			LogPath:             st.LogPath,
		}
	}
	var lastDesktopState map[string]any
	applyDesktopHost := func(raw map[string]any) {
		lastDesktopState = raw
		if err := host.Apply(raw); err != nil {
			log.Printf("desktop bridge: %v", err)
			app.ReportErrorFrom("桌面组件", err.Error())
		}
		app.SetDesktopHostHealth(toUIHostHealth(host.Status()))
	}
	app.OnRetryDesktopHost = func() {
		host.Retry()
		if lastDesktopState != nil {
			if err := host.Apply(lastDesktopState); err != nil {
				log.Printf("desktop bridge retry: %v", err)
				app.ReportErrorFrom("桌面组件", err.Error())
			}
		}
		app.SetDesktopHostHealth(toUIHostHealth(host.Status()))
	}
	center := &centerWindow{app: app, allowIdleExit: os.Getenv("DOTISLE_CENTER_IDLE_EXIT") == "1", released: *warm}
	var api *localapi.Server
	closeAPI := func() {
		if api != nil {
			api.Close()
		}
	}
	// Start only once the native state pump has identified the owning instance.
	publishAPI := func(state *island.State) {
		if api == nil {
			service, err := localapi.Start(data, island.Request)
			if err != nil {
				log.Printf("local API: %v", err)
				return
			}
			api = service
			center.allowIdleExit = false
		}
		if len(state.RawJSON) > 0 {
			api.PublishRaw(state.RawJSON)
		} else {
			api.Publish(maps.Clone(state.Raw))
		}
	}
	defer closeAPI()
	// Connect while the native window and fonts initialize. The buffered pump
	// retains its first snapshot until the UI thread can apply it.
	snapshots := island.Run(data)
	pendingMigrationReload := migratedLegacySettings
	dispatchMigrationReload := func() {
		if !pendingMigrationReload {
			return
		}
		pendingMigrationReload = false
		go func() {
			if _, err := island.Request("reloadSettings", nil); err != nil {
				log.Printf("settings migration reload: %v", err)
			}
		}()
	}
	// A missing settings pipe can take several retries. Watch the original owner
	// independently so closing the island releases the singleton immediately.
	watching := false
	watchOwner := func(pid uint32) {
		if watching || pid == 0 {
			return
		}
		handle, err := windows.OpenProcess(windows.SYNCHRONIZE, false, pid)
		if err != nil {
			return
		}
		watching = true
		go func() {
			status, err := windows.WaitForSingleObject(handle, windows.INFINITE)
			windows.CloseHandle(handle)
			if err == nil && status == windows.WAIT_OBJECT_0 {
				// MyGo may keep its resident loop alive after the last window closes.
				time.AfterFunc(1500*time.Millisecond, func() { os.Exit(0) })
				mygo.RunOnMain(func() {
					host.Stop()
					mygo.App.Quit()
				})
			}
		}()
	}
	startupMark("preferences")

	mygo.App.WhenReady(func() {
		startupMark("ready")
		app.ShowCenter = center.show
		// Closing the last MyGo window must not stop active background work.
		mygo.App.OnWindowAllClosed(func() {})
		if !*warm {
			if _, err := os.Stat(filepath.Join(data, "settings.json")); err == nil {
				app.StartSignature()
			}
			center.show()
		}
		// Window creation also overlaps the pipe read. Install any ready packet
		// before returning to the first frame, without waiting for a slow backend.
		var initial *island.State
		select {
		case initial = <-snapshots:
			if initial != nil {
				if initial.Exited {
					// No matching native process owns this center. Quit may arrive
					// before the native event loop starts, so end this stray host now.
					host.Stop()

					os.Exit(0)
				}
				if initial.Err == "" {
					watchOwner(initial.ProcessID)
					publishAPI(initial)
					app.ApplyPacket(maps.Clone(initial.Raw), true, "")
					dispatchMigrationReload()
					startupMark("first-state")
				} else {
					app.ApplyPacket(nil, false, initial.Err)
				}
			}
		default:
		}
		watchCenterShow(data, func() {
			nextRoute := consumePendingPage(data)
			mygo.RunOnMain(func() {
				if nextRoute != "" {
					app.NavigateRoute(nextRoute)
				}
				center.show()
			})
		})
		startupMark("watch")

		// The pump and desktop host keep running even when there is no window.
		go func() {
			firstState := initial == nil || initial.Err != ""
			if initial != nil && initial.Err == "" {
				mygo.RunOnMain(func() {
					applyDesktopHost(initial.Raw)
				})
			}
			for st := range snapshots {
				island.PumpTrace("update enter err=%q", st.Err)
				mygo.RunOnMain(func() {
					// The owner is gone: a resident (idle-exit) center must quit
					// instead of staying alive with a dead pipe connection, because
					// it keeps the single-instance mutex and swallows the next
					// show request. This check has to come before idleExit.
					if st.Exited {
						closeAPI()
						host.Stop()
						time.AfterFunc(1500*time.Millisecond, func() { os.Exit(0) })
						mygo.App.Quit()
						return
					}
					if center.idleExit {
						return
					}
					if st.Err != "" {
						app.ApplyPacket(nil, false, st.Err)
					} else {
						watchOwner(st.ProcessID)
						publishAPI(st)
						app.ApplyPacket(maps.Clone(st.Raw), true, "")
						dispatchMigrationReload()
						if firstState {
							startupMark("first-state")
							firstState = false
						}
						applyDesktopHost(st.Raw)
					}
					island.PumpTrace("update applied")
					center.tryIdleExit()
				})
			}
		}()
	})
	if err := mygo.App.Run(); err != nil {
		log.Print(err)
		closeAPI()
		os.Exit(1)
	}
	if center.idleExit {
		host.Stop()
		os.Exit(35) // lyric-native replays an open request that raced this exit.
	}
}
