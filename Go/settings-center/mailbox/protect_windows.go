package mailbox

import (
	"crypto/aes"
	"crypto/cipher"
	"crypto/rand"
	"encoding/base64"
	"encoding/json"
	"errors"
)

const codeEnvelopeContext = "DotIsle.MailOtp.v1"

// SealCodeEnvelope protects the subject and body during the handoff to the
// native verifier. No credentials or mailbox metadata are sent to the pipe.
func SealCodeEnvelope(subject, body string) (string, error) {
	raw, err := json.Marshal(struct {
		Subject string `json:"subject"`
		Body    string `json:"body"`
	}{subject, body})
	if err != nil {
		return "", err
	}
	defer clear(raw)
	if len(raw) > 12*1024 {
		return "", errors.New("邮件验证码载荷过大")
	}
	secured, err := cryptWithEntropy(raw, true, []byte(codeEnvelopeContext))
	if err != nil {
		return "", err
	}
	return base64.StdEncoding.EncodeToString(secured), nil
}

// SealedPreview caches only ciphertext between draws. The key is ephemeral;
// an active preview is not protected from a process-memory inspection.
type SealedPreview struct {
	cipher cipher.AEAD
	sealed []byte
}

func SealPreview(text string) (*SealedPreview, error) {
	var key [32]byte
	rand.Read(key[:])
	defer clear(key[:])
	block, err := aes.NewCipher(key[:])
	if err != nil {
		return nil, err
	}
	aead, err := cipher.NewGCMWithRandomNonce(block)
	if err != nil {
		return nil, err
	}
	raw := []byte(text)
	defer clear(raw)
	return &SealedPreview{cipher: aead, sealed: aead.Seal(nil, nil, raw, nil)}, nil
}

func (p *SealedPreview) Read(draw func([]byte)) bool {
	raw, err := p.cipher.Open(nil, nil, p.sealed, nil)
	if err != nil {
		return false
	}
	defer clear(raw)
	draw(raw)
	return true
}
