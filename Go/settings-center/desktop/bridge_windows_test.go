//go:build windows

package desktop

import (
	"bytes"
	"errors"
	"io"
	"strings"
	"sync"
	"testing"
	"time"
)

// TestConsumeHostOutputRecoversFromMalformedJSONAndTrailingLine 验证桌面组件宿主 stdout
// 出现非 JSON 噪声行或损坏 JSON 时，桥接读循环不会提前中断导致管道未排空或后续命令丢失，
// 且能正确处理 EOF 前缺少尾随换行符的最后一条合法命令。
func TestConsumeHostOutputRecoversFromMalformedJSONAndTrailingLine(t *testing.T) {
	stream := strings.Join([]string{
		"non-json debug banner from native dll",
		"",
		`{"command":"widgetUpdate","value":{"id":"w1","x":10}}`,
		`{"command": broken json`,
		`{"command":"widgetRemove","value":{"id":"w2"}}`,
	}, "\n") // 末尾刻意不加 '\n'，验证 EOF 前尾行不丢失

	commands := make(chan hostCommand, hostCommandQueueSize)
	stop := make(chan struct{})
	var gotCommands []string
	var stderr bytes.Buffer
	var callbackErrors []string

	consumeHostOutput(strings.NewReader(stream), commands, stop, &stderr)
	close(commands)

	dispatchHostCommands(
		commands,
		stop,
		func(command string, value map[string]any) (map[string]any, error) {
			gotCommands = append(gotCommands, command)
			if command == "widgetRemove" {
				return nil, errors.New("pipe busy")
			}
			return map[string]any{"success": true}, nil
		},
		&stderr,
		func(command, detail string) {
			callbackErrors = append(callbackErrors, command+":"+detail)
		},
	)

	if len(gotCommands) != 2 || gotCommands[0] != "widgetUpdate" || gotCommands[1] != "widgetRemove" {
		t.Fatalf("unexpected routed commands: %#v (stderr=%q)", gotCommands, stderr.String())
	}
	if len(callbackErrors) != 1 || !strings.Contains(callbackErrors[0], "widgetRemove:pipe busy") {
		t.Fatalf("unexpected command error callbacks: %#v", callbackErrors)
	}
	if !strings.Contains(stderr.String(), "JSON 解析失败") {
		t.Fatalf("expected malformed JSON diagnostic in stderr, got %q", stderr.String())
	}
}

