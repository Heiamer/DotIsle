// Package mailbox 原生 TLS SMTP 发信与回复支持（零外部依赖，直接复用已验证的邮箱账户与授权码）。
package mailbox

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/tls"
	"encoding/base64"
	"errors"
	"fmt"
	"io"
	"mime"
	"mime/multipart"
	"net"
	"net/mail"
	"net/smtp"
	"net/textproto"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

// OutgoingMail 表示一封待发送的新邮件、回复或转发。多个地址用逗号或分号分隔。
type OutgoingMail struct {
	To, Cc, Bcc string
	Subject     string
	Body        string
	InReplyTo   string   // 回复原邮件的 Message-ID（可选）
	Attachments []string // 本机文件路径
}

// Sent 是服务器已接收的邮件，供保存到「已发送」。
type Sent struct {
	MessageID string
	Raw       []byte
}

// OutgoingLimit 是附件原始大小之和的上限，主流邮箱编码后均可接收。
const OutgoingLimit = 25 << 20

// ParseAddresses 解析逗号、分号（含中文标点）分隔的地址，去重后返回。
func ParseAddresses(text string) ([]string, error) {
	if strings.ContainsAny(text, "\r\n") {
		return nil, errors.New("收件人地址不能换行")
	}
	text = strings.NewReplacer(";", ",", "；", ",", "，", ",", "、", ",").Replace(text)
	var out []string
	for _, item := range strings.Split(text, ",") {
		if item = strings.TrimSpace(item); item == "" {
			continue
		}
		addr, err := mail.ParseAddress(item)
		if err != nil {
			return nil, fmt.Errorf("邮箱地址「%s」无效", clean(item, 60))
		}
		if !slices.ContainsFunc(out, func(x string) bool { return strings.EqualFold(x, addr.Address) }) {
			out = append(out, addr.Address)
		}
	}
	return out, nil
}

// SMTPServerFor 根据账户邮箱地址或已配置 IMAP 域名自动推导标准 SMTP 主机与端口（优先 465 隐式 TLS，微软走 587 STARTTLS）。
func SMTPServerFor(account Account) (host, port string, implicitTLS bool, err error) {
	_, domain, _ := strings.Cut(strings.ToLower(strings.TrimSpace(account.Address)), "@")
	switch domain {
	case "qq.com", "foxmail.com":
		return "smtp.qq.com", "465", true, nil
	case "163.com":
		return "smtp.163.com", "465", true, nil
	case "126.com":
		return "smtp.126.com", "465", true, nil
	case "yeah.net":
		return "smtp.yeah.net", "465", true, nil
	case "139.com":
		return "smtp.139.com", "465", true, nil
	case "189.cn":
		return "smtp.189.cn", "465", true, nil
	case "gmail.com":
		return "smtp.gmail.com", "465", true, nil
	case "outlook.com", "hotmail.com", "live.com", "msn.com":
		return "smtp.office365.com", "587", false, nil
	case "icloud.com", "me.com", "mac.com":
		return "smtp.mail.me.com", "587", false, nil
	case "sina.com", "sina.cn":
		return "smtp.sina.com", "465", true, nil
	case "aliyun.com":
		return "smtp.aliyun.com", "465", true, nil
	}
	srv := strings.ToLower(strings.TrimSpace(account.Server))
	if strings.HasPrefix(srv, "imap.") {
		return "smtp." + strings.TrimPrefix(srv, "imap."), "465", true, nil
	}
	if srv != "" {
		return srv, "465", true, nil
	}
	return "", "", false, errors.New("无法识别该邮箱的 SMTP 发信服务器")
}

// BuildRFC5322Message 构造符合 RFC 5322 / UTF-8 MIME 标准的邮件原文（严格防头注入）。
func BuildRFC5322Message(from string, msg OutgoingMail, now time.Time) ([]byte, error) {
	return buildMessage(from, msg, now, false)
}

