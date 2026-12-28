// Package mailbox 原生 TLS SMTP 发信与回复支持（零外部依赖，直接复用已验证的邮箱账户与授权码）。
package mailbox

import (
	"context"
	"crypto/tls"
	"encoding/base64"
	"errors"
	"fmt"
	"mime"
	"net"
	"net/mail"
	"net/smtp"
	"strings"
	"time"
)

// OutgoingMail 表示一封待发送的新邮件或回复邮件。
type OutgoingMail struct {
	To        string // 收件人邮箱地址
	Subject   string // 邮件主题
	Body      string // 纯文本正文
	InReplyTo string // 回复原邮件的 Message-ID（可选）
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

// BuildRFC5322Message 构造符合 RFC 5322 / UTF-8 MIME 标准的纯文本邮件原文（严格防头注入）。
func BuildRFC5322Message(from string, msg OutgoingMail, now time.Time) ([]byte, error) {
	toAddr, err := mail.ParseAddress(strings.TrimSpace(msg.To))
	if err != nil || toAddr.Address == "" || strings.ContainsAny(toAddr.Address, "\r\n") {
		return nil, errors.New("请填写有效的收件人邮箱地址")
	}
	fromAddr, err := mail.ParseAddress(strings.TrimSpace(from))
	if err != nil || fromAddr.Address == "" || strings.ContainsAny(fromAddr.Address, "\r\n") {
		return nil, errors.New("发件人邮箱地址无效")
	}
	subject := strings.TrimSpace(strings.NewReplacer("\r", " ", "\n", " ").Replace(msg.Subject))
	if subject == "" {
		subject = "（无主题）"
	}
	body := strings.ReplaceAll(strings.ReplaceAll(msg.Body, "\r\n", "\n"), "\r", "\n")
	if strings.TrimSpace(body) == "" {
		return nil, errors.New("请填写邮件正文内容")
	}
	if now.IsZero() {
		now = time.Now().UTC()
	}

	var b strings.Builder
	fmt.Fprintf(&b, "From: <%s>\r\n", fromAddr.Address)
	fmt.Fprintf(&b, "To: <%s>\r\n", toAddr.Address)
	fmt.Fprintf(&b, "Date: %s\r\n", now.Format(time.RFC1123Z))
	fmt.Fprintf(&b, "Subject: %s\r\n", mime.QEncoding.Encode("utf-8", subject))
	if replyID := strings.TrimSpace(strings.NewReplacer("\r", "", "\n", "").Replace(msg.InReplyTo)); replyID != "" {
		if !strings.HasPrefix(replyID, "<") {
			replyID = "<" + replyID + ">"
		}
		fmt.Fprintf(&b, "In-Reply-To: %s\r\n", replyID)
		fmt.Fprintf(&b, "References: %s\r\n", replyID)
	}
	b.WriteString("MIME-Version: 1.0\r\n")
	b.WriteString("Content-Type: text/plain; charset=UTF-8\r\n")
	b.WriteString("Content-Transfer-Encoding: base64\r\n")
	b.WriteString("\r\n")
	encoded := base64.StdEncoding.EncodeToString([]byte(body))
	for i := 0; i < len(encoded); i += 76 {
		end := i + 76
		if end > len(encoded) {
			end = len(encoded)
		}
		b.WriteString(encoded[i:end])
		b.WriteString("\r\n")
	}
	return []byte(b.String()), nil
}

// SendMail 通过 TLS SMTP 发送一封邮件，支持直接写信和回复。
func SendMail(ctx context.Context, account Account, msg OutgoingMail) error {
	host, port, implicitTLS, err := SMTPServerFor(account)
	if err != nil {
		return err
	}
	toAddr, err := mail.ParseAddress(strings.TrimSpace(msg.To))
	if err != nil || toAddr.Address == "" {
		return errors.New("请填写有效的收件人邮箱地址")
	}
	payload, err := BuildRFC5322Message(account.Address, msg, time.Now())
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
	if err := client.Rcpt(toAddr.Address); err != nil {
		return errors.New("收件人地址被服务器拒绝")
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
