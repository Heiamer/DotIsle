@echo off
setlocal
cd /d "%~dp0"
if defined DOTISLE_GO_BIN set "PATH=%DOTISLE_GO_BIN%;%PATH%"
if not defined GOPATH set "GOPATH=%USERPROFILE%\go"
for /f "tokens=2" %%V in ('findstr /b /c:"go " go.mod') do if not defined DOTISLE_GO_BIN if exist "%GOPATH%\pkg\mod\golang.org\toolchain@v0.0.1-go%%V.windows-amd64\bin\go.exe" set "PATH=%GOPATH%\pkg\mod\golang.org\toolchain@v0.0.1-go%%V.windows-amd64\bin;%PATH%"
if not defined GOCACHE set "GOCACHE=%TEMP%\DotIsle-go-build"
set "FMT_REPORT=%TEMP%\dotisle-gofmt-%RANDOM%.txt"
echo === gofmt check ===
rem Only this module's own sources are formatted. The untracked text-super\,
rem font-ab\ and text-macos-ab\ directories hold A/B comparison renders and a
rem 50 MB vendored copy of MyGo v0.11.1; they are neither part of the module
rem build nor ours to reformat. "gofmt -l ." walks every directory below the
rem module root, so each package directory is named instead: applog, cmd,
rem consent, desktop, diagnostics, docs, i18n, island, localapi, lyrics,
rem mailbox, prefs, themes and ui, plus the root's own *.go files.
set "FMT_DIRS=applog cmd consent couimotion desktop diagnostics docs i18n island localapi lyrics mailbox prefs themes ui"
set "FMT_ROOT="
for %%F in (*.go) do call :addfmt "%%F"
gofmt -l %FMT_ROOT% %FMT_DIRS% > "%FMT_REPORT%"
if errorlevel 1 exit /b 1
for %%F in ("%FMT_REPORT%") do if %%~zF GTR 0 (
  type "%FMT_REPORT%"
  del "%FMT_REPORT%"
  exit /b 1
)
del "%FMT_REPORT%"
set "CENTER_MOD=%TEMP%\DotIsle-MyGo-%RANDOM%-%RANDOM%\center.mod"
echo === Prepare native MyGo renderer ===
go run ./cmd/mygo-patch -out "%CENTER_MOD%"
if errorlevel 1 exit /b 1
echo === go vet ===
go vet -modfile="%CENTER_MOD%" -tags=dotisle_mygo_fontfile ./...
if errorlevel 1 exit /b 1
echo === go build ===
go build -modfile="%CENTER_MOD%" -tags=dotisle_mygo_fontfile -trimpath -ldflags "-s -w -H=windowsgui" -o LyricIsland.Center.exe .
if errorlevel 1 exit /b 1
echo === go test all packages ===
go test -modfile="%CENTER_MOD%" -tags=dotisle_mygo_fontfile -count=1 -timeout=90s ./...
if errorlevel 1 exit /b 1
echo === MyGo hardware-only regression ===
go test -modfile="%CENTER_MOD%" -count=1 -timeout=30s github.com/egoist/mygo/ui -run TestDotIsleHardwareOnly
if errorlevel 1 exit /b 1
echo BUILD_AND_TESTS=PASS
exit /b 0

:addfmt
set "FMT_ROOT=%FMT_ROOT% %~1"
goto :eof
