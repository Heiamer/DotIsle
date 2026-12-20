//go:build windows

package desktop

import (
	"bytes"
	"errors"
	"strings"
	"sync"
	"testing"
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

	var gotCommands []string
	var stderr bytes.Buffer
	var callbackErrors []string

	consumeHostOutput(
		strings.NewReader(stream),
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
