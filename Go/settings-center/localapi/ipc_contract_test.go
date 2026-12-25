package localapi

import "testing"

func TestHistoryOpenPayloadNormalization(t *testing.T) {
	p := HistoryOpenPayload("  evt-101  ", "  App.WeChat  ")
	if p["id"] != "evt-101" || p["sourceId"] != "App.WeChat" {
		t.Fatalf("HistoryOpenPayload trimmed = %#v", p)
	}

	pOnlyID := HistoryOpenPayload("evt-102", "   \t ")
	if pOnlyID["id"] != "evt-102" {
		t.Fatalf("HistoryOpenPayload(id only) = %#v", pOnlyID)
	}
	if _, exists := pOnlyID["sourceId"]; exists {
		t.Fatalf("whitespace-only sourceId must be omitted: %#v", pOnlyID)
	}

	pBlank := HistoryOpenPayload("  ", "\n\t")
	if len(pBlank) != 0 {
		t.Fatalf("blank historyOpen payload must be empty map, got %#v", pBlank)
	}
}

func TestExportConfigBackupPayloadAlignment(t *testing.T) {
	pWith := ExportConfigBackupPayload("  C:\\Temp\\backup.json  ", true)
	if pWith["path"] != "C:\\Temp\\backup.json" {
		t.Fatalf("unexpected path: %#v", pWith["path"])
	}
	if pWith["includeClipboard"] != true || pWith["includeClipboardImages"] != true {
		t.Fatalf("expected includeClipboard & includeClipboardImages == true, got %#v", pWith)
	}

	pWithout := ExportConfigBackupPayload("backup.json", false)
	if pWithout["includeClipboard"] != false || pWithout["includeClipboardImages"] != false {
		t.Fatalf("expected includeClipboard & includeClipboardImages == false, got %#v", pWithout)
	}
}

func TestPublicCommandContractIncludesRequiredIPCCommands(t *testing.T) {
	required := []string{
		"historyOpen",
		"updateSkip",
		"updateUnskip",
		"settingsFocus",
		"reloadSettings",
	}
	for _, cmd := range required {
		if !IsPublicCommand(cmd) {
			t.Errorf("expected %q in localapi publicCommands allowlist", cmd)
		}
	}
}
