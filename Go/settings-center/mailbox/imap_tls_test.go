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
	"sync/atomic"
	"testing"
	"time"

	imap "github.com/emersion/go-imap/v2"
	"github.com/emersion/go-imap/v2/imapclient"
	"github.com/emersion/go-imap/v2/imapserver"
	"github.com/emersion/go-imap/v2/imapserver/imapmemserver"
)

func TestReadOnlyInboxAndNewMailOnLocalTLS(t *testing.T) {
	now := time.Now()
	public, private, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	template := &x509.Certificate{SerialNumber: big.NewInt(1), NotBefore: now.Add(-time.Minute), NotAfter: now.Add(time.Hour), DNSNames: []string{"mail.test"}, KeyUsage: x509.KeyUsageDigitalSignature, ExtKeyUsage: []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth}}
	der, err := x509.CreateCertificate(rand.Reader, template, template, public, private)
	if err != nil {
		t.Fatal(err)
	}
	cert, err := x509.ParseCertificate(der)
	if err != nil {
		t.Fatal(err)
	}
	pool := x509.NewCertPool()
	pool.AddCert(cert)
	listener, err := tls.Listen("tcp", "127.0.0.1:0", &tls.Config{MinVersion: tls.VersionTLS12, Certificates: []tls.Certificate{{Certificate: [][]byte{der}, PrivateKey: private}}})
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = listener.Close() })
	memory := imapmemserver.New()
	user := imapmemserver.NewUser("inbox@mail.test", "fixture-secret")
	if err := user.Create("INBOX", nil); err != nil {
		t.Fatal(err)
	}
	memory.AddUser(user)
	server := imapserver.New(&imapserver.Options{NewSession: func(*imapserver.Conn) (imapserver.Session, *imapserver.GreetingData, error) {
		return memory.NewSession(), nil, nil
	}})
	t.Cleanup(func() { _ = server.Close() })
	go server.Serve(listener)
	connect := func() *imapclient.Client {
		conn, err := tls.DialWithDialer(&net.Dialer{Timeout: 3 * time.Second}, "tcp", listener.Addr().String(), &tls.Config{MinVersion: tls.VersionTLS12, ServerName: "mail.test", RootCAs: pool})
		if err != nil {
			t.Fatal(err)
		}
		_ = conn.SetDeadline(time.Now().Add(8 * time.Second))
		c := imapclient.New(conn, nil)
		t.Cleanup(func() { _ = c.Close() })
		if err := c.Login("inbox@mail.test", "fixture-secret").Wait(); err != nil {
			t.Fatal(err)
		}
		return c
	}
	writer := connect()
	appendMail := func(subject, body string) {
		raw := fmt.Sprintf("From: Fixture <sender@mail.test>\r\nSubject: %s\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n%s\r\n", subject, body)
		cmd := writer.Append("INBOX", int64(len(raw)), nil)
		if _, err := cmd.Write([]byte(raw)); err != nil {
			t.Fatal(err)
		}
		if err := cmd.Close(); err != nil {
			t.Fatal(err)
		}
		if _, err := cmd.Wait(); err != nil {
			t.Fatal(err)
		}
	}
	for i := 0; i < 13; i++ {
		appendMail("Archive", "Old mail")
	}
	first, err := readRecent(connect())
	if err != nil || first.Validity == 0 || len(first.Messages) != 12 {
		t.Fatalf("baseline: %+v %v", first, err)
	}
	appendMail("New verification message", "Your verification code is 452316.")
	second, err := readRecent(connect())
	if err != nil || len(second.Messages) != 12 || second.Validity != first.Validity {
		t.Fatalf("after append: %+v %v", second, err)
	}
	msg := second.Messages[0]
	if msg.UID <= first.Messages[0].UID || msg.Subject != "New verification message" || msg.From != "Fixture <sender@mail.test>" {
		t.Fatalf("newest: %+v", msg)
	}
	text, err := readBody(connect(), second.Validity, msg.UID)
	if err != nil || text != "Your verification code is 452316." {
		t.Fatalf("preview: %q %v", text, err)
	}
	if _, err := readBody(connect(), second.Validity+1, msg.UID); err == nil {
		t.Fatal("accepted a changed UIDVALIDITY")
	}
	inspector := connect()
	if _, err := inspector.Select("INBOX", nil).Wait(); err != nil {
		t.Fatal(err)
	}
	rows, err := inspector.Fetch(imap.UIDSetNum(imap.UID(msg.UID)), &imap.FetchOptions{Flags: true}).Collect()
	if err != nil || len(rows) != 1 {
		t.Fatalf("flags: %+v %v", rows, err)
	}
	for _, flag := range rows[0].Flags {
		if flag == imap.FlagSeen {
			t.Fatal("read-only preview marked message Seen")
		}
	}
}

