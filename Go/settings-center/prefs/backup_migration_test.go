package prefs

import (
	"bytes"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestDefaultBackupFilenameHasDate(t *testing.T) {
	got := DefaultBackupFilename(time.Date(2026, 12, 21, 10, 30, 0, 0, time.UTC))
	if got != "dotisle-backup-20261221.json" {
		t.Fatalf("unexpected default backup filename: %q", got)
	}
}

func TestStrictSensitiveStrippingAndCredentialHints(t *testing.T) {
	dir := t.TempDir()
	dirty := `{
		"SettingsTheme": "Dark",
		"ProgressBarThumb": "Cookie",
		"MailExtensionEnabled": true,
		"AiQuotaMonitor": {"enabled": true, "claude": true},
		"mailAuthCode": "mail-secret-1234",
		"imapPassword": "imap-secret-5678",
		"openaiApiKey": "sk-live-secret-999999",
		"sessionCookie": "session=abc123def; HttpOnly",
		"dpapiCipher": "AQAAANCMnd8BFdERjHoAwE/Cl+sAAAAsecret",
		"thirdPartyConfig": "{\"secret\":\"raw-thirdparty-cfg\"}",
		"loginState": "secret-login-state",
		"logPath": "C:\\Users\\demo\\AppData\\Local\\Temp\\debug.log",
		"cacheDir": "/tmp/dotisle-cache/data",
		"MailAccounts": [
			{"id":"m1","name":"Work","imapHost":"imap.example.org","imapPort":993,"imapPassword":"nested-imap-pw","extraSecret":"drop-me"}
		],
		"AiQuotaSources": [
			{"id":"q1","name":"MyRelay","provider":"openai","enabled":true,"url":"https://relay.example.org?api_key=url-leak","rawConfig":"drop-raw"}
		],
		"CalendarSources": [
			{"id":"c1","name":"Cal","enabled":true,"url":"https://cal.example.org/private-secret/basic.ics"}
		]
	}`
	if err := os.WriteFile(filepath.Join(dir, "settings.json"), []byte(dirty), 0o644); err != nil {
		t.Fatal(err)
	}

	dest := filepath.Join(dir, DefaultBackupFilename(time.Now()))
	exp, err := ExportConfigBackup(dir, dest, ExportBackupOptions{})
	if err != nil {
		t.Fatalf("ExportConfigBackup failed: %v", err)
	}
	if exp.StrippedSensitiveCount < 13 {
		t.Fatalf("expected >= 13 stripped items, got %d", exp.StrippedSensitiveCount)
	}
	body := string(exp.JSON)
	for _, secret := range []string{
		"mail-secret-1234", "imap-secret-5678", "sk-live-secret-999999",
		"session=abc123def", "AQAAANCMnd8BFdERjHoAwE", "raw-thirdparty-cfg",
		"secret-login-state", "debug.log", "/tmp/dotisle-cache",
		"nested-imap-pw", "drop-me", "url-leak", "drop-raw", "private-secret",
	} {
		if strings.Contains(body, secret) {
			t.Fatalf("sensitive string leaked into backup JSON: %q", secret)
		}
	}
	if !strings.Contains(body, `"ProgressBarThumb": "Cookie"`) {
		t.Fatalf("benign ProgressBarThumb='Cookie' should be preserved")
	}
	if len(exp.StrippedCategories) == 0 {
		t.Fatal("expected non-empty StrippedCategories")
	}
	if len(exp.ReenterCredentials) < 3 {
		t.Fatalf("expected >= 3 reenter credentials, got %+v", exp.ReenterCredentials)
	}
}

func TestClipboardModesAndImageSecurityDefenses(t *testing.T) {
	srcDir := t.TempDir()
	dstDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{"SettingsTheme":"Dark"}`), 0o644)
	clipJSON := `[
		{"id":"c1","text":"Normal text","pinned":true,"copiedAt":1700000001},
		{"id":"c2","text":"sk-secret-clipboard-key-12345","pinned":false,"copiedAt":1700000002},
		{"id":"c3","text":"Image clip","imagePath":"clipboard_images/ok.png","pinned":false,"copiedAt":1700000003},
		{"id":"c4","text":"Bad path","imagePath":"../escape.png","pinned":false,"copiedAt":1700000004}
	]`
	_ = os.WriteFile(filepath.Join(srcDir, "clipboard_history.json"), []byte(clipJSON), 0o644)
	imgDir := filepath.Join(srcDir, "clipboard_images")
	_ = os.MkdirAll(imgDir, 0o755)
	validPNG := []byte{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 1, 2, 3}
	_ = os.WriteFile(filepath.Join(imgDir, "ok.png"), validPNG, 0o644)
	_ = os.WriteFile(filepath.Join(imgDir, "corrupt.png"), []byte("NOT_PNG_BYTES"), 0o644)
	hugePNG := append([]byte{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, bytes.Repeat([]byte{'X'}, MaxSingleClipboardImageBytes+64)...)
	_ = os.WriteFile(filepath.Join(imgDir, "huge.png"), hugePNG, 0o644)

	// 1. Without clipboard
	expOff, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{IncludeClipboard: false})
	if err != nil {
		t.Fatalf("export without clipboard failed: %v", err)
	}
	if strings.Contains(string(expOff.JSON), `"clipboard"`) {
		t.Fatal("backup must not contain clipboard when IncludeClipboard=false")
	}

	// 2. With clipboard + images
	expOn, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{IncludeClipboard: true, IncludeClipboardImages: true})
	if err != nil {
		t.Fatalf("export with clipboard failed: %v", err)
	}
	if expOn.ClipboardEntryCount != 3 {
		t.Fatalf("expected 3 sanitized clipboard entries, got %d", expOn.ClipboardEntryCount)
	}
	if strings.Contains(string(expOn.JSON), "sk-secret-clipboard-key-12345") {
		t.Fatal("sensitive clipboard entry leaked")
	}
	if expOn.ClipboardImageCount != 1 || expOn.SkippedImageCount < 2 {
		t.Fatalf("expected 1 valid image and >=2 skipped, got valid=%d skipped=%d", expOn.ClipboardImageCount, expOn.SkippedImageCount)
	}

	// 3. Import into dstDir
	imp, err := ImportConfigBackupBytes(dstDir, expOn.JSON, -1)
	if err != nil {
		t.Fatalf("import failed: %v", err)
	}
	if imp.ClipboardRestoredCount != 3 || imp.ClipboardImageRestoredCount != 1 {
		t.Fatalf("unexpected restore counts: %+v", imp)
	}
	gotImg, err := os.ReadFile(filepath.Join(dstDir, "clipboard_images", "ok.png"))
	if err != nil || !bytes.Equal(gotImg, validPNG) {
		t.Fatalf("restored PNG mismatch: err=%v", err)
	}

	// 4. Reject path traversal attack in crafted backup
	evilSettings := map[string]any{"SettingsTheme": "Dark"}
	evilClip := map[string]any{
		"entries": []any{map[string]any{"id": "e1", "text": "x", "imagePath": "../pwn.png"}},
		"images":  []any{map[string]any{"name": "../pwn.png", "dataBase64": base64.StdEncoding.EncodeToString(validPNG)}},
	}
	evilBundle, _ := json.Marshal(map[string]any{
		"schemaVersion": 1,
		"appVersion":    MigrationAppVersion,
		"exportedAt":    "2026-12-21T00:00:00Z",
		"checksum":      ComputeBackupPayloadChecksum(evilSettings, nil, evilClip),
		"settings":      evilSettings,
		"clipboard":     evilClip,
	})
	if _, err := ImportConfigBackupBytes(dstDir, evilBundle, -1); err == nil {
		t.Fatal("expected path traversal backup to be rejected")
	}
	if _, err := os.Stat(filepath.Join(dstDir, "pwn.png")); !os.IsNotExist(err) {
		t.Fatal("path traversal wrote escaped file")
	}
}

func TestCorruptedBackupRejectionZeroDestruction(t *testing.T) {
	dir := t.TempDir()
	orig := []byte(`{"SettingsTheme":"Dark","CompactWidth":300}` + "\n")
	_ = os.WriteFile(filepath.Join(dir, "settings.json"), orig, 0o644)

	cases := []struct {
		name string
		raw  string
	}{
		{"truncated", `{"schemaVersion":1,"settings":{`},
		{"futureSchema", `{"schemaVersion":99,"appVersion":"9.0","exportedAt":"2026-12-21T00:00:00Z","checksum":"0000000000000000000000000000000000000000000000000000000000000000","settings":{}}`},
		{"badChecksum", `{"schemaVersion":1,"appVersion":"5.6.3","exportedAt":"2026-12-21T00:00:00Z","checksum":"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff","settings":{"SettingsTheme":"Light"}}`},
	}
	for _, tc := range cases {
		if _, err := ImportConfigBackupBytes(dir, []byte(tc.raw), -1); err == nil {
			t.Fatalf("case %s should have been rejected", tc.name)
		}
	}
	after, _ := os.ReadFile(filepath.Join(dir, "settings.json"))
	if !bytes.Equal(orig, after) {
		t.Fatalf("existing settings.json mutated after rejected imports")
	}
}

func TestTransactionalCrashRollbackAndStartupLoadRecovery(t *testing.T) {
	dir := t.TempDir()
	origSettings := []byte(`{"SettingsTheme":"Light","CompactWidth":280}` + "\n")
	origPrefs := []byte(`{"schema":3,"dark":false,"monet":true,"seed":4811605,"backgrounds":[]}` + "\n")
	origClip := []byte(`[{"id":"old","text":"old clip"}]` + "\n")
	_ = os.WriteFile(filepath.Join(dir, "settings.json"), origSettings, 0o644)
	_ = os.WriteFile(filepath.Join(dir, "preferences.json"), origPrefs, 0o644)
	_ = os.WriteFile(filepath.Join(dir, "clipboard_history.json"), origClip, 0o644)

	srcDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{"SettingsTheme":"Dark","CompactWidth":380}`), 0o644)
	_ = os.WriteFile(filepath.Join(srcDir, "preferences.json"), []byte(`{"schema":3,"dark":true,"monet":false,"seed":4811605}`), 0o644)
	_ = os.WriteFile(filepath.Join(srcDir, "clipboard_history.json"), []byte(`[{"id":"new","text":"new clip"}]`), 0o644)

	exp, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{IncludeClipboard: true})
	if err != nil {
		t.Fatalf("export failed: %v", err)
	}

	// 1. Mid-transaction injected crash after file 0 (settings.json)
	imp, err := ImportConfigBackupBytes(dir, exp.JSON, 1)
	if err == nil || !imp.TransactionRolledBack {
		t.Fatalf("expected rollback on injected mid-transaction failure, got err=%v imp=%+v", err, imp)
	}
	if got, _ := os.ReadFile(filepath.Join(dir, "settings.json")); !bytes.Equal(got, origSettings) {
		t.Fatalf("settings.json not rolled back")
	}
	if got, _ := os.ReadFile(filepath.Join(dir, "preferences.json")); !bytes.Equal(got, origPrefs) {
		t.Fatalf("preferences.json not preserved")
	}

	// 2. Simulate hard crash leaving committing journal + .bak + corrupted preferences.json,
	//    then verify prefs.Load() automatically rolls back BEFORE reading preferences.json!
	bakDir := filepath.Join(dir, MigrationBackupDirName)
	stgDir := filepath.Join(dir, MigrationStagingDirName)
	_ = os.MkdirAll(bakDir, 0o755)
	_ = os.MkdirAll(stgDir, 0o755)
	stage0 := []byte(`{"SettingsTheme":"Dark"}`)
	stage1 := []byte(`{"schema":3,"dark":true}`)
	orphanBytes := []byte("partial")
	_ = os.WriteFile(filepath.Join(bakDir, "bak-0.bak"), origSettings, 0o644)
	_ = os.WriteFile(filepath.Join(bakDir, "bak-1.bak"), origPrefs, 0o644)
	_ = os.WriteFile(filepath.Join(stgDir, "stage-0.bin"), stage0, 0o644)
	_ = os.WriteFile(filepath.Join(stgDir, "stage-1.bin"), stage1, 0o644)
	_ = os.WriteFile(filepath.Join(stgDir, "stage-2.bin"), orphanBytes, 0o644)
	_ = os.WriteFile(filepath.Join(dir, "settings.json"), []byte(`{"corrupted_half":`), 0o644)
	_ = os.WriteFile(filepath.Join(dir, "preferences.json"), []byte(`{"corrupted_prefs":`), 0o644)
	_ = os.MkdirAll(filepath.Join(dir, "clipboard_images"), 0o755)
	_ = os.WriteFile(filepath.Join(dir, "clipboard_images", "orphan.png"), orphanBytes, 0o644)
	shaHex := func(b []byte) string {
		s := sha256.Sum256(b)
		return hex.EncodeToString(s[:])
	}
	journal := fmt.Sprintf(`{
		"version": 1,
		"state": "committing",
		"startedAt": "2026-12-21T00:00:00Z",
		"files": [
			{"relativePath": "settings.json", "existedBefore": true, "backupName": "bak-0.bak", "backupSha256": %q, "stagingName": "stage-0.bin", "stagingSha256": %q},
			{"relativePath": "preferences.json", "existedBefore": true, "backupName": "bak-1.bak", "backupSha256": %q, "stagingName": "stage-1.bin", "stagingSha256": %q},
			{"relativePath": "clipboard_images/orphan.png", "existedBefore": false, "backupName": "", "backupSha256": "", "stagingName": "stage-2.bin", "stagingSha256": %q}
		]
	}`, shaHex(origSettings), shaHex(stage0), shaHex(origPrefs), shaHex(stage1), shaHex(orphanBytes))
	_ = os.WriteFile(filepath.Join(dir, MigrationJournalFileName), []byte(journal), 0o644)

	loaded, rec, err := LoadWithRecovery(filepath.Join(dir, "preferences.json"))
	if err != nil {
		t.Fatalf("prefs.LoadWithRecovery should recover and succeed, got error: %v", err)
	}
	if !rec.HadPendingTransaction || !rec.Recovered {
		t.Fatalf("expected startup recovery metadata to report recovered=true, got %+v", rec)
	}
	if loaded.Dark != false || loaded.Schema != 3 {
		t.Fatalf("loaded preferences did not match rolled-back original: %+v", loaded)
	}
	if got, _ := os.ReadFile(filepath.Join(dir, "settings.json")); !bytes.Equal(got, origSettings) {
		t.Fatalf("settings.json was not rolled back by prefs.Load startup hook")
	}
	if _, err := os.Stat(filepath.Join(dir, "clipboard_images", "orphan.png")); !os.IsNotExist(err) {
		t.Fatalf("orphan partial file was not removed")
	}
	if _, err := os.Stat(filepath.Join(dir, MigrationJournalFileName)); !os.IsNotExist(err) {
		t.Fatalf("journal file was not cleaned up")
	}
}

