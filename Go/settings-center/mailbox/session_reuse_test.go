package mailbox

import (
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"fmt"
	"math/big"
	"net"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/emersion/go-imap/v2/imapclient"
	"github.com/emersion/go-imap/v2/imapserver"
	"github.com/emersion/go-imap/v2/imapserver/imapmemserver"
)

type countingListener struct {
	net.Listener
	accepts atomic.Int64
	active  atomic.Int64
	mu      sync.Mutex
	conns   []net.Conn
}

type trackedConn struct {
	net.Conn
	once   sync.Once
	active *atomic.Int64
}

func (c *trackedConn) Close() error {
	c.once.Do(func() { c.active.Add(-1) })
	return c.Conn.Close()
}

func (l *countingListener) Accept() (net.Conn, error) {
	c, err := l.Listener.Accept()
	if err != nil {
		return nil, err
	}
	l.accepts.Add(1)
	l.active.Add(1)
	tc := &trackedConn{Conn: c, active: &l.active}
	l.mu.Lock()
	l.conns = append(l.conns, tc)
	l.mu.Unlock()
	return tc, nil
}

func (l *countingListener) closeLatest() {
	l.mu.Lock()
	defer l.mu.Unlock()
	if len(l.conns) > 0 {
		_ = l.conns[len(l.conns)-1].Close()
	}
}

type localIMAPFixture struct {
	listener *countingListener
	pool     *x509.CertPool
	account  Account
	append   func(subject, body string)
}

func newLocalIMAPFixture(tb testing.TB) *localIMAPFixture {
	tb.Helper()
	now := time.Now()
	public, private, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		tb.Fatal(err)
	}
	template := &x509.Certificate{
		SerialNumber: big.NewInt(1),
		NotBefore:    now.Add(-time.Minute),
		NotAfter:     now.Add(time.Hour),
		DNSNames:     []string{"mail.test"},
		KeyUsage:     x509.KeyUsageDigitalSignature,
		ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
	}
	der, err := x509.CreateCertificate(rand.Reader, template, template, public, private)
	if err != nil {
		tb.Fatal(err)
	}
	cert, err := x509.ParseCertificate(der)
	if err != nil {
		tb.Fatal(err)
	}
	pool := x509.NewCertPool()
	pool.AddCert(cert)
	rawTCP, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		tb.Fatal(err)
	}
	cl := &countingListener{Listener: rawTCP}
	tlsListener := tls.NewListener(cl, &tls.Config{
		MinVersion:   tls.VersionTLS12,
		Certificates: []tls.Certificate{{Certificate: [][]byte{der}, PrivateKey: private}},
	})
	tb.Cleanup(func() { _ = tlsListener.Close() })

	memory := imapmemserver.New()
	user := imapmemserver.NewUser("inbox@mail.test", "fixture-secret")
	if err := user.Create("INBOX", nil); err != nil {
		tb.Fatal(err)
	}
	memory.AddUser(user)
	server := imapserver.New(&imapserver.Options{
		NewSession: func(*imapserver.Conn) (imapserver.Session, *imapserver.GreetingData, error) {
			return memory.NewSession(), nil, nil
		},
	})
	tb.Cleanup(func() { _ = server.Close() })
	go server.Serve(tlsListener)

	origDial := dialTLS
	dialTLS = func(ctx context.Context, serverName string) (net.Conn, error) {
		dialer := tls.Dialer{
			NetDialer: &net.Dialer{Timeout: 3 * time.Second},
			Config:    &tls.Config{MinVersion: tls.VersionTLS12, ServerName: serverName, RootCAs: pool},
		}
		return dialer.DialContext(ctx, "tcp", cl.Addr().String())
	}
	tb.Cleanup(func() { dialTLS = origDial })

	// Seed writer connection (excluded from test counts by resetting counter afterward).
	conn, err := dialTLS(context.Background(), "mail.test")
	if err != nil {
		tb.Fatal(err)
	}
	writer := imapclient.New(conn, nil)
	if err := writer.Login("inbox@mail.test", "fixture-secret").Wait(); err != nil {
		_ = writer.Close()
		tb.Fatal(err)
	}
	tb.Cleanup(func() { _ = writer.Close() })

	appendMail := func(subject, body string) {
		raw := fmt.Sprintf("From: Fixture <sender@mail.test>\r\nSubject: %s\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n%s\r\n", subject, body)
		cmd := writer.Append("INBOX", int64(len(raw)), nil)
		if _, err := cmd.Write([]byte(raw)); err != nil {
			tb.Fatal(err)
		}
		if err := cmd.Close(); err != nil {
			tb.Fatal(err)
		}
		if _, err := cmd.Wait(); err != nil {
			tb.Fatal(err)
		}
	}

	return &localIMAPFixture{
		listener: cl,
		pool:     pool,
		account:  Account{Address: "inbox@mail.test", Server: "mail.test", Secret: "fixture-secret"},
		append:   appendMail,
	}
}