type countingSession struct {
	imapserver.Session
	selects *atomic.Int64
	fetches *atomic.Int64
}

func (s *countingSession) Select(mailbox string, options *imap.SelectOptions) (*imap.SelectData, error) {
	s.selects.Add(1)
	return s.Session.Select(mailbox, options)
}

func (s *countingSession) Fetch(w *imapserver.FetchWriter, numSet imap.NumSet, options *imap.FetchOptions) error {
	s.fetches.Add(1)
	return s.Session.Fetch(w, numSet, options)
}

type localTLSIMAPFixture struct {
	account  Account
	listener net.Listener
	pool     *x509.CertPool
	writer   *imapclient.Client
	dials    atomic.Int64
	sessions atomic.Int64
	selects  atomic.Int64
	fetches  atomic.Int64
}

func newLocalTLSIMAPFixture(tb testing.TB) *localTLSIMAPFixture {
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
	listener, err := tls.Listen("tcp", "127.0.0.1:0", &tls.Config{
		MinVersion:   tls.VersionTLS12,
		Certificates: []tls.Certificate{{Certificate: [][]byte{der}, PrivateKey: private}},
	})
	if err != nil {
		tb.Fatal(err)
	}
	tb.Cleanup(func() { _ = listener.Close() })

	memory := imapmemserver.New()
	user := imapmemserver.NewUser("inbox@mail.test", "fixture-secret")
	if err := user.Create("INBOX", nil); err != nil {
		tb.Fatal(err)
	}
	memory.AddUser(user)

	fx := &localTLSIMAPFixture{
		account:  Account{Address: "inbox@mail.test", Server: "mail.test", Secret: "fixture-secret"},
		listener: listener,
		pool:     pool,
	}
	server := imapserver.New(&imapserver.Options{
		NewSession: func(*imapserver.Conn) (imapserver.Session, *imapserver.GreetingData, error) {
			fx.sessions.Add(1)
			return &countingSession{
				Session: memory.NewSession(),
				selects: &fx.selects,
				fetches: &fx.fetches,
			}, nil, nil
		},
	})
	tb.Cleanup(func() { _ = server.Close() })
	go server.Serve(listener)

	fx.writer = fx.openDirectClient(tb)

	origDial := dialIMAP
	dialIMAP = func(ctx context.Context, account Account) (net.Conn, error) {
		fx.dials.Add(1)
		dialer := tls.Dialer{
			NetDialer: &net.Dialer{Timeout: 3 * time.Second},
			Config:    &tls.Config{MinVersion: tls.VersionTLS12, ServerName: account.Server, RootCAs: pool},
		}
		return dialer.DialContext(ctx, "tcp", listener.Addr().String())
	}
	tb.Cleanup(func() { dialIMAP = origDial })

	return fx
}

func (fx *localTLSIMAPFixture) openDirectClient(tb testing.TB) *imapclient.Client {
	tb.Helper()
	conn, err := tls.DialWithDialer(&net.Dialer{Timeout: 3 * time.Second}, "tcp", fx.listener.Addr().String(), &tls.Config{
		MinVersion: tls.VersionTLS12,
		ServerName: "mail.test",
		RootCAs:    fx.pool,
	})
	if err != nil {
		tb.Fatal(err)
	}
	c := imapclient.New(conn, nil)
	tb.Cleanup(func() { _ = c.Close() })
	if err := c.WaitGreeting(); err != nil {
		tb.Fatal(err)
	}
	if err := c.Login(fx.account.Address, fx.account.Secret).Wait(); err != nil {
		tb.Fatal(err)
	}
	return c
}