func TestCanonicalJSONMatchesSharedGoldenVector(t *testing.T) {
	raw := []byte(`{
		"CustomLabel": "R&D <beta> \"quoted\" \t\n 🎵🏝️ 点屿",
		"CustomRatio": 1000000.5,
		"TinyNum": 1e-8,
		"HugeNum": 1.5e25,
		"NegZero": -0.0,
		"EmptyObj": {},
		"EmptyArr": [],
		"NullVal": null
	}`)
	parsed, err := parseJSONStrict(raw)
	if err != nil {
		t.Fatalf("parseJSONStrict failed: %v", err)
	}
	settings := parsed.(map[string]any)
	var buf bytes.Buffer
	appendCanonicalJSON(&buf, settings)
	expected := `{"CustomLabel":"R&D <beta> \"quoted\" \t\n 🎵🏝️ 点屿","CustomRatio":1000000.5,"EmptyArr":[],"EmptyObj":{},"HugeNum":1.5e+25,"NegZero":0,"NullVal":null,"TinyNum":1e-8}`
	if buf.String() != expected {
		t.Fatalf("canonical JSON mismatch:\n got: %s\nwant: %s", buf.String(), expected)
	}
	gotCS := ComputeBackupPayloadChecksum(settings, nil, nil)
	sum := sha256.Sum256([]byte(`{"settings":` + expected + `}`))
	wantCS := hex.EncodeToString(sum[:])
	if gotCS != wantCS {
		t.Fatalf("checksum mismatch: got %s want %s", gotCS, wantCS)
	}
}

