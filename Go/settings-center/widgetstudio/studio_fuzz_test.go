package widgetstudio

import "testing"

func FuzzExtractJSONSpecAndValidateSpec(f *testing.F) {
	for _, tpl := range BuiltinTemplates() {
		f.Add(tpl.SpecJSON)
		f.Add("```json\n" + tpl.SpecJSON + "\n```")
	}
	f.Add("")
	f.Add("{invalid-json")
	f.Add("```json\n{\"schemaVersion\":1,\"id\":\"a\",\"name\":\"n\",\"layout\":{\"type\":\"webview\"}}\n```")
	f.Add(`{"schemaVersion":1,"id":"deep","name":"deep","layout":{"type":"box","children":[{"type":"box","children":[{"type":"text","text":"x"}]}]}}`)

	f.Fuzz(func(t *testing.T, raw string) {
		if extracted, err := ExtractJSONSpec(raw); err == nil {
			_, _ = ValidateSpec(extracted)
		}
		_, _ = ValidateSpec(raw)
	})
}

func FuzzImportDotIsleWidget(f *testing.F) {
	for _, tpl := range BuiltinTemplates() {
		if pkgBytes, _, err := ExportDotIsleWidget(tpl.SpecJSON); err == nil {
			f.Add(pkgBytes)
			if len(pkgBytes) > 16 {
				f.Add(pkgBytes[:len(pkgBytes)/2])
			}
		}
	}
	f.Add([]byte{})
	f.Add([]byte("{}"))
	f.Add([]byte(`{"format":"dotisle.widget.v1","schemaVersion":1,"spec":{"schemaVersion":1,"id":"x","name":"y","layout":{"type":"text","text":"z"}}}`))

	f.Fuzz(func(t *testing.T, raw []byte) {
		_, _, _ = ImportDotIsleWidget(raw)
	})
}