func (fx *localTLSIMAPFixture) appendMail(tb testing.TB, subject, body string) {
	tb.Helper()
	raw := fmt.Sprintf("From: Fixture <sender@mail.test>\r\nSubject: %s\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n%s\r\n", subject, body)
	cmd := fx.writer.Append("INBOX", int64(len(raw)), nil)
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

func (fx *localTLSIMAPFixture) resetCounters() {
	fx.dials.Store(0)
	fx.sessions.Store(0)
	fx.selects.Store(0)
	fx.fetches.Store(0)
}

func TestRecentWithBodiesThreeMessagesSingleSessionAndUnread(t *testing.T) {
	fx := newLocalTLSIMAPFixture(t)
	for i := 0; i < 12; i++ {
		fx.appendMail(t, "Archive", "Old mail")
	}

	var cursor InboxCursor
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	fx.resetCounters()
	baseline, bodies, err := RecentWithBodies(ctx, fx.account, func(inbox Inbox) []uint32 {
		fresh := cursor.Observe(inbox)
		uids := make([]uint32, len(fresh))
		for i, msg := range fresh {
			uids[i] = msg.UID
		}
		return uids
	})
	if err != nil || baseline.Validity == 0 || len(baseline.Messages) != 12 || len(bodies) != 0 {
		t.Fatalf("baseline: inbox=%+v bodies=%v err=%v", baseline, bodies, err)
	}
	if fx.dials.Load() != 1 || fx.sessions.Load() != 1 || fx.selects.Load() != 1 || fx.fetches.Load() != 1 {
		t.Fatalf("baseline counters: dials=%d sessions=%d selects=%d fetches=%d", fx.dials.Load(), fx.sessions.Load(), fx.selects.Load(), fx.fetches.Load())
	}

	expected := []struct {
		subject string
		body    string
	}{
		{"OTP 1", "Your verification code is 111111."},
		{"OTP 2", "Your verification code is 222222."},
		{"OTP 3", "Your verification code is 333333."},
	}
	for _, m := range expected {
		fx.appendMail(t, m.subject, m.body)
	}

	fx.resetCounters()
	var fresh []Message
	inbox, bodies, err := RecentWithBodies(ctx, fx.account, func(in Inbox) []uint32 {
		fresh = cursor.Observe(in)
		uids := make([]uint32, len(fresh))
		for i, msg := range fresh {
			uids[i] = msg.UID
		}
		return uids
	})
	if err != nil {
		t.Fatalf("RecentWithBodies failed: %v", err)
	}
	if inbox.Validity != baseline.Validity || len(inbox.Messages) != 12 {
		t.Fatalf("unexpected inbox: %+v", inbox)
	}
	if len(fresh) != 3 || len(bodies) != 3 {
		t.Fatalf("expected 3 fresh messages and 3 bodies, got fresh=%d bodies=%d", len(fresh), len(bodies))
	}
	// Regression check: a 3-message poll must open exactly 1 TLS connection,
	// 1 IMAP session, 1 SELECT INBOX, and 2 FETCH commands (1 headers + 1 batched UID FETCH).
	if fx.dials.Load() != 1 {
		t.Fatalf("expected 1 TLS dial for 3-message poll, got %d", fx.dials.Load())
	}
	if fx.sessions.Load() != 1 {
		t.Fatalf("expected 1 IMAP session for 3-message poll, got %d", fx.sessions.Load())
	}
	if fx.selects.Load() != 1 {
		t.Fatalf("expected 1 SELECT INBOX for 3-message poll, got %d", fx.selects.Load())
	}
	if fx.fetches.Load() != 2 {
		t.Fatalf("expected 2 FETCH commands (1 header + 1 batched body), got %d", fx.fetches.Load())
	}

	wantBySubject := map[string]string{
		"OTP 1": "Your verification code is 111111.",
		"OTP 2": "Your verification code is 222222.",
		"OTP 3": "Your verification code is 333333.",
	}
	var uidSet imap.UIDSet
	for _, msg := range fresh {
		uidSet.AddNum(imap.UID(msg.UID))
		want, ok := wantBySubject[msg.Subject]
		if !ok {
			t.Fatalf("unexpected fresh message subject: %+v", msg)
		}
		if got := bodies[msg.UID]; got != want {
			t.Fatalf("uid %d (%s): got preview %q, want %q", msg.UID, msg.Subject, got, want)
		}
	}

	inspector := fx.openDirectClient(t)
	if _, err := inspector.Select("INBOX", nil).Wait(); err != nil {
		t.Fatal(err)
	}
	rows, err := inspector.Fetch(uidSet, &imap.FetchOptions{UID: true, Flags: true}).Collect()
	if err != nil || len(rows) != 3 {
		t.Fatalf("flags fetch: rows=%+v err=%v", rows, err)
	}
	for _, row := range rows {
		for _, flag := range row.Flags {
			if flag == imap.FlagSeen {
				t.Fatalf("batched read-only poll marked UID %d Seen", row.UID)
			}
		}
	}
}

func TestRecentWithBodiesSkipsBodyFetchWhenNoNewUIDs(t *testing.T) {
	fx := newLocalTLSIMAPFixture(t)
	for i := 0; i < 5; i++ {
		fx.appendMail(t, "Archive", "Old mail")
	}

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	// Empty slice returned by selectUIDs (e.g., OTP disabled or no new messages).
	fx.resetCounters()
	inbox, bodies, err := RecentWithBodies(ctx, fx.account, func(Inbox) []uint32 { return nil })
	if err != nil || len(inbox.Messages) != 5 || len(bodies) != 0 {
		t.Fatalf("empty selectUIDs: inbox=%+v bodies=%v err=%v", inbox, bodies, err)
	}
	if fx.dials.Load() != 1 || fx.sessions.Load() != 1 || fx.selects.Load() != 1 || fx.fetches.Load() != 1 {
		t.Fatalf("expected body FETCH to be skipped, got dials=%d sessions=%d selects=%d fetches=%d",
			fx.dials.Load(), fx.sessions.Load(), fx.selects.Load(), fx.fetches.Load())
	}

	// Nil callback.
	fx.resetCounters()
	inbox, bodies, err = RecentWithBodies(ctx, fx.account, nil)
	if err != nil || len(inbox.Messages) != 5 || len(bodies) != 0 {
		t.Fatalf("nil selectUIDs: inbox=%+v bodies=%v err=%v", inbox, bodies, err)
	}
	if fx.dials.Load() != 1 || fx.sessions.Load() != 1 || fx.selects.Load() != 1 || fx.fetches.Load() != 1 {
		t.Fatalf("expected body FETCH to be skipped for nil callback, got dials=%d sessions=%d selects=%d fetches=%d",
			fx.dials.Load(), fx.sessions.Load(), fx.selects.Load(), fx.fetches.Load())
	}
}

func TestRecentWithBodiesPreservesInboxAndOtherBodiesWhenOneUIDMissing(t *testing.T) {
	fx := newLocalTLSIMAPFixture(t)
	fx.appendMail(t, "Valid 1", "Code 101010")
	fx.appendMail(t, "Valid 2", "Code 202020")

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	fx.resetCounters()
	inbox, bodies, err := RecentWithBodies(ctx, fx.account, func(in Inbox) []uint32 {
		return []uint32{in.Messages[0].UID, 999999, in.Messages[1].UID}
	})
	if err != nil {
		t.Fatalf("RecentWithBodies failed when one UID missing: %v", err)
	}
	if len(inbox.Messages) != 2 {
		t.Fatalf("expected 2 inbox messages, got %d", len(inbox.Messages))
	}
	if bodies[inbox.Messages[0].UID] != "Code 202020" || bodies[inbox.Messages[1].UID] != "Code 101010" {
		t.Fatalf("unexpected bodies: %+v", bodies)
	}
	if _, ok := bodies[999999]; ok {
		t.Fatalf("unexpected body entry for missing UID: %+v", bodies)
	}
}

func BenchmarkIMAP3NewMailPollWaterfall(b *testing.B) {
	fx := newLocalTLSIMAPFixture(b)
	for i := 0; i < 12; i++ {
		fx.appendMail(b, "Archive", "Old archived mail content")
	}
	fx.appendMail(b, "OTP 1", "Your verification code is 111111.")
	fx.appendMail(b, "OTP 2", "Your verification code is 222222.")
	fx.appendMail(b, "OTP 3", "Your verification code is 333333.")

	ctx := context.Background()
	b.ReportAllocs()
	b.ResetTimer()
	for b.Loop() {
		inbox, bodies, err := RecentWithBodies(ctx, fx.account, func(in Inbox) []uint32 {
			return []uint32{in.Messages[0].UID, in.Messages[1].UID, in.Messages[2].UID}
		})
		if err != nil || len(inbox.Messages) != 12 || len(bodies) != 3 {
			b.Fatalf("poll failed: inbox=%d bodies=%d err=%v", len(inbox.Messages), len(bodies), err)
		}
	}
}