// TestConsumeHostOutputDoesNotBlockOnSlowInvokeAndStopReturnsPromptly 验证当在途
// island.Request 长时间阻塞时，stdout 管道读取仍能继续排空，且 Host.Stop() 在子进程退出
// 关闭 stdout 后可立即返回，不会被在途请求超时卡住，同时抑制停机后的后续命令与错误回调。
func TestConsumeHostOutputDoesNotBlockOnSlowInvokeAndStopReturnsPromptly(t *testing.T) {
	pipeR, pipeW := io.Pipe()
	defer pipeR.Close()

	commands := make(chan hostCommand, 4)
	stop := make(chan struct{})
	done := make(chan error, 1)

	host := New(t.TempDir())
	host.worker = &hostProcess{
		updates:  make(chan []byte, 1),
		commands: commands,
		stop:     stop,
		done:     done,
	}

	invokeEntered := make(chan string, 2)
	releaseInvoke := make(chan struct{})
	dispatchDone := make(chan struct{})
	var callbackMu sync.Mutex
	var callbackErrors []string

	go func() {
		consumeHostOutput(pipeR, commands, stop, io.Discard)
		close(commands)
		done <- nil
	}()
	go func() {
		defer close(dispatchDone)
		dispatchHostCommands(
			commands,
			stop,
			func(command string, value map[string]any) (map[string]any, error) {
				invokeEntered <- command
				<-releaseInvoke
				return nil, errors.New("simulated timeout")
			},
			io.Discard,
			func(command, detail string) {
				callbackMu.Lock()
				callbackErrors = append(callbackErrors, command+":"+detail)
				callbackMu.Unlock()
			},
		)
	}()

	// 写入第一条命令并等待其进入阻塞的 invoke
	if _, err := io.WriteString(pipeW, "{\"command\":\"widgetUpdate\",\"value\":{\"id\":\"w1\"}}\n"); err != nil {
		t.Fatalf("write cmd1: %v", err)
	}
	select {
	case cmd := <-invokeEntered:
		if cmd != "widgetUpdate" {
			t.Fatalf("unexpected first command: %q", cmd)
		}
	case <-time.After(time.Second):
		t.Fatal("timed out waiting for first command to enter invoke")
	}

	// 在途请求阻塞期间，继续向 stdout 写入噪声与第二条命令不应阻塞写入方
	writeDone := make(chan error, 1)
	go func() {
		_, err := io.WriteString(pipeW, "noise line\n{\"command\":\"widgetRemove\",\"value\":{\"id\":\"w2\"}}\n")
		writeDone <- err
	}()
	select {
	case err := <-writeDone:
		if err != nil {
			t.Fatalf("write subsequent stdout lines failed: %v", err)
		}
	case <-time.After(time.Second):
		t.Fatal("stdout pipe stalled while invoke was blocked")
	}

	// 模拟 Stop()：关闭子进程 stdout（模拟 Kill）并调用 host.Stop()，在 invoke 仍阻塞时必须迅速返回
	_ = pipeW.Close()
	stopFinished := make(chan struct{})
	go func() {
		host.Stop()
		close(stopFinished)
	}()
	select {
	case <-stopFinished:
	case <-time.After(time.Second):
		t.Fatal("Host.Stop() blocked waiting for slow invoke")
	}

	// 释放阻塞的 invoke 后，分发 goroutine 应立即退出，且不应执行排队的第二条命令或触发停机后错误回调
	close(releaseInvoke)
	select {
	case <-dispatchDone:
	case <-time.After(time.Second):
		t.Fatal("dispatchHostCommands did not exit after invoke unblocked")
	}
	select {
	case extra := <-invokeEntered:
		t.Fatalf("queued command %q should not execute after stop", extra)
	default:
	}
	callbackMu.Lock()
	defer callbackMu.Unlock()
	if len(callbackErrors) != 0 {
		t.Fatalf("expected post-stop error callback to be suppressed, got %#v", callbackErrors)
	}
}

// TestConsumeHostOutputDropsWhenQueueFullWithoutBlocking 验证命令队列满时不会阻塞 stdout 排空。
func TestConsumeHostOutputDropsWhenQueueFullWithoutBlocking(t *testing.T) {
	commands := make(chan hostCommand, 1)
	stop := make(chan struct{})
	var stderr bytes.Buffer

	stream := "{\"command\":\"widgetUpdate\"}\n{\"command\":\"widgetRemove\"}\n"
	consumeHostOutput(strings.NewReader(stream), commands, stop, &stderr)
	close(commands)

	if len(commands) != 1 {
		t.Fatalf("expected 1 buffered command, got %d", len(commands))
	}
	if !strings.Contains(stderr.String(), "命令队列已满") {
		t.Fatalf("expected queue-full diagnostic in stderr, got %q", stderr.String())
	}
}

// TestHostStopIdempotentAndPushSnapshotEmptyGuard 验证 Host.Stop() 重复/并发调用安全、
// hostProcess.closeInput() 幂等以及 pushSnapshot 空切片防御不会触发 panic。
func TestHostStopIdempotentAndPushSnapshotEmptyGuard(t *testing.T) {
	host := New(t.TempDir())
	done := make(chan error, 1)
	done <- nil
	host.worker = &hostProcess{
		updates: make(chan []byte, 1),
		done:    done,
	}

	var wg sync.WaitGroup
	for i := 0; i < 4; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			host.Stop()
		}()
	}
	wg.Wait()

	// 再次调用 Stop 依然幂等安全
	host.Stop()

	// closeInput 重复调用不会因 close of closed channel panic
	wp := &hostProcess{updates: make(chan []byte, 1)}
	wp.closeInput()
	wp.closeInput()

	if err := pushSnapshot(nil); err == nil {
		t.Fatal("expected error for empty snapshot payload")
	}
}