func waitActiveConns(t *testing.T, cl *countingListener, want int64) {
	t.Helper()
	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		if cl.active.Load() == want {
			return
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Fatalf("active connections = %d, want %d (possible connection leak)", cl.active.Load(), want)
}

func TestSessionReuseSingleConnectionPerPollCycle(t *testing.T) {
	fx := newLocalIMAPFixture(t)
	fx.append("Baseline", "Old message")
	fx.append("Login code 1", "Your verification code is 111222.")
	fx.append("Login code 2", "Your verification code is 333444.")
	fx.append("Login code 3", "Your verification code is 555666.")

	// Reset accept counter after writer connection is established (writer stays at 1 active conn).
	fx.listener.accepts.Store(0)

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	session, err := Open(ctx, fx.account)
	if err != nil {
		t.Fatalf("Open failed: %v", err)
	}
	inbox, err := session.Recent()
	if err != nil {
		_ = session.Close()
		t.Fatalf("session.Recent failed: %v", err)
	}
	if len(inbox.Messages) < 3 {
		_ = session.Close()
		t.Fatalf("expected >= 3 messages, got %d", len(inbox.Messages))
	}

	wantCodes := []string{"555666", "333444", "111222"}
	for i := 0; i < 3; i++ {
		body, err := session.Body(inbox.Validity, inbox.Messages[i].UID)
		if err != nil {
			_ = session.Close()
			t.Fatalf("session.Body[%d] failed: %v", i, err)
		}
		if body != fmt.Sprintf("Your verification code is %s.", wantCodes[i]) {
			_ = session.Close()
			t.Fatalf("body[%d] = %q, want code %s", i, body, wantCodes[i])
		}
	}

	if got := fx.listener.accepts.Load(); got != 1 {
		_ = session.Close()
		t.Fatalf("TLS connections accepted = %d, want exactly 1 for Recent + 3x Body", got)
	}

	// Idempotent Close must release connection cleanly without leaking.
	if err := session.Close(); err != nil {
		t.Fatalf("first Close failed: %v", err)
	}
	if err := session.Close(); err != nil {
		t.Fatalf("second Close failed: %v", err)
	}
	waitActiveConns(t, fx.listener, 1) // only the fixture writer connection remains

	// Verify read-only reuse never set \Seen on any fetched message.
	verifySession, err := Open(ctx, fx.account)
	if err != nil {
		t.Fatalf("verify Open failed: %v", err)
	}
	defer verifySession.Close()
	after, err := verifySession.Recent()
	if err != nil {
		t.Fatalf("verify Recent failed: %v", err)
	}
	for i := 0; i < 3; i++ {
		if !after.Messages[i].Unread {
			t.Fatalf("message %d was marked Seen during read-only session reuse", i)
		}
	}
}

func TestSessionDisconnectErrorPropagationAndNoLeak(t *testing.T) {
	fx := newLocalIMAPFixture(t)
	fx.append("OTP Mail", "Code 987654")
	fx.listener.accepts.Store(0)

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()

	session, err := Open(ctx, fx.account)
	if err != nil {
		t.Fatalf("Open failed: %v", err)
	}
	inbox, err := session.Recent()
	if err != nil {
		_ = session.Close()
		t.Fatalf("Recent failed: %v", err)
	}

	// Mismatched UIDVALIDITY must be rejected cleanly.
	if _, err := session.Body(inbox.Validity+1, inbox.Messages[0].UID); err == nil {
		_ = session.Close()
		t.Fatal("expected error on mismatched UIDVALIDITY")
	}

	// Simulate abrupt server-side TCP disconnect mid-session.
	fx.listener.closeLatest()
	if _, err := session.Body(inbox.Validity, inbox.Messages[0].UID); err == nil {
		_ = session.Close()
		t.Fatal("expected error after server disconnect")
	}
	_ = session.Close()

	// Using a closed session must immediately return an error.
	if _, err := session.Recent(); err == nil {
		t.Fatal("expected error on closed session.Recent")
	}
	if _, err := session.Body(inbox.Validity, inbox.Messages[0].UID); err == nil {
		t.Fatal("expected error on closed session.Body")
	}

	waitActiveConns(t, fx.listener, 1) // only writer connection remains
}

func TestSessionContextCancellationAbortsCleanly(t *testing.T) {
	fx := newLocalIMAPFixture(t)
	fx.append("Cancel test", "Code 246810")
	fx.listener.accepts.Store(0)

	canceledCtx, cancelNow := context.WithCancel(context.Background())
	cancelNow()
	if _, err := Open(canceledCtx, fx.account); err == nil {
		t.Fatal("expected Open to fail with pre-canceled context")
	}

	ctx, cancel := context.WithCancel(context.Background())
	session, err := Open(ctx, fx.account)
	if err != nil {
		t.Fatalf("Open failed: %v", err)
	}
	inbox, err := session.Recent()
	if err != nil {
		_ = session.Close()
		t.Fatalf("Recent failed: %v", err)
	}
	cancel()
	// After context cancellation closes the underlying conn, subsequent Body must fail cleanly.
	_, err = session.Body(inbox.Validity, inbox.Messages[0].UID)
	if err == nil {
		_ = session.Close()
		t.Fatal("expected Body to fail after context cancellation")
	}
	_ = session.Close()
	waitActiveConns(t, fx.listener, 1)
}

func BenchmarkMailboxPollBaselinePerCallConnect(b *testing.B) {
	fx := newLocalIMAPFixture(b)
	for i := 0; i < 4; i++ {
		fx.append(fmt.Sprintf("OTP %d", i), fmt.Sprintf("Code %06d", 100000+i))
	}
	ctx := context.Background()
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		inbox, err := Recent(ctx, fx.account)
		if err != nil {
			b.Fatal(err)
		}
		for j := 0; j < 3; j++ {
			if _, err := Body(ctx, fx.account, inbox.Validity, inbox.Messages[j].UID); err != nil {
				b.Fatal(err)
			}
		}
	}
}

func BenchmarkMailboxPollSessionReuse(b *testing.B) {
	fx := newLocalIMAPFixture(b)
	for i := 0; i < 4; i++ {
		fx.append(fmt.Sprintf("OTP %d", i), fmt.Sprintf("Code %06d", 100000+i))
	}
	ctx := context.Background()
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		s, err := Open(ctx, fx.account)
		if err != nil {
			b.Fatal(err)
		}
		inbox, err := s.Recent()
		if err != nil {
			_ = s.Close()
			b.Fatal(err)
		}
		for j := 0; j < 3; j++ {
			if _, err := s.Body(inbox.Validity, inbox.Messages[j].UID); err != nil {
				_ = s.Close()
				b.Fatal(err)
			}
		}
		_ = s.Close()
	}
}