func TestAdversarialDLPClipboardAndOrdinaryKeys(t *testing.T) {
	dir := t.TempDir()
	_ = os.WriteFile(filepath.Join(dir, "settings.json"), []byte(`{
		"SettingsTheme": "Dark",
		"CustomNote": "password=Hunter2!",
		"MemoBearer": "Authorization: Bearer super_secret_token_999",
		"MemoBasic": "Authorization: Basic dXNlcjpwYXNz",
		"MemoCookie": "Cookie: sid=abcdef123456; path=/",
		"MemoOAuth": "https://x/cb?access_token=topsecret",
		"MemoEnv": "OPENAI_API_KEY=sk-proj-abc123456789",
		"CustomColonPwd": "password: ColonHunter2!",
		"CustomColonApi": "api_key: plain-api-secret-123",
		"CustomHyphenColon": "x-api-key: sk-xxx",
		"CustomDotSecretEq": "api.secret=\"top\"",
		"CustomHyphenEq": "x-api-key=hyphen-eq-secret-999",
		"CustomDotQuote": "db.password: \"dot-quoted-pass\"",
		"CustomQuotedKey": "\"client-secret\": 'quoted-client-sec'",
		"CustomCamelCombo": "const accessToken = \"camel-access-T1\"; clientSecret: \"camel-client-T2\"; refreshToken=camel-refresh-T3; secretValue=sec-P5",
		"CustomCamelAccess": "const accessToken = \"camel-access-single\"",
		"CustomCamelClientSec": "clientSecret: \"camel-client-single\"",
		"CustomCamelRefresh": "refreshToken=camel-refresh-single",
		"CustomCamelSecVal": "secretValue=sec-single-P5",
		"CustomCamelApiKey": "apiKey: \"camel-apikey-123\"",
		"CustomPascalApiKey": "APIKey = \"pascal-apikey-456\"",
		"CustomCamelAuthTok": "authToken: 'camel-authtok-789'",
		"CustomCamelSessTok": "sessionToken=camel-sesstok-111",
		"CustomCamelPrivKey": "privateKey: \"camel-privkey-222\"",
		"CustomCamelUserPwd": "userPassword = \"camel-userpwd-333\"",
		"CustomCamelDbCred": "dbCredential: \"camel-dbcred-444\"",
		"CustomCamelBearer": "bearerToken=camel-bearer-555",
		"CustomCamelCsrf": "csrfToken: \"camel-csrf-666\"",
		"CustomCamelPassphrase": "sshPassphrase = \"camel-passphrase-777\"",
		"CustomPascalOAuth": "OAuthToken: \"pascal-oauth-888\"",
		"CustomDerivedApiKeyHash": "apiKeyHash = \"drv-apikey-hash-1\"",
		"CustomDerivedApiKeyVal": "apiKeyValue: \"drv-apikey-val-2\"",
		"CustomDerivedApiKeyEnc": "apiKeyEncoded=drv-apikey-enc-3",
		"CustomDerivedApiKeyB64": "apiKeyB64: \"drv-apikey-b64-4\"",
		"CustomDerivedApiKeyRaw": "APIKeyRaw = \"drv-apikey-raw-5\"",
		"CustomDerivedApiKeySnake": "api_key_value=drv-apikey-snake-6",
		"CustomDerivedApiKeyUpper": "API_KEY_HASH=drv-apikey-upper-7",
		"CustomDerivedPrivKeyVal": "privateKeyValue: \"drv-priv-val-8\"",
		"CustomDerivedPrivKeyHash": "privateKeyHash=drv-priv-hash-9",
		"CustomDerivedSignKeyVal": "signingKeyValue: \"drv-sign-val-10\"",
		"CustomDerivedEncKeyVal": "encryptionKeyValue: \"drv-enc-val-11\"",
		"CustomDerivedAccKeyVal": "accessKeyValue: \"drv-acc-val-12\"",
		"CustomEscJsonAccess": "{\\\"accessToken\\\":\\\"esc-json-access-1\\\"}",
		"CustomEscJsonSecret": "{\\\"clientSecret\\\":\\\"esc-json-secret-2\\\"}",
		"CustomEscJsonRefresh": "{\\\"refreshToken\\\":\\\"esc-json-refresh-3\\\"}",
		"CustomEscQuoteDq": "accessToken = \"a\\\"MARK_DQ_ESC_4\"",
		"CustomEscQuoteSq": "accessToken = 'a\\'MARK_SQ_ESC_5'",
		"CustomVerAccess": "accessTokenV2 = \"ver-access-v2\"",
		"CustomVerRefresh": "refreshToken_v2: \"ver-refresh-v2\"",
		"CustomVerId": "idTokenV1=ver-id-v1",
		"CustomVerClientSec": "clientSecretV2: \"ver-clientsec-v2\"",
		"CustomVerApiKey": "apiKeyV2 = \"ver-apikey-v2\"",
		"CustomVerSecVal": "secretValueV2=ver-secval-v2",
		"CustomVerPwdHash": "passwordHashV2: \"ver-pwdhash-v2\"",
		"CustomVerGetPwd": "getUserPasswordV2 = \"ver-getpwd-v2\"",
		"CustomRootAuthVal": "authValue: \"root-auth-val\"",
		"CustomRootSessVal": "sessionValue=root-sess-val",
		"CustomRootPassHash": "passHash: \"root-pass-hash\"",
		"CustomUnsepSecVal": "secretvalue=unsep-sec-val",
		"CustomUnsepPwdHash": "passwordhash=unsep-pwd-hash",
		"CustomOpOrAssign": "accessToken ||= \"op-or-assign-sec\"",
		"CustomOpPlusAssign": "accessToken += \"op-plus-assign-sec\"",
		"CustomVtSpace": "accessToken=a\u000bMARK_VT_SECRET_8",
		"CustomFfSpace": "accessToken=a\u000cMARK_FF_SECRET_9",
		"CustomWeakBasicAuthReal": "basicAuth=b64RealBasicCred99",
		"CustomWeakUserSessReal": "userSession=sess_real_secret",
		"CustomR5Chained1": "tokenValueHash=r5-chain-1",
		"CustomR5Chained2": "secretValueEncoded=r5-chain-2",
		"CustomR5Chained3": "secretValueBase64=r5-chain-3",
		"CustomR5Chained4": "passwordHashValue=r5-chain-4",
		"CustomR5Chained5": "passwordHashEncoded=r5-chain-5",
		"CustomR5Chained6": "accessTokenValueHash=r5-chain-6",
		"CustomR5Chained7": "apiKeyHashValue=r5-chain-7",
		"CustomR5Chained8": "apiKeyValueEncoded=r5-chain-8",
		"CustomR5Chained9": "apiKeyBase64Encoded=r5-chain-9",
		"CustomR5Chained10": "privateKeyHashValue=r5-chain-10",
		"CustomR5Chained11": "authValueEncoded=r5-chain-11",
		"CustomR5Chained12": "sessionValueHash=r5-chain-12",
		"CustomR5Chained13": "passHashValue=r5-chain-13",
		"CustomR5Chained14": "authorizationHeaderValue=r5-chain-14",
		"CustomR5Chained15": "cookieValueEncoded=r5-chain-15",
		"CustomR5Chained16": "secretvaluehash=r5-chain-16",
		"CustomR5Chained17": "apikeyValueHash=r5-chain-17",
		"CustomR5Weak1": "activeSession=\"s:opaque-r5-w1\"",
		"CustomR5Weak2": "currentSession=\"s:opaque-r5-w2\"",
		"CustomR5Weak3": "lastSession=\"s:opaque-r5-w3\"",
		"CustomR5Weak4": "newSession=\"s:opaque-r5-w4\"",
		"CustomR5Weak5": "enableAuth=\"s:opaque-r5-w5\"",
		"CustomR5Weak6": "useAuth=\"s:opaque-r5-w6\"",
		"CustomR5Weak7": "autoAuth=\"s:opaque-r5-w7\"",
		"CustomR5Weak8": "requireAuth=\"s:opaque-r5-w8\"",
		"CustomR5Weak9": "hasSession=\"s:opaque-r5-w9\"",
		"CustomR5Weak10": "isAuth=\"s:opaque-r5-w10\"",
		"CustomR5StrongStatus": "password=required; apiKey=default; accessToken=always; basicAuthValue=optional; userSessionValue=prompt",
		"CustomR5Ver1": "accessTokenVersion2=r5-ver-1",
		"CustomR5Ver2": "accessTokenVer2=r5-ver-2",
		"CustomR5Ver3": "accessTokenRev2=r5-ver-3",
		"CustomR5Ver4": "accessTokenV2_0=r5-ver-4",
		"CustomR5Ver5": "apiKeyVersion2Hash=r5-ver-5",
		"CustomR5Ver6": "accessTokenV2.0=r5-ver-dot",
		"CustomR5BacktickEsc": "accessToken = \u0060a\\\u0060MARK_BT_ESC_R5\u0060",
		"CustomR5Vocab1": "apiKeyEncrypted=r5-voc-1",
		"CustomR5Vocab2": "privateKeyEncrypted=r5-voc-2",
		"CustomR5Vocab3": "secretValueEncrypted=r5-voc-3",
		"CustomR5Vocab4": "tokenEncrypted=r5-voc-4",
		"CustomR5Vocab5": "apiKeyCiphertext=r5-voc-5",
		"CustomR5Vocab6": "passwordHashProtected=r5-voc-6",
		"CustomR5Vocab7": "authorizationCode=r5-voc-7",
		"CustomR5Vocab8": "authorizationCodeValue=r5-voc-8",
		"CustomR5Vocab9": "verificationCode=r5-voc-9",
		"CustomR5Vocab10": "apiKeys=r5-voc-10",
		"CustomR5Vocab11": "secrets=r5-voc-11",
		"CustomR5Vocab12": "tokens=r5-voc-12",
		"CustomR5Vocab13": "passcode=r5-voc-13",
		"CustomR5Vocab14": "bearerJwt=r5-voc-14",
		"CustomR5Vocab15": "bearerjwt=r5-voc-15",
		"CustomR5Vocab16": "apiKeySealed=r5-voc-16",
		"CustomR5Vocab17": "privateKeyWrapped=r5-voc-17",
		"CustomR5Vocab18": "tokenHmac=r5-voc-18",
		"CustomR5Vocab19": "secretSignature=r5-voc-19",
		"CustomR5Vocab20": "apiKeySig=r5-voc-20",
		"CustomR5Vocab21": "passphrases=r5-voc-21",
		"CustomR5Vocab22": "apikeyvaluehash=r5-voc-22; authorizationheadervalue=r5-voc-23; secretvaluesealed=r5-voc-24",
		"CustomR5Op1": "accessToken -= \"r5-op-minus\"",
		"CustomR5Op2": "accessToken *= \"r5-op-mul\"",
		"CustomR5Op3": "accessToken <<= \"r5-op-shl\"",
		"CustomR5Op4": "accessToken %= \"r5-op-mod\"",
		"CustomR6Metric1": "maxSession=\"s:opaque-r6-m1\"",
		"CustomR6Metric2": "maxAuth=\"opaque-r6-m2\"",
		"CustomR6Metric3": "totalSession:\"s:opaque-r6-m3\"",
		"CustomR6Metric4": "maxActiveSession=\"s:opaque-r6-m4\"",
		"CustomR6Metric5": "totalUserSession=\"s:opaque-r6-m5\"",
		"CustomR6Metric6": "tokens=\"opaque-r6-tok-list\"",
		"CustomR6Metric7": "maxTokens=\"s:opaque-r6-mt1\"",
		"CustomR6Metric8": "totalTokens=\"opaque-r6-mt2\"",
		"CustomR6Metric9": "maxSessions=\"s:opaque-r6-ms1\"",
		"CustomR6Metric10": "maxConcurrentSessions=\"s:opaque-r6-ms2\"",
		"CustomR6Metric11": "timeoutSession=\"opaque-r6-ts1\"",
		"CustomR6Metric12": "retryAuth=\"opaque-r6-ra1\"",
		"CustomR6ProtPayload": "passwordProtected=\"enc:r6-prot-payload\"",
		"CustomR6Carrier1": "apiKeyDecrypted=r6-dec-1",
		"CustomR6Carrier2": "secretValueDecrypted=r6-dec-2",
		"CustomR6Carrier3": "passwordDecrypted=r6-dec-3",
		"CustomR6Carrier4": "tokenDecrypted=r6-dec-4",
		"CustomR6Carrier5": "apiKeyDecoded=r6-dec-5",
		"CustomR6Carrier6": "tokenDecoded=r6-dec-6",
		"CustomR6Carrier7": "secretValueUnmasked=r6-unm-1",
		"CustomR6Carrier8": "passwordUnmasked=r6-unm-2",
		"CustomR6Carrier9": "secretValueSerialized=r6-ser-1",
		"CustomR6Carrier10": "passwordHashSalted=r6-salt-1",
		"CustomR6Carrier11": "secretValueDeserialized=r6-deser-1",
		"CustomR6Carrier12": "passwordHashUnsalted=r6-unsalt-1",
		"CustomR6Carrier13": "apiKeyUnsealed=r6-unseal-1",
		"CustomR6Carrier14": "privateKeyUnwrapped=r6-unwrap-1",
		"CustomR6Carrier15": "passwordUnprotected=r6-unprot-1",
		"CustomR6Carrier16": "apiKeyCleartext=r6-clear-1",
		"CustomR6Carrier17": "secretBodies=r6-bodies-1",
		"CustomR6Carrier18": "apiKeyExported=r6-exp-1",
		"CustomR6Carrier19": "passwordDumped=r6-dump-1",
		"CustomR6Plural1": "secretValues=r6-plu-1",
		"CustomR6Plural2": "passwordHashes=r6-plu-2",
		"CustomR6Plural3": "apiKeyValues=r6-plu-3",
		"CustomR6Plural4": "tokenValues=r6-plu-4",
		"CustomR6Code1": "backupCode=r6-code-1",
		"CustomR6Code2": "backupCodes=r6-code-2",
		"CustomR6Code3": "resetCode=r6-code-3",
		"CustomR6Code4": "confirmationCode=r6-code-4",
		"CustomR6Code5": "inviteCode=r6-code-5",
		"CustomR6Code6": "activationCode=r6-code-6",
		"CustomR6Code7": "unlockCode=r6-code-7",
		"CustomR6Code8": "challengeCode=r6-code-8",
		"CustomR6Code9": "oneTimeCode=r6-code-9",
		"CustomR6Code10": "twoFactorCode=r6-code-10",
		"CustomR6Code11": "2faCode=r6-code-11",
		"CustomR6Code12": "backupcode=r6-code-12",
		"CustomR6Code13": "resetcodes=r6-code-13",
		"CustomR6Code14": "onetimecodes=r6-code-14",
		"CustomR6Ver1": "accessTokenRelease2=r6-ver-rel2",
		"CustomR6Ver2": "accessTokenBuild7=r6-ver-bld7",
		"CustomR6Ver3": "accessTokenV2Beta=r6-ver-v2beta",
		"CustomR6Ver4": "accessTokenVer2Final=r6-ver-v2fin",
		"CustomR6Ver5": "accessTokenVersion2Patch1=r6-ver-v2p1",
		"CustomR6Ver6": "accessToken_v2beta1=r6-ver-g1",
		"CustomR6Ver7": "accessToken_ver2final=r6-ver-g2",
		"CustomR6Ver8": "accessToken_version2patch1=r6-ver-g3",
		"CustomR6Ver9": "accessToken_v2_0_rc1=r6-ver-g4",
		"CustomR6Ver10": "accessToken_v2.0-beta.1=r6-ver-g5",
		"CustomR6Ver11": "accessTokenBld7=r6-ver-g6",
		"CustomR6Ver12": "accessTokenStable2=r6-ver-g7",
		"CustomR7TokMetric1": "minToken=\"s:opaque-r7-mint1\"",
		"CustomR7TokMetric2": "maxCookies=\"s:opaque-r7-mc1\"",
		"CustomR7TokMetric3": "policyToken=\"s:opaque-r7-pt1\"",
		"CustomR7TokMetric4": "policyTokens=\"s:opaque-r7-pt2\"",
		"CustomR7TokMetric5": "totalCookies=\"s:opaque-r7-tc1\"",
		"CustomR7TokMetric6": "budgetToken=\"s:opaque-r7-bt1\"",
		"CustomR7TokMetric7": "maxTokenValue=\"s:opaque-r7-mtv1\"",
		"CustomR7TokMetric8": "maxCookieValue=\"s:opaque-r7-mcv1\"",
		"CustomR7TokMetric9": "maxTokenValueHash=\"s:opaque-r7-mtvh1\"",
		"CustomR7TokMetric10": "cookies=\"s:opaque-r7-cks1\"",
		"CustomR7TokMetric11": "policyCookie=\"s:opaque-r7-pc1\"",
		"CustomR7TokMetric12": "policyCookies=\"s:opaque-r7-pcs1\"",
		"CustomR7TokMetric13": "cookiePolicy=\"s:opaque-r7-cp1\"",
		"CustomR7TokMetric14": "cookiePolicyValue=\"s:opaque-r7-cpv1\"",
		"CustomR7Payload1": "passwordHmac=r7-hmac-secret",
		"CustomR7Payload2": "apiKeySerialized=r7-ser-secret",
		"CustomR7Payload3": "apiKeyEncoded=r7-enc-secret",
		"CustomR7Payload4": "apiKeyCiphertext=\"opaque-ct-r7-1\"",
		"CustomR7Payload5": "tokenDecrypted=\"tok-live-r7-1\"",
		"CustomR7Payload6": "secretValueUnmasked=\"sec-unm-r7-1\"",
		"CustomR7Payload7": "passwordHash=\"sha256-r7-real\"",
		"CustomR7Payload8": "tokenDigest=\"dig-r7-real\"",
		"CustomR7PluralPayload1": "apiKeyCiphertexts=\"enc:r7-plural-ct-1\"",
		"CustomR7PluralPayload2": "passwordHmacs=\"s:opaque-r7-plural-hmac\"",
		"CustomR7PluralPayload3": "tokenSignatures=\"s:opaque-r7-plural-sig\"",
		"CustomR7PluralPayload4": "tokenSigs=\"s:opaque-r7-plural-sigs\"",
		"CustomR7PluralPayload5": "apiKeyCiphers=\"enc:r7-plural-cipher-1\"",
		"CustomR7StrictCore1": "password=true",
		"CustomR7StrictCore2": "apiKey=false",
		"CustomR7StrictCore3": "secret=true",
		"CustomR7StrictCore4": "accessToken=false",
		"CustomR7StrictPin1": "pinCode=123456",
		"CustomR7StrictPin2": "otpCode=654321",
		"CustomR7BadNum1": "maxSession=\"1__000\"",
		"CustomR7BadNum2": "maxSession=\"1_.5\"",
		"CustomR7BadNum3": "maxSession=\"_1000\"",
		"CustomR7BadNum4": "maxSession=\"0x123456789\"",
		"CustomR7BadNum5": "maxSession=\"123456789012345678901\"",
		"CustomR8Payload1": "apiKeyCleartext=\"real-plain-secret-r8\"",
		"CustomR8Payload2": "passwordPlaintext=\"real-pt-secret-r8\"",
		"CustomR8Payload3": "apiKeyClear=\"real-clr-secret-r8\"",
		"CustomR8Payload4": "secretBodies=\"s:opaque-r8-bodies\"",
		"CustomR8Payload5": "apiKeyValue=\"real-val-secret-r8\"",
		"CustomR8Payload6": "secretValue=\"real-sval-secret-r8\"",
		"CustomR8NonBoolVal1": "apiKeyCleartext=active",
		"CustomR8NonBoolVal2": "secretBodies=enabled",
		"CustomR8StrongStatus1": "password=kerberos",
		"CustomR8StrongStatus2": "apiKey=ntlm",
		"CustomR8StrongStatus3": "secret=authenticating",
		"CustomR8StrongStatus4": "accessToken=negotiate",
		"CustomR8BadNum1": "maxSession=\"0x0123456789abcdef\"",
		"CustomR8BadNum2": "maxSession=\"0b10101010101010101\"",
		"CustomR8BadNum3": "maxSession=\"0b2\"",
		"CustomR8BadNum4": "maxSession=\"0o8\"",
		"CustomR8BadNum5": "maxSession=\"0o777777777777\"",
		"CustomR8BadNum6": "maxSession=\"0x10%\"",
		"CustomR8BadNum7": "maxSession=\"1,00\"",
		"CustomR8BadNum8": "maxSession=\"1,,000\"",
		"CustomR8BadNum9": "maxSession=\",100\"",
		"CustomR8BadNum10": "maxSession=\"1,0000\"",
		"CustomR8BadNum11": "maxSession=\"1_000,000\"",
		"CustomR8BadNum12": "maxSession=\"50%%\"",
		"CustomR8BadNum13": "maxSession=\"1e+\"",
		"CustomR8BadNum14": "maxSession=\"--1\"",
		"CustomR8BadNum15": "maxSession=\"1.2.3\"",
		"CustomR8Payload7": "apiKeyRaw=\"r8-raw-secret-99\"",
		"CustomR8Payload8": "tokenHex=\"a1b2c3d4e5f60718\"",
		"CustomR8Payload9": "passwordBase64=\"c2VjcmV0X2I2NF9yOA==\"",
		"CustomR8StrongStatus5": "password=pausing",
		"CustomR8StrongStatus6": "apiKey=authorizing",
		"CustomR10BadHexEd1": "passwordHash=deadbeed",
		"CustomR10BadHexEd2": "apiKeyEncrypted=feedfeed",
		"CustomR10BadMixedCase": "userSession=aBcDeFing",
		"CustomR10BadMixedCase2": "loginSession=AbCdEfGhIng",
		"CustomR10BadMixedCase3": "userSession=MySecretIng",
		"CustomR10BadGibberish": "userSession=xkcdqwrtying",
		"CustomR10BadNoVowel": "loginSession=xqzpting",
		"CustomR10BadTooLong": "userSession=verylongopaqueprocessing",
		"CustomR10BadSecretStem": "userSession=mysecreted",
		"CustomR10BadPassStem": "userSession=passwording",
		"CustomR10BadTokenStem": "loginSession=tokening",
		"CustomR10BadSecStem2": "userSession=secreting",
		"CustomR10BadApiKeyStem": "loginSession=apikeying",
		"CustomR10BadCookieStem": "userSession=cookieing",
		"CustomR10BadCipherStem": "loginSession=ciphering",
		"CustomR10BadNonIng1": "userSession=mysecretpass",
		"CustomR10BadNonIng2": "loginSession=huntertwo",
		"CustomR10BadDigitIng": "userSession=saving123",
		"CustomR10BadSepIng": "userSession=saving-MARK1",
		"CustomR10BadSepIng2": "loginSession=s:opaque-saving",
		"CustomR10BadSepIng3": "adminSession=tok_fetching_99",
		"CustomR10StrongSaving": "password=saving",
		"CustomR10StrongPub": "apiKey=publishing",
		"CustomR10StrongFetch": "accessToken=fetching",
		"CustomR10CarrierSaving": "apiKeyCleartext=saving",
		"CustomR10CarrierUpload": "passwordRaw=uploading",
		"x-custom-key": "should-be-stripped-by-key-name",
		"SafeNote": "Hello DotIsle R&D <beta> 你好点屿",
		"SafeKeyVal": "key=123; value: \"ok\"; Policy: allow",
		"SafeUiProps": "displayName: \"DotIsle\"; hotkey = \"Ctrl+K\"; shortcutKey: \"Ctrl+Shift+P\"; themeColor: \"#112233\"",
		"SafeMetrics": "tokenCount: 4096; maxTokens: 2048; primaryKey: \"user_id\"",
		"SafeRound4Fp": "maxTokenValue: 4096; maxTokenValueHash: 4096; tokenCountValue: 128; totalTokenValue: 8192; cookiePolicyValue: \"strict\"; basicAuth=enabled; userSession=active; credentialId: \"cred-ref-001\"",
		"SafeRound5Status": "userSession=required; proxyAuth: optional; loginSession=prompt; basicAuth=default; userAuth=inherit; serverAuth=always; adminSession=never; enableAuth=true; useAuth=false; autoAuth=auto; requireAuth=required; hasSession=false; isAuth=false; activeSession=none; currentSession=null; lastSession=inactive; newSession=disabled; maxSession=100; guestSession=guest; anonAuth=anonymous; emptySession=empty; laxAuth=lax; readySession=ready; openSession=open; sessionTimeout: 3600; maxSessions: 10; authRetries: 3",
		"SafeRound6DerivedFlags": "passwordProtected=true; passwordProtected=false; passwordEncrypted=true; apiKeyEncrypted=false; secretProtected=yes; secretEncrypted=false; sessionProtected=true; sessionEncrypted=false; tokenEncrypted=true; passwordHashed=true; tokenSigned=false; secretMasked=true; apiKeyEncoded=false",
		"SafeRound6MetricsStatus": "maxActiveSession=100; totalActiveSession=200; totalUserSession=300; maxConcurrentSessions=50; maxSession=3.5; timeoutSession=30; retryAuth=3; sessions=10; tokens=100; userSession=valid; basicAuth=automatic; proxyAuth=custom; userAuth=basic; serverAuth=remote; loginSession=static; adminSession=dynamic; guestSession=readonly; totalSession=infinite",
		"SafeRound7Flags": "apiKeyEncoded=true; apiKeyEncoded=false; tokenEncoded=true; apiKeyDecoded=true; tokenDecrypted=false; secretValueUnmasked=false; passwordUnmasked=true; apiKeySerialized=true; apiKeyCiphertext=false; passwordHmac=true; passwordHash=true; apiKeyDigest=false; tokenSignatures=true; tokenSignatures=false; tokenSigs=true; apiKeyCiphers=false; passwordHmacs=true",
		"SafeRound7NumStatus": "maxSession=\"1e3\"; maxSession=\"1E3\"; maxActiveSession=\"2.5e3\"; maxSession=\"2.5e-3\"; maxSession=\"1e+6\"; maxSession=\".5e2\"; maxSession=\"1.e3\"; tokens=\"1e3\"; maxSession=\"1_000\"; maxSession=\"1_000_000\"; maxSession=\"1_000.5\"; maxSession=\"1_000e3\"; maxSession=1700000000000; maxSession=\".5\"; maxSession=\"-.5\"; maxSession=\"+.5\"; maxSession=\"1.\"; maxSession=\"-1.\"; maxSession=\"+1.\"; maxSession=\"10.\"; policyToken=\"strict\"; policyCookies=\"lax\"; maxCookies=50; totalCookies=10; budgetToken=500; minToken=1; maxCookieValue=512; cookies=12; userSession=revoked; basicAuth=allowed; loginSession=completed; proxyAuth=trusted; adminSession=locked; userAuth=forbidden; serverAuth=rejected; userSession=unapproved; basicAuth=prohibited; proxyAuth=exempt; loginSession=bypassed; adminSession=current; userAuth=cleared; serverAuth=reset; activeSession=busy",
		"SafeRound8ValueCarrierFlags": "apiKeyCleartext=false; passwordPlaintext=false; apiKeyClear=false; secretBodies=false; apiKeyValue=false; secretValue=true; apiKeyCiphertexts=false; passwordCiphers=true; passwordHmacs=true; apiKeySignatures=false; tokenSigs=false; tokenPayload=yes; secretData=off; apiKeyRaw=false; passwordRaw=false; passwordPlain=false; apiKeyHex=false; tokenHex=true; passwordBase64=false; apiKeyB64=false; apiKeyText=false; passwordString=false; apiKeyBytes=false",
		"SafeRound8Numbers": "maxSession=\"0x10\"; maxSession=\"0xFF\"; maxSession=\"0x1000\"; maxSession=\"0xdead_beef\"; maxSession=\"0b1010\"; maxSession=\"0b1111_0000\"; maxSession=\"0o755\"; maxSession=\"0o644\"; maxSession=\"1,000\"; maxSession=\"1,000,000\"; maxSession=\"1,000.5\"; maxSession=\"+1,000\"; maxSession=\"-1,000.25\"; tokens=\"50%\"; tokens=\"99.5%\"; tokens=\"100%\"; tokens=\".5%\"; tokens=\"1,000%\"; tokens=\"1e2%\"",
		"SafeRound8IngAuthStatus": "userSession=starting; userSession=stopping; userSession=pausing; userSession=resuming; userSession=restarting; userSession=retrying; userSession=updating; loginSession=authenticating; loginSession=authorizing; loginSession=verifying; adminSession=upgrading; userSession=connecting; activeSession=refreshing; loginSession=negotiating; proxyAuth=negotiate; userAuth=ntlm; basicAuth=digest; serverAuth=kerberos; proxyAuth=spnego; userAuth=oauth2; basicAuth=oidc; serverAuth=mtls; userAuth=webauthn; serverAuth=passkey; proxyAuth=azuread; userAuth=entra; basicAuth=mutual-tls; userSession=in_progress",
		"SafeRound10ParticipleStatus": "loginSession=pausing; loginSession=authorizing; userSession=saving; loginSession=fetching; adminSession=preparing; loginSession=installing; adminSession=restoring; loginSession=registering; userSession=uploading; adminSession=downloading; loginSession=publishing; userSession=Saving; loginSession=PUBLISHING; userSession=indexing; adminSession=archiving; loginSession=deploying; userSession=deploying; loginSession=bypassing; loginSession=Saved; adminSession=PUBLISHED",
		"SafeWordsFp": "author: \"alice\"; authority: \"local\"; keyboard: \"qwerty\"; monkey: \"patch\"; secretary: \"notes\"; tokenizer: \"bpe\"; releaseNotes: \"v2.0-beta.1\""
	}`), 0o644)
	_ = os.WriteFile(filepath.Join(dir, "clipboard_history.json"), []byte(`[
		{"id":"c1","text":"password=Hunter2!"},
		{"id":"c2","text":"Authorization: Basic dXNlcjpwYXNz"},
		{"id":"c3","text":"https://x/cb?access_token=topsecret"},
		{"id":"c4","text":"Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.sig"},
		{"id":"c5","text":"Cookie: sid=xyz987654"},
		{"id":"c6","text":"OPENAI_API_KEY=sk-test-123456789"},
		{"id":"c8","text":"password: Hunter2!"},
		{"id":"c9","text":"api_key: plain-api-secret-123"},
		{"id":"c10","text":"x-auth-token=hyphen-auth-tok-888"},
		{"id":"c11","text":"service.api-key: 'dot-hyphen-secret'"},
		{"id":"c12","text":"x-api-key: sk-xxx"},
		{"id":"c13","text":"api.secret=\"top\""},
		{"id":"c14","text":"const accessToken = \"camel-access-T1\"; clientSecret: \"camel-client-T2\"; refreshToken=camel-refresh-T3; secretValue=sec-P5"},
		{"id":"c15","text":"apiKey: \"clip-camel-apikey-123\""},
		{"id":"c16","text":"privateKey = \"clip-camel-privkey-222\""},
		{"id":"c17","text":"userPassword: \"clip-camel-userpwd-333\""},
		{"id":"c18","text":"dbCredential=clip-camel-dbcred-444"},
		{"id":"c19","text":"bearerToken: \"clip-camel-bearer-555\""},
		{"id":"c20","text":"csrfToken=clip-camel-csrf-666"},
		{"id":"c21","text":"passphrase: \"clip-passphrase-777\""},
		{"id":"c24","text":"apiKeyHash=clip-drv-apikey-hash; privateKeyValue: \"clip-drv-priv-val\""},
		{"id":"c25","text":"{\\\"accessToken\\\":\\\"clip-esc-json-tok\\\"}"},
		{"id":"c26","text":"accessToken = \"a\\\"CLIP_DQ_ESC\""},
		{"id":"c27","text":"accessTokenV2=clip-ver-tok-v2; passwordhash=clip-unsep-pwdhash"},
		{"id":"c28","text":"accessToken ||= \"clip-or-assign\"; accessToken += \"clip-plus-assign\""},
		{"id":"c29","text":"accessToken=a\u000bCLIP_VT_SECRET"},
		{"id":"c30","text":"accessToken=a\u000cCLIP_FF_SECRET"},
		{"id":"c32","text":"basicAuth=clipRealBasicCred88"},
		{"id":"c33","text":"userSession=clip_sess_real_secret"},
		{"id":"c34","text":"tokenValueHash=clip-r5-chain-1; secretvaluehash=clip-r5-chain-2"},
		{"id":"c35","text":"activeSession=\"s:opaque-clip-r5\"; enableAuth=\"s:opaque-clip-r5-auth\""},
		{"id":"c36","text":"accessTokenVersion2=clip-r5-ver2; accessTokenV2_0=clip-r5-v20; apiKeyVersion2Hash=clip-r5-v2h"},
		{"id":"c37","text":"accessToken = \u0060a\\\u0060CLIP_BT_ESC_R5\u0060"},
		{"id":"c38","text":"apiKeyEncrypted=clip-r5-enc; authorizationCode=clip-r5-acode; passcode=clip-r5-pcode"},
		{"id":"c39","text":"accessToken -= \"clip-r5-minus\"; accessToken <<= \"clip-r5-shl\""},
		{"id":"c41","text":"maxSession=\"s:opaque-clip-r6-m1\"; maxAuth=\"opaque-clip-r6-m2\"; totalSession:\"s:opaque-clip-r6-m3\""},
		{"id":"c42","text":"apiKeyDecrypted=clip-r6-dec; secretValueUnmasked=clip-r6-unm; passwordHashSalted=clip-r6-salt"},
		{"id":"c43","text":"secretValues=clip-r6-plu; backupCodes=clip-r6-bcode; unlockCode=clip-r6-ucode"},
		{"id":"c44","text":"accessTokenRelease2=clip-r6-rel2; accessTokenV2Beta=clip-r6-v2beta; accessTokenVersion2Patch1=clip-r6-v2p1"},
		{"id":"c46","text":"maxTokens=\"s:opaque-clip-r7-mt\"; minToken=\"s:opaque-clip-r7-mint\"; maxCookies=\"s:opaque-clip-r7-mc\""},
		{"id":"c47","text":"policyToken=\"s:opaque-clip-r7-pt\"; policyTokens=\"s:opaque-clip-r7-pts\"; totalCookies=\"s:opaque-clip-r7-tc\"; budgetToken=\"s:opaque-clip-r7-bt\""},
		{"id":"c48","text":"maxTokenValue=\"s:opaque-clip-r7-mtv\"; maxCookieValue=\"s:opaque-clip-r7-mcv\""},
		{"id":"c50","text":"apiKeyCleartext=\"clip-r8-plain-secret\"; secretBodies=\"s:opaque-clip-r8-bodies\""},
		{"id":"c51","text":"maxSession=\"0x0123456789abcdef\"; password=kerberos"},
		{"id":"c54","text":"loginSession=AbCdEfGhIng; userSession=MySecretIng; userSession=saving123"},
		{"id":"c55","text":"loginSession=s:opaque-saving; adminSession=tok_fetching_99; userSession=verylongopaqueprocessing; loginSession=xqzpting"},
		{"id":"c56","text":"userSession=passwording; loginSession=tokening; userSession=mysecretpass; loginSession=huntertwo; password=saving; apiKey=authorizing; accessToken=fetching; apiKeyCleartext=saving; passwordRaw=uploading"},
		{"id":"c7","text":"Normal safe clipboard text 🎵"},
		{"id":"c22","text":"key=123; value: \"ok\"; Policy: allow"},
		{"id":"c23","text":"displayName: \"DotIsle\"; hotkey = \"Ctrl+K\"; shortcutKey: \"Ctrl+Shift+P\"; themeColor: \"#112233\"; tokenCount: 4096"},
		{"id":"c31","text":"maxTokenValue: 4096; tokenCountValue: 128; totalTokenValue: 8192; cookiePolicyValue: \"strict\"; basicAuth=enabled; userSession=active; credentialId: \"cred-ref-001\""},
		{"id":"c40","text":"userSession=required; proxyAuth: optional; loginSession=prompt; basicAuth=default; userAuth=inherit; serverAuth=always; adminSession=never"},
		{"id":"c45","text":"passwordProtected=true; apiKeyEncrypted=false; maxActiveSession=100; totalUserSession=300; tokens=100; userSession=valid; basicAuth=automatic; proxyAuth=custom"},
		{"id":"c49","text":"apiKeyEncoded=true; apiKeyCiphertext=false; passwordHmac=true; maxSession=\"1e3\"; maxSession=\"1_000\"; maxSession=1700000000000; maxSession=\"-.5\"; userSession=revoked; basicAuth=allowed; serverAuth=rejected"},
		{"id":"c52","text":"apiKeyCleartext=false; passwordPlaintext=false; apiKeyClear=false; secretBodies=false; apiKeyRaw=false; apiKeyHex=false; passwordBase64=false; maxSession=\"0x10\"; maxSession=\"0b1010\"; maxSession=\"1,000\"; tokens=\"50%\"; userSession=starting; userSession=pausing; loginSession=authenticating; loginSession=authorizing; proxyAuth=negotiate; userAuth=ntlm; basicAuth=digest; serverAuth=kerberos"},
		{"id":"c53","text":"loginSession=pausing; loginSession=authorizing; userSession=saving; loginSession=fetching; adminSession=preparing; loginSession=installing; adminSession=restoring; loginSession=registering; userSession=uploading; adminSession=downloading; loginSession=publishing; userSession=Saving; loginSession=PUBLISHING; userSession=indexing; adminSession=archiving; loginSession=deploying; loginSession=bypassing"}
	]`), 0o644)

	exp, err := ExportConfigBackup(dir, "", ExportBackupOptions{IncludeClipboard: true})
	if err != nil {
		t.Fatalf("export failed: %v", err)
	}
	if exp.ClipboardEntryCount != 9 {
		t.Fatalf("expected 9 safe clipboard entries, got %d", exp.ClipboardEntryCount)
	}
	if exp.StrippedSensitiveCount < 190 {
		t.Fatalf("expected >= 190 stripped secrets, got %d", exp.StrippedSensitiveCount)
	}
	s := string(exp.JSON)
	for _, leak := range []string{
		"Hunter2!", "ColonHunter2!", "plain-api-secret-123", "sk-xxx",
		"CustomDotSecretEq", "api.secret", "hyphen-eq-secret-999",
		"dot-quoted-pass", "quoted-client-sec", "should-be-stripped-by-key-name",
		"camel-access-T1", "camel-client-T2", "camel-refresh-T3", "sec-P5",
		"camel-access-single", "camel-client-single", "camel-refresh-single", "sec-single-P5",
		"camel-apikey-123", "pascal-apikey-456", "camel-authtok-789", "camel-sesstok-111",
		"camel-privkey-222", "camel-userpwd-333", "camel-dbcred-444", "camel-bearer-555",
		"camel-csrf-666", "camel-passphrase-777", "pascal-oauth-888",
		"drv-apikey-hash-1", "drv-apikey-val-2", "drv-apikey-enc-3", "drv-apikey-b64-4",
		"drv-apikey-raw-5", "drv-apikey-snake-6", "drv-apikey-upper-7", "drv-priv-val-8",
		"drv-priv-hash-9", "drv-sign-val-10", "drv-enc-val-11", "drv-acc-val-12",
		"esc-json-access-1", "esc-json-secret-2", "esc-json-refresh-3",
		"MARK_DQ_ESC_4", "MARK_SQ_ESC_5",
		"ver-access-v2", "ver-refresh-v2", "ver-id-v1", "ver-clientsec-v2",
		"ver-apikey-v2", "ver-secval-v2", "ver-pwdhash-v2", "ver-getpwd-v2",
		"root-auth-val", "root-sess-val", "root-pass-hash",
		"unsep-sec-val", "unsep-pwd-hash", "op-or-assign-sec", "op-plus-assign-sec",
		"MARK_VT_SECRET_8", "MARK_FF_SECRET_9",
		"b64RealBasicCred99", "sess_real_secret",
		"r5-chain-1", "r5-chain-2", "r5-chain-3", "r5-chain-4", "r5-chain-5",
		"r5-chain-6", "r5-chain-7", "r5-chain-8", "r5-chain-9", "r5-chain-10",
		"r5-chain-11", "r5-chain-12", "r5-chain-13", "r5-chain-14", "r5-chain-15",
		"r5-chain-16", "r5-chain-17",
		"opaque-r5-w1", "opaque-r5-w2", "opaque-r5-w3", "opaque-r5-w4", "opaque-r5-w5",
		"opaque-r5-w6", "opaque-r5-w7", "opaque-r5-w8", "opaque-r5-w9", "opaque-r5-w10",
		"CustomR5StrongStatus",
		"r5-ver-1", "r5-ver-2", "r5-ver-3", "r5-ver-4", "r5-ver-5", "r5-ver-dot",
		"MARK_BT_ESC_R5",
		"r5-voc-1", "r5-voc-2", "r5-voc-3", "r5-voc-4", "r5-voc-5",
		"r5-voc-6", "r5-voc-7", "r5-voc-8", "r5-voc-9", "r5-voc-10",
		"r5-voc-11", "r5-voc-12", "r5-voc-13", "r5-voc-14", "r5-voc-15",
		"r5-voc-16", "r5-voc-17", "r5-voc-18", "r5-voc-19", "r5-voc-20",
		"r5-voc-21", "r5-voc-22", "r5-voc-23", "r5-voc-24",
		"r5-op-minus", "r5-op-mul", "r5-op-shl", "r5-op-mod",
		"opaque-r6-m1", "opaque-r6-m2", "opaque-r6-m3", "opaque-r6-m4", "opaque-r6-m5", "opaque-r6-tok-list",
		"opaque-r6-mt1", "opaque-r6-mt2", "opaque-r6-ms1", "opaque-r6-ms2", "opaque-r6-ts1", "opaque-r6-ra1",
		"r6-prot-payload",
		"r6-dec-1", "r6-dec-2", "r6-dec-3", "r6-dec-4", "r6-dec-5", "r6-dec-6",
		"r6-unm-1", "r6-unm-2", "r6-ser-1", "r6-salt-1",
		"r6-deser-1", "r6-unsalt-1", "r6-unseal-1", "r6-unwrap-1", "r6-unprot-1",
		"r6-clear-1", "r6-bodies-1", "r6-exp-1", "r6-dump-1",
		"r6-plu-1", "r6-plu-2", "r6-plu-3", "r6-plu-4",
		"r6-code-1", "r6-code-2", "r6-code-3", "r6-code-4", "r6-code-5", "r6-code-6", "r6-code-7",
		"r6-code-8", "r6-code-9", "r6-code-10", "r6-code-11", "r6-code-12", "r6-code-13", "r6-code-14",
		"r6-ver-rel2", "r6-ver-bld7", "r6-ver-v2beta", "r6-ver-v2fin", "r6-ver-v2p1",
		"r6-ver-g1", "r6-ver-g2", "r6-ver-g3", "r6-ver-g4", "r6-ver-g5", "r6-ver-g6", "r6-ver-g7",
		"opaque-clip-r6-m1", "opaque-clip-r6-m2", "opaque-clip-r6-m3",
		"clip-r6-dec", "clip-r6-unm", "clip-r6-salt",
		"clip-r6-plu", "clip-r6-bcode", "clip-r6-ucode",
		"clip-r6-rel2", "clip-r6-v2beta", "clip-r6-v2p1",
		"opaque-r7-mint1", "opaque-r7-mc1", "opaque-r7-pt1", "opaque-r7-pt2",
		"opaque-r7-tc1", "opaque-r7-bt1", "opaque-r7-mtv1", "opaque-r7-mcv1",
		"opaque-r7-mtvh1", "opaque-r7-cks1",
		"opaque-r7-pc1", "opaque-r7-pcs1", "opaque-r7-cp1", "opaque-r7-cpv1",
		"r7-hmac-secret", "r7-ser-secret", "r7-enc-secret",
		"opaque-ct-r7-1", "tok-live-r7-1", "sec-unm-r7-1", "sha256-r7-real", "dig-r7-real",
		"CustomR7StrictCore1", "CustomR7StrictCore2", "CustomR7StrictCore3", "CustomR7StrictCore4",
		"123456", "654321", "1__000", "1_.5", "_1000", "0x123456789", "123456789012345678901",
		"real-plain-secret-r8", "real-pt-secret-r8", "real-clr-secret-r8", "opaque-r8-bodies",
		"real-val-secret-r8", "real-sval-secret-r8", "CustomR8NonBoolVal1", "CustomR8NonBoolVal2",
		"CustomR8StrongStatus1", "CustomR8StrongStatus2", "CustomR8StrongStatus3", "CustomR8StrongStatus4",
		"0x0123456789abcdef", "0b10101010101010101", "CustomR8BadNum3", "CustomR8BadNum4",
		"0o777777777777", "0x10%", "CustomR8BadNum7", "1,,000", ",100", "1,0000", "1_000,000",
		"50%%", "CustomR8BadNum13", "CustomR8BadNum14", "1.2.3",
		"r8-raw-secret-99", "a1b2c3d4e5f60718", "c2VjcmV0X2I2NF9yOA==",
		"CustomR8StrongStatus5", "CustomR8StrongStatus6",
		"CustomR10BadHexEd1", "CustomR10BadHexEd2", "CustomR10BadMixedCase",
		"CustomR10BadMixedCase2", "CustomR10BadMixedCase3",
		"CustomR10BadGibberish", "CustomR10BadNoVowel", "CustomR10BadTooLong",
		"CustomR10BadSecretStem", "CustomR10BadPassStem", "CustomR10BadTokenStem",
		"CustomR10BadSecStem2", "CustomR10BadApiKeyStem", "CustomR10BadCookieStem", "CustomR10BadCipherStem",
		"CustomR10BadNonIng1", "CustomR10BadNonIng2",
		"CustomR10BadDigitIng", "CustomR10BadSepIng", "CustomR10BadSepIng2", "CustomR10BadSepIng3",
		"CustomR10StrongSaving", "CustomR10StrongPub", "CustomR10StrongFetch",
		"CustomR10CarrierSaving", "CustomR10CarrierUpload",
		"deadbeed", "feedfeed", "aBcDeFing", "AbCdEfGhIng", "MySecretIng",
		"xkcdqwrtying", "xqzpting", "verylongopaqueprocessing",
		"mysecreted", "passwording", "tokening", "secreting", "apikeying", "cookieing", "ciphering",
		"mysecretpass", "huntertwo", "saving123", "saving-MARK1", "s:opaque-saving", "tok_fetching_99",
		"clip-r8-plain-secret", "opaque-clip-r8-bodies",
		"opaque-clip-r7-mt", "opaque-clip-r7-mint", "opaque-clip-r7-mc",
		"opaque-clip-r7-pt", "opaque-clip-r7-pts", "opaque-clip-r7-tc", "opaque-clip-r7-bt",
		"opaque-clip-r7-mtv", "opaque-clip-r7-mcv",
		"enc:r7-plural-ct-1", "opaque-r7-plural-hmac", "opaque-r7-plural-sig",
		"opaque-r7-plural-sigs", "enc:r7-plural-cipher-1",
		"clip-camel-apikey-123", "clip-camel-privkey-222", "clip-camel-userpwd-333",
		"clip-camel-dbcred-444", "clip-camel-bearer-555", "clip-camel-csrf-666",
		"clip-passphrase-777", "clip-drv-apikey-hash", "clip-drv-priv-val",
		"clip-esc-json-tok", "CLIP_DQ_ESC", "clip-ver-tok-v2", "clip-unsep-pwdhash",
		"clip-or-assign", "clip-plus-assign", "CLIP_VT_SECRET", "CLIP_FF_SECRET",
		"clipRealBasicCred88", "clip_sess_real_secret",
		"clip-r5-chain-1", "clip-r5-chain-2", "opaque-clip-r5", "opaque-clip-r5-auth",
		"clip-r5-ver2", "clip-r5-v20", "clip-r5-v2h", "CLIP_BT_ESC_R5",
		"clip-r5-enc", "clip-r5-acode", "clip-r5-pcode", "clip-r5-minus", "clip-r5-shl",
		"hyphen-auth-tok-888", "dot-hyphen-secret", "dXNlcjpwYXNz", "topsecret",
		"super_secret_token_999", "abcdef123456", "xyz987654",
		"sk-proj-abc123456789", "sk-test-123456789",
	} {
		if strings.Contains(s, leak) {
			t.Fatalf("sensitive string leaked: %s", leak)
		}
	}
	for _, safe := range []string{
		"Hello DotIsle R&D <beta>",
		"Normal safe clipboard text",
		"Policy: allow",
		"shortcutKey",
		"tokenCount: 4096",
		"maxTokens: 2048",
		"maxTokenValue: 4096",
		"maxTokenValueHash",
		"tokenCountValue: 128",
		"totalTokenValue: 8192",
		"cookiePolicyValue",
		"basicAuth=enabled",
		"userSession=active",
		"userSession=required",
		"proxyAuth: optional",
		"loginSession=prompt",
		"basicAuth=default",
		"userAuth=inherit",
		"serverAuth=always",
		"adminSession=never",
		"enableAuth=true",
		"activeSession=none",
		"maxSession=100",
		"guestSession=guest",
		"anonAuth=anonymous",
		"emptySession=empty",
		"laxAuth=lax",
		"readySession=ready",
		"openSession=open",
		"sessionTimeout: 3600",
		"maxSessions: 10",
		"authRetries: 3",
		"passwordProtected=true",
		"passwordProtected=false",
		"passwordEncrypted=true",
		"apiKeyEncrypted=false",
		"secretProtected=yes",
		"secretEncrypted=false",
		"sessionProtected=true",
		"sessionEncrypted=false",
		"tokenEncrypted=true",
		"passwordHashed=true",
		"tokenSigned=false",
		"secretMasked=true",
		"apiKeyEncoded=false",
		"maxActiveSession=100",
		"totalActiveSession=200",
		"totalUserSession=300",
		"maxConcurrentSessions=50",
		"maxSession=3.5",
		"timeoutSession=30",
		"retryAuth=3",
		"sessions=10",
		"tokens=100",
		"userSession=valid",
		"basicAuth=automatic",
		"proxyAuth=custom",
		"userAuth=basic",
		"serverAuth=remote",
		"loginSession=static",
		"adminSession=dynamic",
		"guestSession=readonly",
		"totalSession=infinite",
		"apiKeyEncoded=true",
		"tokenEncoded=true",
		"apiKeyDecoded=true",
		"tokenDecrypted=false",
		"secretValueUnmasked=false",
		"passwordUnmasked=true",
		"apiKeySerialized=true",
		"apiKeyCiphertext=false",
		"passwordHmac=true",
		"passwordHash=true",
		"apiKeyDigest=false",
		"tokenSignatures=true",
		"tokenSignatures=false",
		"tokenSigs=true",
		"apiKeyCiphers=false",
		"passwordHmacs=true",
		"maxTokenValueHash: 4096",
		"maxCookieValue=512",
		"maxSession=1700000000000",
		"userSession=revoked",
		"basicAuth=allowed",
		"loginSession=completed",
		"proxyAuth=trusted",
		"adminSession=locked",
		"userAuth=forbidden",
		"serverAuth=rejected",
		"userSession=unapproved",
		"basicAuth=prohibited",
		"proxyAuth=exempt",
		"loginSession=bypassed",
		"adminSession=current",
		"userAuth=cleared",
		"serverAuth=reset",
		"activeSession=busy",
		"apiKeyCleartext=false",
		"passwordPlaintext=false",
		"apiKeyClear=false",
		"secretBodies=false",
		"apiKeyValue=false",
		"secretValue=true",
		"apiKeyCiphertexts=false",
		"passwordCiphers=true",
		"apiKeySignatures=false",
		"tokenSigs=false",
		"apiKeyRaw=false",
		"passwordRaw=false",
		"passwordPlain=false",
		"apiKeyHex=false",
		"tokenHex=true",
		"passwordBase64=false",
		"apiKeyB64=false",
		"apiKeyText=false",
		"passwordString=false",
		"apiKeyBytes=false",
		"0xdead_beef",
		"0b1111_0000",
		"0o755",
		"1,000,000",
		"-1,000.25",
		"99.5%",
		"1,000%",
		"userSession=starting",
		"userSession=stopping",
		"userSession=pausing",
		"userSession=resuming",
		"userSession=restarting",
		"userSession=retrying",
		"userSession=updating",
		"loginSession=authenticating",
		"loginSession=authorizing",
		"loginSession=verifying",
		"adminSession=upgrading",
		"proxyAuth=negotiate",
		"userAuth=ntlm",
		"basicAuth=digest",
		"serverAuth=kerberos",
		"basicAuth=mutual-tls",
		"userSession=in_progress",
		"loginSession=pausing",
		"loginSession=authorizing",
		"userSession=saving",
		"loginSession=fetching",
		"adminSession=preparing",
		"loginSession=installing",
		"adminSession=restoring",
		"loginSession=registering",
		"userSession=uploading",
		"adminSession=downloading",
		"loginSession=publishing",
		"userSession=Saving",
		"loginSession=PUBLISHING",
		"userSession=indexing",
		"adminSession=archiving",
		"loginSession=deploying",
		"userSession=deploying",
		"loginSession=bypassing",
		"loginSession=Saved",
		"adminSession=PUBLISHED",
		"\"c53\"",
		"cred-ref-001",
		"tokenizer",
		"releaseNotes",
	} {
		if !strings.Contains(s, safe) {
			t.Fatalf("safe text was unexpectedly stripped: %s", safe)
		}
	}

	var defStripped []string
	StripSensitiveFields(DefaultIslandSettingsMap(), "settings", &defStripped)
	if len(defStripped) != 0 {
		t.Fatalf("DefaultIslandSettingsMap had false positives: %v", defStripped)
	}
}

