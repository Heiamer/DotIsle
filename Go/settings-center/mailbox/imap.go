// Package mailbox implements direct, read-only IMAP over TLS. There is no
// helper server, notification database access, or persistence of mail content.
package mailbox

import (
	"bytes"
	"cmp"
	"context"
	"crypto/tls"
	"fmt"
	"io"
	"mime"
	"net"
	"net/mail"
	"slices"
	"strings"
	"time"
	"unicode"

	"dotisle/settings/diagnostics"
	"dotisle/settings/i18n"
	imap "github.com/emersion/go-imap/v2"
	"github.com/emersion/go-imap/v2/imapclient"
	"github.com/emersion/go-message/charset"
	message "github.com/emersion/go-message/mail"
	"golang.org/x/net/html"
)

const bodyLimit = 48 * 1024

type Account struct{ Address, Server, Secret string }
type Message struct {
	UID           uint32
	Subject, From string
	Date          time.Time
}
type Inbox struct {
	Validity uint32
	Messages []Message
}

func Validate(account Account) (Account, error) {
	account.Address = strings.TrimSpace(account.Address)
	account.Server = strings.ToLower(strings.TrimSpace(account.Server))
	addr, err := mail.ParseAddress(account.Address)
	if err != nil || addr.Address != account.Address || len(account.Address) > 254 || len(account.Secret) < 1 || len(account.Secret) > 1024 || strings.ContainsAny(account.Secret, "\r\n\x00") {
		return Account{}, diagnostics.NewKeyError("err.mailbox.invalid_credentials")
	}
	_, domain, _ := strings.Cut(account.Address, "@")
	if account.Server == "" {
		switch strings.ToLower(domain) {
		case "qq.com", "foxmail.com":
			account.Server = "imap.qq.com"
		case "163.com":
			account.Server = "imap.163.com"
		case "126.com":
			account.Server = "imap.126.com"
		case "gmail.com":
			account.Server = "imap.gmail.com"
		default:
			return Account{}, diagnostics.NewKeyError("err.mailbox.server_required")
		}
	}
	if len(account.Server) > 253 || !strings.Contains(account.Server, ".") || net.ParseIP(account.Server) != nil || strings.ContainsFunc(account.Server, func(r rune) bool { return !(r >= 'a' && r <= 'z' || r >= '0' && r <= '9' || r == '-' || r == '.') }) {
		return Account{}, diagnostics.NewKeyError("err.mailbox.invalid_server")
	}
	return account, nil
}

var dialIMAP = func(ctx context.Context, account Account) (net.Conn, error) {
	dialer := tls.Dialer{NetDialer: &net.Dialer{Timeout: 8 * time.Second}, Config: &tls.Config{MinVersion: tls.VersionTLS12, ServerName: account.Server}}
	return dialer.DialContext(ctx, "tcp", net.JoinHostPort(account.Server, "993"))
}

func connect(ctx context.Context, account Account) (*imapclient.Client, func(), error) {
	conn, err := dialIMAP(ctx, account)
	if err != nil {
		return nil, nil, diagnostics.WrapKeyError("err.mailbox.connect_failed", err)
	}
	client := imapclient.New(conn, &imapclient.Options{WordDecoder: &mime.WordDecoder{CharsetReader: charset.Reader}})
	stop := context.AfterFunc(ctx, func() { _ = conn.Close() })
	close := func() { stop(); _ = client.Close() }
	// QQ (and other XMail/Coremail providers) stall the first command until the
	// server greeting has been read, so LOGIN sent immediately after New can
	// hang until the context expires. Always consume the greeting first.
	if err := client.WaitGreeting(); err != nil {
		close()
		return nil, nil, diagnostics.WrapKeyError("err.mailbox.connect_failed", err)
	}
	if err := client.Login(account.Address, account.Secret).Wait(); err != nil {
		close()
		return nil, nil, diagnostics.WrapKeyError("err.mailbox.login_failed", err)
	}
	// 163/126 reject SELECT with "Unsafe Login" unless the client identifies
	// itself with ID (RFC 2971). Best-effort: servers without ID answer BAD and
	// the connection stays usable.
	_, _ = client.ID(&imap.IDData{Name: "DotIsle", Vendor: "DotIsle"}).Wait()
	return client, close, nil
}

