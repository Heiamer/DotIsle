package mailbox

import (
	"bytes"
	"encoding/base64"
	"encoding/json"
	"testing"
)

func TestCodeEnvelopeEncryptsSubjectAndBodyForTheMailReceiver(t *testing.T) {
	subject, body := "fixture-only subject", "验证码：004812"
	encoded, err := SealCodeEnvelope(subject, body)
	if err != nil {
		t.Fatal(err)
	}
	secured, err := base64.StdEncoding.DecodeString(encoded)
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Contains(secured, []byte(subject)) || bytes.Contains(secured, []byte("004812")) {
		t.Fatal("mail IPC contains plaintext")
	}
	if _, err := crypt(secured, false); err == nil {
		t.Fatal("mail envelope opened without its application context")
	}
	raw, err := cryptWithEntropy(secured, false, []byte(codeEnvelopeContext))
	if err != nil {
		t.Fatal(err)
	}
	defer clear(raw)
	var opened map[string]string
	if err := json.Unmarshal(raw, &opened); err != nil || len(opened) != 2 || opened["subject"] != subject || opened["body"] != body {
		t.Fatal("mail recipient decrypted an unexpected payload")
	}
}

func TestPreviewRetainsOnlyAuthenticatedCiphertext(t *testing.T) {
	const text = "fixture-only body matches a locally decrypted preview 004812"
	preview, err := SealPreview(text)
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Contains(preview.sealed, []byte("004812")) || bytes.Contains(preview.sealed, []byte("fixture-only")) {
		t.Fatal("preview retained plaintext")
	}
	var temporary []byte
	if !preview.Read(func(raw []byte) {
		if string(raw) != text {
			t.Error("decrypted preview does not match")
		}
		temporary = raw
	}) || !bytes.Equal(temporary, make([]byte, len(text))) {
		t.Fatal("draw buffer was not cleared")
	}
	preview.sealed[len(preview.sealed)-1] ^= 1
	if preview.Read(func([]byte) { t.Error("tampered preview was drawn") }) {
		t.Fatal("tampered ciphertext was accepted")
	}
}