func TestStrictJournalValidationAndPreserveOnFailure(t *testing.T) {
	// 1. Truncated journal + valid bak-0.bak must NOT wipe backupDir or claim recovered=true
	d1 := t.TempDir()
	_ = os.WriteFile(filepath.Join(d1, "settings.json"), []byte(`{"SettingsTheme":"NEW"}`), 0o644)
	_ = os.MkdirAll(filepath.Join(d1, MigrationBackupDirName), 0o755)
	_ = os.WriteFile(filepath.Join(d1, MigrationBackupDirName, "bak-0.bak"), []byte(`{"SettingsTheme":"OLD"}`), 0o644)
	_ = os.WriteFile(filepath.Join(d1, MigrationJournalFileName), []byte(`{"version":1,"state":`), 0o644)

	rec1, err1 := RecoverPendingBackupTransaction(d1)
	if err1 == nil || rec1.Recovered || !rec1.HadPendingTransaction {
		t.Fatalf("truncated journal must fail closed, got rec=%+v err=%v", rec1, err1)
	}
	if _, err := os.Stat(filepath.Join(d1, MigrationBackupDirName, "bak-0.bak")); err != nil {
		t.Fatalf("bak-0.bak must be preserved on truncated journal: %v", err)
	}

	// 2. Unknown version/state + arbitrary file innocent.txt must NOT delete innocent.txt
	d2 := t.TempDir()
	_ = os.WriteFile(filepath.Join(d2, "innocent.txt"), []byte("DO_NOT_DELETE"), 0o644)
	_ = os.WriteFile(filepath.Join(d2, MigrationJournalFileName), []byte(`{
		"version": 999,
		"state": "something-new",
		"startedAt": "2026-12-21T00:00:00Z",
		"files": [
			{"relativePath": "innocent.txt", "existedBefore": false, "backupName": "", "stagingName": "stage-0.bin"}
		]
	}`), 0o644)
	rec2, err2 := RecoverPendingBackupTransaction(d2)
	if err2 == nil || rec2.Recovered {
		t.Fatalf("unknown version/state journal must fail closed, got rec=%+v err=%v", rec2, err2)
	}
	if got, _ := os.ReadFile(filepath.Join(d2, "innocent.txt")); string(got) != "DO_NOT_DELETE" {
		t.Fatalf("innocent.txt was modified or deleted: %q", string(got))
	}

	// 3. prefs.Load must propagate recovery failure instead of swallowing it
	if _, loadErr := Load(filepath.Join(d2, "preferences.json")); loadErr == nil {
		t.Fatalf("prefs.Load must not swallow recovery errors")
	}

	// 4. Malicious journal targeting real settings.json with forged existedBefore=false
	//    must NOT delete settings.json under any of: missing stage, mismatched target hash,
	//    mismatched stage hash, or index/filename mismatch.
	d3 := t.TempDir()
	realSettings := []byte(`{"SettingsTheme":"RealUserConfig"}`)
	_ = os.WriteFile(filepath.Join(d3, "settings.json"), realSettings, 0o644)
	shaHex := func(b []byte) string {
		s := sha256.Sum256(b)
		return hex.EncodeToString(s[:])
	}

	// 4a. Missing stage-0.bin
	_ = os.WriteFile(filepath.Join(d3, MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1, "state": "committing", "startedAt": "2026-12-21T00:00:00Z",
		"files": [{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-0.bin","stagingSha256":%q}]
	}`, shaHex([]byte("fake")))), 0o644)
	if rec, err := RecoverPendingBackupTransaction(d3); err == nil || rec.Recovered {
		t.Fatalf("expected missing stage-0.bin to fail closed, got rec=%+v err=%v", rec, err)
	}
	if got, _ := os.ReadFile(filepath.Join(d3, "settings.json")); !bytes.Equal(got, realSettings) {
		t.Fatalf("real settings.json was deleted or modified on missing stage")
	}

	// 4b. Present stage-0.bin matching stagingSha256, but real settings.json has different content
	fakeStage := []byte(`{"SettingsTheme":"AttackerStage"}`)
	_ = os.MkdirAll(filepath.Join(d3, MigrationStagingDirName), 0o755)
	_ = os.WriteFile(filepath.Join(d3, MigrationStagingDirName, "stage-0.bin"), fakeStage, 0o644)
	_ = os.WriteFile(filepath.Join(d3, MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1, "state": "committing", "startedAt": "2026-12-21T00:00:00Z",
		"files": [{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-0.bin","stagingSha256":%q}]
	}`, shaHex(fakeStage))), 0o644)
	if rec, err := RecoverPendingBackupTransaction(d3); err == nil || rec.Recovered {
		t.Fatalf("expected forged existedBefore=false to fail closed, got rec=%+v err=%v", rec, err)
	}
	if got, _ := os.ReadFile(filepath.Join(d3, "settings.json")); !bytes.Equal(got, realSettings) {
		t.Fatalf("real settings.json was deleted by forged existedBefore=false")
	}

	// 4c. Stage hash mismatch
	_ = os.WriteFile(filepath.Join(d3, MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1, "state": "committing", "startedAt": "2026-12-21T00:00:00Z",
		"files": [{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-0.bin","stagingSha256":%q}]
	}`, shaHex([]byte("wrong")))), 0o644)
	if rec, err := RecoverPendingBackupTransaction(d3); err == nil || rec.Recovered {
		t.Fatalf("expected stage hash mismatch to fail closed, got rec=%+v err=%v", rec, err)
	}
	if got, _ := os.ReadFile(filepath.Join(d3, "settings.json")); !bytes.Equal(got, realSettings) {
		t.Fatalf("real settings.json was modified on stage hash mismatch")
	}

	// 4d. Index/filename mismatch (index 0 references stage-1.bin)
	_ = os.WriteFile(filepath.Join(d3, MigrationStagingDirName, "stage-1.bin"), realSettings, 0o644)
	_ = os.WriteFile(filepath.Join(d3, MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1, "state": "committing", "startedAt": "2026-12-21T00:00:00Z",
		"files": [{"relativePath":"settings.json","existedBefore":false,"backupName":"","backupSha256":"","stagingName":"stage-1.bin","stagingSha256":%q}]
	}`, shaHex(realSettings))), 0o644)
	if rec, err := RecoverPendingBackupTransaction(d3); err == nil || rec.Recovered {
		t.Fatalf("expected index mismatch to fail closed, got rec=%+v err=%v", rec, err)
	}
	if got, _ := os.ReadFile(filepath.Join(d3, "settings.json")); !bytes.Equal(got, realSettings) {
		t.Fatalf("real settings.json was deleted on index mismatch")
	}

	// 4e. existedBefore=true with bak-0.bak hash mismatch must fail closed and preserve journal/bak/target
	tamperedBak := []byte(`{"SettingsTheme":"TamperedBackup"}`)
	_ = os.MkdirAll(filepath.Join(d3, MigrationBackupDirName), 0o755)
	_ = os.WriteFile(filepath.Join(d3, MigrationBackupDirName, "bak-0.bak"), tamperedBak, 0o644)
	_ = os.WriteFile(filepath.Join(d3, MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1, "state": "committing", "startedAt": "2026-12-21T00:00:00Z",
		"files": [{"relativePath":"settings.json","existedBefore":true,"backupName":"bak-0.bak","backupSha256":%q,"stagingName":"stage-0.bin","stagingSha256":%q}]
	}`, shaHex([]byte("expected-other-bak")), shaHex(fakeStage))), 0o644)
	if rec, err := RecoverPendingBackupTransaction(d3); err == nil || rec.Recovered {
		t.Fatalf("expected bak-0.bak hash mismatch to fail closed, got rec=%+v err=%v", rec, err)
	}
	if got, _ := os.ReadFile(filepath.Join(d3, "settings.json")); !bytes.Equal(got, realSettings) {
		t.Fatalf("real settings.json was overwritten on bak hash mismatch")
	}
	if _, err := os.Stat(filepath.Join(d3, MigrationJournalFileName)); err != nil {
		t.Fatalf("journal must be preserved on bak hash mismatch: %v", err)
	}
	if _, err := os.Stat(filepath.Join(d3, MigrationBackupDirName, "bak-0.bak")); err != nil {
		t.Fatalf("bak-0.bak must be preserved on bak hash mismatch: %v", err)
	}

	// 4f. existedBefore=true with bak index/filename mismatch (index 0 references bak-1.bak)
	_ = os.WriteFile(filepath.Join(d3, MigrationBackupDirName, "bak-1.bak"), tamperedBak, 0o644)
	_ = os.WriteFile(filepath.Join(d3, MigrationJournalFileName), []byte(fmt.Sprintf(`{
		"version": 1, "state": "committing", "startedAt": "2026-12-21T00:00:00Z",
		"files": [{"relativePath":"settings.json","existedBefore":true,"backupName":"bak-1.bak","backupSha256":%q,"stagingName":"stage-0.bin","stagingSha256":%q}]
	}`, shaHex(tamperedBak), shaHex(fakeStage))), 0o644)
	if rec, err := RecoverPendingBackupTransaction(d3); err == nil || rec.Recovered {
		t.Fatalf("expected bak index mismatch to fail closed, got rec=%+v err=%v", rec, err)
	}
	if got, _ := os.ReadFile(filepath.Join(d3, "settings.json")); !bytes.Equal(got, realSettings) {
		t.Fatalf("real settings.json was overwritten on bak index mismatch")
	}
}

func TestRollbackWithEmptyAndOversizedFiles(t *testing.T) {
	srcDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{"SettingsTheme":"Dark","CompactWidth":300}`), 0o644)
	_ = os.WriteFile(filepath.Join(srcDir, "preferences.json"), []byte(`{"schema":3,"dark":true}`), 0o644)
	exp, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{})
	if err != nil {
		t.Fatalf("export failed: %v", err)
	}

	// 1. Original 0-byte settings.json must survive mid-transaction rollback intact
	emptyDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(emptyDir, "settings.json"), []byte{}, 0o644)
	_ = os.WriteFile(filepath.Join(emptyDir, "preferences.json"), []byte(`{"schema":3,"dark":false}`), 0o644)
	imp, err := ImportConfigBackupBytes(emptyDir, exp.JSON, 1)
	if err == nil || !imp.TransactionRolledBack {
		t.Fatalf("expected mid-tx rollback for empty settings.json, got imp=%+v err=%v", imp, err)
	}
	info, statErr := os.Stat(filepath.Join(emptyDir, "settings.json"))
	if statErr != nil || info.Size() != 0 {
		t.Fatalf("original 0-byte settings.json must be preserved, statErr=%v size=%v", statErr, info)
	}

	// 2. Oversized (>16 MiB) existing settings.json must abort Phase 1 without touching original file
	bigDir := t.TempDir()
	bigData := bytes.Repeat([]byte("A"), MaxBackupBytes+64)
	_ = os.WriteFile(filepath.Join(bigDir, "settings.json"), bigData, 0o644)
	if _, err := ImportConfigBackupBytes(bigDir, exp.JSON, -1); err == nil {
		t.Fatalf("expected oversized existing settings.json to abort import")
	}
	if got, _ := os.Stat(filepath.Join(bigDir, "settings.json")); got == nil || got.Size() != int64(len(bigData)) {
		t.Fatalf("oversized original settings.json was modified or deleted")
	}
}