func Recent(ctx context.Context, account Account) (Inbox, error) {
	c, close, err := connect(ctx, account)
	if err != nil {
		return Inbox{}, err
	}
	defer close()
	return readRecent(c)
}

func RecentWithBodies(ctx context.Context, account Account, selectUIDs func(Inbox) []uint32) (Inbox, map[uint32]string, error) {
	c, close, err := connect(ctx, account)
	if err != nil {
		return Inbox{}, nil, err
	}
	defer close()
	return readRecentWithBodies(c, selectUIDs)
}

func readRecentWithBodies(c *imapclient.Client, selectUIDs func(Inbox) []uint32) (Inbox, map[uint32]string, error) {
	inbox, err := readRecent(c)
	if err != nil {
		return Inbox{}, nil, err
	}
	if selectUIDs == nil {
		return inbox, nil, nil
	}
	uids := selectUIDs(inbox)
	if len(uids) == 0 {
		return inbox, nil, nil
	}
	bodies, _ := readBodies(c, uids)
	return inbox, bodies, nil
}

func readBodies(c *imapclient.Client, uids []uint32) (map[uint32]string, error) {
	var set imap.UIDSet
	for _, uid := range uids {
		if uid != 0 {
			set.AddNum(imap.UID(uid))
		}
	}
	if len(set) == 0 {
		return nil, nil
	}
	section := &imap.FetchItemBodySection{Peek: true, Partial: &imap.SectionPartial{Size: bodyLimit}}
	cmd := c.Fetch(set, &imap.FetchOptions{UID: true, BodySection: []*imap.FetchItemBodySection{section}})
	bodies := make(map[uint32]string, len(uids))
	var firstErr error
	for {
		row := cmd.Next()
		if row == nil {
			break
		}
		var uid uint32
		var raw []byte
		var rowErr error
		for {
			item := row.Next()
			if item == nil {
				break
			}
			switch data := item.(type) {
			case imapclient.FetchItemDataUID:
				uid = uint32(data.UID)
			case imapclient.FetchItemDataBodySection:
				if data.Literal == nil {
					continue
				}
				b, err := io.ReadAll(io.LimitReader(data.Literal, bodyLimit))
				if err != nil {
					clear(b)
					rowErr = diagnostics.WrapKeyError("err.mailbox.body_read_failed", err)
					continue
				}
				clear(raw)
				raw = b
			}
		}
		if rowErr != nil {
			clear(raw)
			if firstErr == nil {
				firstErr = rowErr
			}
			continue
		}
		if uid != 0 && raw != nil {
			bodies[uid] = preview(raw)
		}
		clear(raw)
	}
	if err := cmd.Close(); err != nil && firstErr == nil {
		firstErr = diagnostics.WrapKeyError("err.mailbox.body_read_failed", err)
	}
	return bodies, firstErr
}

func readRecent(c *imapclient.Client) (Inbox, error) {
	data, err := c.Select("INBOX", &imap.SelectOptions{ReadOnly: true}).Wait()
	if err != nil {
		return Inbox{}, diagnostics.WrapKeyError("err.mailbox.inbox_read_failed", err)
	}
	out := Inbox{Validity: data.UIDValidity}
	if data.NumMessages == 0 {
		return out, nil
	}
	start := uint32(1)
	if data.NumMessages > 12 {
		start = data.NumMessages - 11
	}
	var ids imap.SeqSet
	ids.AddRange(start, data.NumMessages)
	rows, err := c.Fetch(ids, &imap.FetchOptions{UID: true, Envelope: true, InternalDate: true}).Collect()
	if err != nil {
		return Inbox{}, diagnostics.WrapKeyError("err.mailbox.recent_read_failed", err)
	}
	for _, row := range rows {
		if row.UID == 0 || row.Envelope == nil {
			continue
		}
		name := i18n.T("err.mailbox.unknown_sender")
		if from := row.Envelope.From; len(from) > 0 {
			name = from[0].Addr()
			if from[0].Name != "" {
				name = from[0].Name + " <" + name + ">"
			}
		}
		out.Messages = append(out.Messages, Message{UID: uint32(row.UID), Subject: clean(row.Envelope.Subject, 180), From: clean(name, 180), Date: row.InternalDate})
	}
	slices.SortFunc(out.Messages, func(a, b Message) int { return cmp.Compare(b.UID, a.UID) })
	return out, nil
}

