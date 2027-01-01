package mailbox

import (
	"bufio"
	"fmt"
	"mime"
	"net"
	"strings"
	"testing"

	"github.com/emersion/go-imap/v2/imapclient"
	"github.com/emersion/go-message/charset"
)

// TestFetchBodyHandlesNilBodyLiteralWithoutPanic 验证问题 5：
// 当 IMAP 服务器返回 BODY[]<0> NIL（如空邮件或异常草稿）时，fetchBody 不得发生空指针解引用 panic。
func TestFetchBodyHandlesNilBodyLiteralWithoutPanic(t *testing.T) {
	clientConn, serverConn := net.Pipe()
	defer clientConn.Close()
	defer serverConn.Close()

	done := make(chan struct{})
	go func() {
		defer close(done)
		_, _ = fmt.Fprint(serverConn, "* OK [CAPABILITY IMAP4rev1] mock ready\r\n")
		sc := bufio.NewScanner(serverConn)
		for sc.Scan() {
			line := sc.Text()
			fields := strings.Fields(line)
			if len(fields) < 2 {
				continue
			}
			tag := fields[0]
			upper := strings.ToUpper(line)
			switch {
			case strings.Contains(upper, "UID FETCH 101"):
				// 返回 BODY[]<0> NIL，模拟触发 go-imap Literal == nil 的服务端响应
				_, _ = fmt.Fprint(serverConn, "* 1 FETCH (UID 101 BODY[]<0> NIL)\r\n")
				_, _ = fmt.Fprintf(serverConn, "%s OK UID FETCH completed\r\n", tag)
			case strings.Contains(upper, "UID FETCH 102"):
				raw := "Content-Type: text/plain; charset=utf-8\r\n\r\nHello DotIsle"
				_, _ = fmt.Fprintf(serverConn, "* 2 FETCH (UID 102 BODY[]<0> {%d}\r\n%s)\r\n", len(raw), raw)
				_, _ = fmt.Fprintf(serverConn, "%s OK UID FETCH completed\r\n", tag)
			case strings.Contains(upper, "LOGOUT"):
				_, _ = fmt.Fprint(serverConn, "* BYE closing\r\n")
				_, _ = fmt.Fprintf(serverConn, "%s OK LOGOUT completed\r\n", tag)
				return
			default:
				_, _ = fmt.Fprintf(serverConn, "%s OK done\r\n", tag)
			}
		}
	}()

	client := imapclient.New(clientConn, &imapclient.Options{
		WordDecoder: &mime.WordDecoder{CharsetReader: charset.Reader},
	})
	defer client.Close()

	if err := client.WaitGreeting(); err != nil {
		t.Fatalf("WaitGreeting failed: %v", err)
	}

	// 1. BODY[]<0> NIL 不得 panic，应返回明确错误
	if text, err := fetchBody(client, 101, bodyLimit, bodyRunes); err == nil {
		t.Fatalf("expected error for NIL body literal, got text=%q", text)
	}

	// 2. 同一连接上后续正常邮件仍可读取
	text, err := fetchBody(client, 102, bodyLimit, bodyRunes)
	if err != nil {
		t.Fatalf("expected normal body fetch to succeed after NIL body, got err=%v", err)
	}
	if !strings.Contains(text, "Hello DotIsle") {
		t.Fatalf("unexpected decoded body: %q", text)
	}

	_ = client.Logout().Wait()
	_ = clientConn.Close()
	<-done
}