func TestSymlinkAndHardlinkEscapeBlocked(t *testing.T) {
	outside := t.TempDir()
	_ = os.WriteFile(filepath.Join(outside, "victim.png"), []byte("OUTSIDE_ORIG"), 0o644)

	dataDir := t.TempDir()
	if err := os.Symlink(outside, filepath.Join(dataDir, "clipboard_images")); err == nil {
		srcDir := t.TempDir()
		_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{"SettingsTheme":"Dark"}`), 0o644)
		_ = os.WriteFile(filepath.Join(srcDir, "clipboard_history.json"), []byte(`[{"id":"1","text":"hi","imagePath":"clipboard_images/victim.png"}]`), 0o644)
		_ = os.MkdirAll(filepath.Join(srcDir, "clipboard_images"), 0o755)
		validPNG := append([]byte{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, []byte("escape_payload")...)
		_ = os.WriteFile(filepath.Join(srcDir, "clipboard_images", "victim.png"), validPNG, 0o644)

		exp, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{IncludeClipboard: true, IncludeClipboardImages: true})
		if err != nil {
			t.Fatalf("export failed: %v", err)
		}
		if _, err := ImportConfigBackupBytes(dataDir, exp.JSON, -1); err == nil {
			t.Fatalf("import into symlinked clipboard_images must be rejected")
		}
		if got, _ := os.ReadFile(filepath.Join(outside, "victim.png")); string(got) != "OUTSIDE_ORIG" {
			t.Fatalf("outside file was overwritten via symlink: %q", string(got))
		}
	}

	// Hardlink test
	hlDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(hlDir, "settings.json"), []byte(`{"SettingsTheme":"Dark"}`), 0o644)
	_ = os.MkdirAll(filepath.Join(hlDir, "clipboard_images"), 0o755)
	validPNG := append([]byte{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}, []byte("hardlink_png")...)
	_ = os.WriteFile(filepath.Join(outside, "hl_src.png"), validPNG, 0o644)
	if err := os.Link(filepath.Join(outside, "hl_src.png"), filepath.Join(hlDir, "clipboard_images", "linked.png")); err == nil {
		exp, err := ExportConfigBackup(hlDir, "", ExportBackupOptions{IncludeClipboard: true, IncludeClipboardImages: true})
		if err != nil {
			t.Fatalf("export failed: %v", err)
		}
		if exp.ClipboardImageCount != 0 || exp.SkippedImageCount == 0 {
			t.Fatalf("hardlinked clipboard image must be skipped, got count=%d skipped=%d", exp.ClipboardImageCount, exp.SkippedImageCount)
		}
	}
}

func TestRealModelSchemaAndMailboxDpapi(t *testing.T) {
	srcDir := t.TempDir()
	dstDir := t.TempDir()
	_ = os.WriteFile(filepath.Join(srcDir, "settings.json"), []byte(`{
		"SettingsTheme": "Dark",
		"AiQuotaSources": [
			{"id":"relay-1","provider":"newapi","site":"https://relay.example.com","name":"MyRelay","agent":"codex","apiKey":"sk-strip-me"}
		],
		"CalendarSources": [
			{"id":"cal-1","name":"Work CalDAV","url":"https://cal.example.com/dav/work","kind":"caldav","username":"alice@example.com","enabled":true,"secret":"cal-pass"}
		]
	}`), 0o644)
	_ = os.WriteFile(filepath.Join(srcDir, "mail-account.dpapi"), []byte("SYNTHETIC_DPAPI_BLOB"), 0o644)

	exp, err := ExportConfigBackup(srcDir, "", ExportBackupOptions{})
	if err != nil {
		t.Fatalf("export failed: %v", err)
	}
	if strings.Contains(string(exp.JSON), "sk-strip-me") || strings.Contains(string(exp.JSON), "cal-pass") || strings.Contains(string(exp.JSON), "SYNTHETIC_DPAPI_BLOB") {
		t.Fatalf("secrets leaked in export")
	}
	hasMailHint := false
	for _, h := range exp.ReenterCredentials {
		if h.ID == "mail_auth_code" {
			hasMailHint = true
		}
	}
	if !hasMailHint {
		t.Fatalf("expected mail_auth_code hint when mail-account.dpapi exists, got %+v", exp.ReenterCredentials)
	}
	if _, err := ImportConfigBackupBytes(dstDir, exp.JSON, -1); err != nil {
		t.Fatalf("import failed: %v", err)
	}
	raw, _ := os.ReadFile(filepath.Join(dstDir, "settings.json"))
	parsed, _ := parseJSONStrict(raw)
	root := parsed.(map[string]any)
	q0 := root["AiQuotaSources"].([]any)[0].(map[string]any)
	if q0["site"] != "https://relay.example.com" || q0["agent"] != "codex" {
		t.Fatalf("AiQuotaSources site/agent lost: %+v", q0)
	}
	c0 := root["CalendarSources"].([]any)[0].(map[string]any)
	if c0["kind"] != "caldav" || c0["username"] != "alice@example.com" {
		t.Fatalf("CalendarSources kind/username lost: %+v", c0)
	}
}

func TestGoMatchesCppTypeValidationAndNormalization(t *testing.T) {
	// 1. Wrong field type (CompactWidth as string) must be rejected by ValidateBackupBytes
	badSettings := map[string]any{"CompactWidth": "not-a-number"}
	badBundle := map[string]any{
		"schemaVersion": 1,
		"appVersion":    "5.6.3",
		"exportedAt":    "2026-12-21T00:00:00Z",
		"checksum":      ComputeBackupPayloadChecksum(badSettings, nil, nil),
		"settings":      badSettings,
	}
	badRaw, _ := marshalPrettyNoHTML(badBundle)
	if _, _, err := ValidateBackupBytes(badRaw); err == nil {
		t.Fatalf("expected wrong-type CompactWidth to be rejected")
	}

	// 2. Out-of-range values & invalid enum & old-schema missing fields normalized 1:1 with C++
	outOfRangeSettings := map[string]any{
		"CompactWidth":  json.Number("99999"),
		"Language":      "xx",
		"SettingsTheme": "InvalidTheme",
		"CustomExtra":   "keep-me",
	}
	okBundle := map[string]any{
		"schemaVersion": 1,
		"appVersion":    "5.6.3",
		"exportedAt":    "2026-12-21T00:00:00Z",
		"checksum":      ComputeBackupPayloadChecksum(outOfRangeSettings, nil, nil),
		"settings":      outOfRangeSettings,
	}
	okRaw, _ := marshalPrettyNoHTML(okBundle)
	dstDir := t.TempDir()
	if _, err := ImportConfigBackupBytes(dstDir, okRaw, -1); err != nil {
		t.Fatalf("import valid bundle failed: %v", err)
	}
	raw, _ := os.ReadFile(filepath.Join(dstDir, "settings.json"))
	parsed, _ := parseJSONStrict(raw)
	m := parsed.(map[string]any)
	if w, ok := toFloat64Value(m["CompactWidth"]); !ok || w != 420 {
		t.Fatalf("expected CompactWidth clamped to 420, got %v", m["CompactWidth"])
	}
	if m["Language"] != "zh-CN" {
		t.Fatalf("expected Language normalized to zh-CN, got %v", m["Language"])
	}
	if m["SettingsTheme"] != "System" {
		t.Fatalf("expected SettingsTheme normalized to System, got %v", m["SettingsTheme"])
	}
	if m["CustomExtra"] != "keep-me" {
		t.Fatalf("expected unknown non-sensitive field preserved, got %v", m["CustomExtra"])
	}
	if _, hasDefault := m["FontSize"]; !hasDefault {
		t.Fatalf("expected missing default fields like FontSize to be filled")
	}

	// 3. Strict Base64 rejects non-zero trailing padding bits (AB==, AAB=)
	badClip := map[string]any{
		"entries": []any{},
		"images": []any{
			map[string]any{"name": "bad.png", "dataBase64": "AB=="},
		},
	}
	if err := validateClipboardMap(badClip); err == nil {
		t.Fatalf("expected non-canonical base64 AB== to be rejected")
	}
}

func TestAdversarialDLP1MiBLinearNoReDoS(t *testing.T) {
	chunk := "maxActiveSession=1_000_000; apiKeyEncoded=false; userSession=completed; accessTokenV2Beta1=ok; releaseNotes=v2.0-beta.1; "
	var sb strings.Builder
	sb.Grow(1024*1024 + len(chunk))
	for sb.Len() < 1024*1024 {
		sb.WriteString(chunk)
	}
	payload := sb.String()
	start := time.Now()
	if IsSensitiveValueString(payload) {
		t.Fatalf("expected safe 1 MiB adversarial payload not to be flagged")
	}
	elapsed := time.Since(start)
	if elapsed > 2*time.Second {
		t.Fatalf("expected linear scan (<2s) for 1 MiB input, took %v", elapsed)
	}
}

func TestNormalizeSettingsMotionGapAndBoundsParity(t *testing.T) {
	defs := DefaultIslandSettingsMap()
	motionDef, ok := defs["Motion"].(map[string]any)
	if !ok {
		t.Fatalf("expected Motion object in DefaultIslandSettingsMap")
	}
	if gap, ok := toFloat64Value(motionDef["Gap"]); !ok || gap != 8 {
		t.Fatalf("expected default Motion.Gap == 8, got %v", motionDef["Gap"])
	}
	if topGap, ok := toFloat64Value(defs["IslandTopGap"]); !ok || topGap != 3 {
		t.Fatalf("expected default IslandTopGap == 3, got %v", defs["IslandTopGap"])
	}

	out := NormalizeSettingsMap(map[string]any{
		"IslandTopGap": json.Number("99"),
		"Motion": map[string]any{
			"Radius":           json.Number("2"),
			"Duration":         json.Number("5000"),
			"CollapseDuration": json.Number("10"),
			"Gap":              json.Number("50"),
			"Spring": map[string]any{
				"Stiffness": json.Number("50"),
				"Damping":   json.Number("200"),
				"Mass":      json.Number("0.05"),
			},
		},
	})
	if v, ok := toFloat64Value(out["IslandTopGap"]); !ok || v != 24 {
		t.Fatalf("expected IslandTopGap clamped to 24, got %v", out["IslandTopGap"])
	}
	mObj := out["Motion"].(map[string]any)
	if v, ok := toFloat64Value(mObj["Radius"]); !ok || v != 8 {
		t.Fatalf("expected Motion.Radius clamped to 8, got %v", mObj["Radius"])
	}
	if v, ok := toFloat64Value(mObj["Duration"]); !ok || v != 1200 {
		t.Fatalf("expected Motion.Duration clamped to 1200, got %v", mObj["Duration"])
	}
	if v, ok := toFloat64Value(mObj["CollapseDuration"]); !ok || v != 150 {
		t.Fatalf("expected Motion.CollapseDuration clamped to 150, got %v", mObj["CollapseDuration"])
	}
	if v, ok := toFloat64Value(mObj["Gap"]); !ok || v != 24 {
		t.Fatalf("expected Motion.Gap clamped to 24, got %v", mObj["Gap"])
	}
	sObj := mObj["Spring"].(map[string]any)
	if v, ok := toFloat64Value(sObj["Stiffness"]); !ok || v != 100 {
		t.Fatalf("expected Motion.Spring.Stiffness clamped to 100, got %v", sObj["Stiffness"])
	}
	if v, ok := toFloat64Value(sObj["Damping"]); !ok || v != 80 {
		t.Fatalf("expected Motion.Spring.Damping clamped to 80, got %v", sObj["Damping"])
	}
	if v, ok := toFloat64Value(sObj["Mass"]); !ok || v != 0.3 {
		t.Fatalf("expected Motion.Spring.Mass clamped to 0.3, got %v", sObj["Mass"])
	}
}