func Body(ctx context.Context, account Account, validity uint32, uid uint32) (string, error) {
	if validity == 0 || uid == 0 {
		return "", diagnostics.NewKeyError("err.mailbox.refresh_required")
	}
	c, close, err := connect(ctx, account)
	if err != nil {
		return "", err
	}
	defer close()
	return readBody(c, validity, uid)
}

func readBody(c *imapclient.Client, validity, uid uint32) (string, error) {
	data, err := c.Select("INBOX", &imap.SelectOptions{ReadOnly: true}).Wait()
	if err != nil || data.UIDValidity != validity {
		return "", diagnostics.WrapKeyError("err.mailbox.inbox_changed", err)
	}
	section := &imap.FetchItemBodySection{Peek: true, Partial: &imap.SectionPartial{Size: bodyLimit}}
	cmd := c.Fetch(imap.UIDSetNum(imap.UID(uid)), &imap.FetchOptions{UID: true, BodySection: []*imap.FetchItemBodySection{section}})
	defer cmd.Close()
	row := cmd.Next()
	if row == nil {
		return "", diagnostics.NewKeyError("err.mailbox.message_unavailable")
	}
	for {
		item := row.Next()
		if item == nil {
			break
		}
		if body, ok := item.(imapclient.FetchItemDataBodySection); ok {
			raw, err := io.ReadAll(io.LimitReader(body.Literal, bodyLimit))
			if err != nil {
				return "", diagnostics.WrapKeyError("err.mailbox.body_read_failed", err)
			}
			defer clear(raw)
			return preview(raw), nil
		}
	}
	return "", diagnostics.NewKeyError("err.mailbox.no_preview_body")
}

func clean(s string, max int) string {
	s = strings.Map(func(r rune) rune {
		if unicode.IsSpace(r) {
			return ' '
		}
		if unicode.IsControl(r) || unicode.Is(unicode.Cf, r) {
			return -1
		}
		return r
	}, s)
	s = strings.Join(strings.Fields(s), " ")
	runes := []rune(s)
	if len(runes) > max {
		s = string(runes[:max]) + "…"
	}
	return s
}

func preview(raw []byte) string {
	r, err := message.CreateReader(bytes.NewReader(raw))
	if r == nil {
		return ""
	}
	defer r.Close()
	_ = err // Unsupported charset can still give readable UTF-8 on another part.
	var htmlFallback string
	for count := 0; count < 20; count++ {
		part, err := r.NextPart()
		if err != nil || part == nil {
			break
		}
		h, ok := part.Header.(*message.InlineHeader)
		if !ok {
			continue
		}
		media, _, _ := h.ContentType()
		if media == "text/plain" || media == "text/html" || media == "" {
			raw, _ := io.ReadAll(io.LimitReader(part.Body, bodyLimit))
			if media == "text/html" {
				if htmlFallback == "" {
					htmlFallback = plainHTML(raw)
				}
			} else if s := clean(strings.ToValidUTF8(string(raw), "�"), 1600); s != "" {
				return s
			}
		}
	}
	return clean(htmlFallback, 1600)
}

func plainHTML(raw []byte) string {
	tokens := html.NewTokenizer(bytes.NewReader(raw))
	var out strings.Builder
	var hidden int
	for {
		switch tokens.Next() {
		case html.ErrorToken:
			return out.String()
		case html.TextToken:
			if hidden == 0 {
				fmt.Fprintf(&out, "%s ", tokens.Text())
			}
		case html.StartTagToken:
			tag, _ := tokens.TagName()
			if string(tag) == "script" || string(tag) == "style" || string(tag) == "head" {
				hidden++
			}
		case html.EndTagToken:
			tag, _ := tokens.TagName()
			if hidden > 0 && (string(tag) == "script" || string(tag) == "style" || string(tag) == "head") {
				hidden--
			}
		}
	}
}