// buildMessage writes the message; a draft may be incomplete and keeps its Bcc.
func buildMessage(from string, msg OutgoingMail, now time.Time, draft bool) ([]byte, error) {
	fromAddr, err := mail.ParseAddress(strings.TrimSpace(from))
	if err != nil || strings.ContainsAny(fromAddr.Address, "\r\n") {
		return nil, errors.New("发件人邮箱地址无效")
	}
	if now.IsZero() {
		now = time.Now().UTC()
	}
	var b bytes.Buffer
	fmt.Fprintf(&b, "From: <%s>\r\n", fromAddr.Address)
	recipients := 0
	for _, field := range []struct{ name, value string }{{"To", msg.To}, {"Cc", msg.Cc}, {"Bcc", msg.Bcc}} {
		list, err := ParseAddresses(field.value)
		if err != nil {
			return nil, err
		}
		recipients += len(list)
		if len(list) > 0 && (field.name != "Bcc" || draft) {
			fmt.Fprintf(&b, "%s: <%s>\r\n", field.name, strings.Join(list, ">,\r\n <"))
		}
	}
	if recipients == 0 && !draft {
		return nil, errors.New("请填写有效的收件人邮箱地址")
	}
	subject := strings.TrimSpace(strings.NewReplacer("\r", " ", "\n", " ").Replace(msg.Subject))
	if subject == "" && !draft {
		subject = "（无主题）"
	}
	body := strings.ReplaceAll(strings.ReplaceAll(msg.Body, "\r\n", "\n"), "\r", "\n")
	if strings.TrimSpace(body) == "" && len(msg.Attachments) == 0 && !draft {
		return nil, errors.New("请填写邮件正文内容")
	}
	_, domain, _ := strings.Cut(fromAddr.Address, "@")
	fmt.Fprintf(&b, "Message-ID: <%s@%s>\r\n", strings.ToLower(rand.Text()), domain)
	fmt.Fprintf(&b, "Date: %s\r\n", now.Format(time.RFC1123Z))
	fmt.Fprintf(&b, "Subject: %s\r\n", mime.QEncoding.Encode("utf-8", subject))
	if replyID := strings.Trim(strings.NewReplacer("\r", "", "\n", "").Replace(msg.InReplyTo), " <>"); replyID != "" {
		fmt.Fprintf(&b, "In-Reply-To: <%s>\r\nReferences: <%s>\r\n", replyID, replyID)
	}
	b.WriteString("MIME-Version: 1.0\r\n")
	const textType = "text/plain; charset=UTF-8"
	body = strings.ReplaceAll(body, "\n", "\r\n")
	if len(msg.Attachments) == 0 {
		fmt.Fprintf(&b, "Content-Type: %s\r\nContent-Transfer-Encoding: base64\r\n\r\n", textType)
		writeBase64(&b, []byte(body))
		return b.Bytes(), nil
	}

	parts := multipart.NewWriter(&b)
	fmt.Fprintf(&b, "Content-Type: multipart/mixed; boundary=%s\r\n\r\n", parts.Boundary())
	part, _ := parts.CreatePart(textproto.MIMEHeader{"Content-Type": {textType}, "Content-Transfer-Encoding": {"base64"}})
	writeBase64(part, []byte(body))
	total := int64(0)
	for _, path := range msg.Attachments {
		name := filepath.Base(path)
		info, err := os.Stat(path)
		if err != nil || !info.Mode().IsRegular() {
			return nil, fmt.Errorf("无法读取附件「%s」", name)
		}
		if total += info.Size(); total > OutgoingLimit {
			return nil, errors.New("附件总大小超过 25 MB，请减少附件")
		}
		raw, err := os.ReadFile(path)
		if err != nil {
			return nil, fmt.Errorf("无法读取附件「%s」", name)
		}
		media := mime.TypeByExtension(filepath.Ext(name))
		if media == "" {
			media = "application/octet-stream"
		}
		part, _ := parts.CreatePart(textproto.MIMEHeader{
			"Content-Type":              {media},
			"Content-Transfer-Encoding": {"base64"},
			"Content-Disposition":       {mime.FormatMediaType("attachment", map[string]string{"filename": name})},
		})
		writeBase64(part, raw)
	}
	_ = parts.Close()
	return b.Bytes(), nil
}

// writeBase64 writes lines of 76 characters; w is a memory buffer.
func writeBase64(w io.Writer, raw []byte) {
	encoded := base64.StdEncoding.EncodeToString(raw)
	for len(encoded) > 0 {
		n := min(76, len(encoded))
		_, _ = io.WriteString(w, encoded[:n]+"\r\n")
		encoded = encoded[n:]
	}
}

// SendMail 通过 TLS SMTP 发送一封邮件，支持写信、回复和转发。
func SendMail(ctx context.Context, account Account, msg OutgoingMail) (Sent, error) {
	payload, err := BuildRFC5322Message(account.Address, msg, time.Now())
	if err != nil {
		return Sent{}, err
	}
	recipients, err := ParseAddresses(msg.To + "," + msg.Cc + "," + msg.Bcc)
	if err != nil {
		return Sent{}, err
	}
	if err := deliver(ctx, account, recipients, payload); err != nil {
		return Sent{}, err
	}
	sent := Sent{Raw: payload}
	if parsed, err := mail.ReadMessage(bytes.NewReader(payload)); err == nil {
		sent.MessageID = strings.Trim(parsed.Header.Get("Message-ID"), "<>")
	}
	return sent, nil
}

func deliver(ctx context.Context, account Account, recipients []string, payload []byte) error {
	host, port, implicitTLS, err := SMTPServerFor(account)
	if err != nil {
		return err
	}
	tlsCfg := &tls.Config{MinVersion: tls.VersionTLS12, ServerName: host}
	addr := net.JoinHostPort(host, port)
	var conn net.Conn
	if implicitTLS {
		dialer := tls.Dialer{NetDialer: &net.Dialer{Timeout: 10 * time.Second}, Config: tlsCfg}
		conn, err = dialer.DialContext(ctx, "tcp", addr)
	} else {
		dialer := net.Dialer{Timeout: 10 * time.Second}
		conn, err = dialer.DialContext(ctx, "tcp", addr)
	}
	if err != nil {
		return errors.New("无法连接 SMTP 发信服务器，请检查网络或邮箱 SMTP 开关")
	}
	stop := context.AfterFunc(ctx, func() { _ = conn.Close() })
	defer stop()

	client, err := smtp.NewClient(conn, host)
	if err != nil {
		_ = conn.Close()
		return errors.New("SMTP 握手失败")
	}
	defer func() { _ = client.Close() }()

	if !implicitTLS {
		if err := client.StartTLS(tlsCfg); err != nil {
			return errors.New("SMTP STARTTLS 加密握手失败")
		}
	}
	auth := smtp.PlainAuth("", account.Address, account.Secret, host)
	if err := client.Auth(auth); err != nil {
		return errors.New("SMTP 认证失败，请确认已开启 SMTP 服务且授权码有效")
	}
	if err := client.Mail(account.Address); err != nil {
		return errors.New("发件人被服务器拒绝")
	}
	for _, to := range recipients {
		if err := client.Rcpt(to); err != nil {
			return fmt.Errorf("收件人「%s」被服务器拒绝，邮件没有发出", to)
		}
	}
	w, err := client.Data()
	if err != nil {
		return errors.New("无法写入邮件数据")
	}
	if _, err := w.Write(payload); err != nil {
		_ = w.Close()
		return errors.New("发送邮件内容失败")
	}
	if err := w.Close(); err != nil {
		return errors.New("邮件提交失败，请稍后重试")
	}
	_ = client.Quit()
	return nil
}
