package lyrics

import (
	"bufio"
	"bytes"
	"io"
	"strings"
	"testing"
	"unicode/utf8"
)

func FuzzTbLyricsfile(f *testing.F) {
	f.Add("version: \"1.0\"\nlines:\n  - start_ms: 1000\n    text: Hello\n")
	f.Add("version: \"1.0\"\nlines:\n  - start_ms: 1000\n    end_ms: 2000\n    words:\n      - start_ms: 1000\n        end_ms: 1500\n        text: Hi\n")
	f.Add("version: \"2.0\"\nlines: []\n")
	f.Add("version: \"1.0\"\nlines:\n  - start_ms: -5\n    text: bad\n")
	f.Add("a: &a [*a, *a, *a]\n")
	f.Add("")

	f.Fuzz(func(t *testing.T, raw string) {
		if len(raw) > 64*1024 {
			raw = raw[:64*1024]
		}
		doc := tbLyricsfile(raw)
		if doc == nil {
			return
		}
		if len(doc.Lines) > 4096 {
			t.Fatalf("line budget exceeded: %d", len(doc.Lines))
		}
		for i, ln := range doc.Lines {
			if ln.At < 0 {
				t.Fatalf("negative line timestamp: %d", ln.At)
			}
			if !utf8.ValidString(ln.Text) {
				t.Fatalf("invalid UTF-8 in parsed line %d", i)
			}
			if i > 0 && ln.At < doc.Lines[i-1].At {
				t.Fatalf("unsorted lines at %d: %d < %d", i, ln.At, doc.Lines[i-1].At)
			}
		}
	})
}

func FuzzParseJSON(f *testing.F) {
	f.Add([]byte(`{"data":{"song":{"list":[{"id":1,"name":"Song"}]}}}`))
	f.Add([]byte(`{"result":{"songs":[]}}`))
	f.Add([]byte(`{`))
	f.Add([]byte(`[[[[[[[[[[[[[[[[[[[[[]]]]]]]]]]]]]]]]]]]]]`))
	f.Add([]byte{})

	f.Fuzz(func(t *testing.T, data []byte) {
		if len(data) > 64*1024 {
			data = data[:64*1024]
		}
		v, err := parseJSON(data)
		if err != nil {
			return
		}
		_ = field(v, "data", "song", "list")
		_ = number(field(v, "duration"))
		_ = text(field(v, "name"))
	})
}

func FuzzTbScoreAndVariants(f *testing.F) {
	f.Add("Song (Live)", "Artist feat. Guest", "Song (Live)", "Artist / Guest", int64(200000), int64(200500))
	f.Add("中文歌名 - 现场版", "歌手A/歌手B", "中文歌名 (Live)", "歌手B & 歌手A", int64(180000), int64(181000))
	f.Add("", "", "", "", int64(-1), int64(0))
	f.Add("(((((((", "[[[[[[[", "))))))", "]]]]]]]", int64(0), int64(999999999))

	f.Fuzz(func(t *testing.T, title, artist, candTitle, candArtist string, dur, candDur int64) {
		if len(title) > 2048 {
			title = title[:2048]
		}
		if len(artist) > 2048 {
			artist = artist[:2048]
		}
		if len(candTitle) > 2048 {
			candTitle = candTitle[:2048]
		}
		if len(candArtist) > 2048 {
			candArtist = candArtist[:2048]
		}
		req := request{Title: title, Artist: artist, DurationMS: dur}
		h := hit{Title: candTitle, Artists: []string{candArtist}, DurationMS: candDur}
		score := tbScore(req, h)
		if score < 0 || score > 100 {
			t.Fatalf("score out of [0,100]: %d", score)
		}
		_ = tbVariants(req)
	})
}

func TestWorkerServeProtocolBoundaries(t *testing.T) {
	t.Run("malformed JSON returns error", func(t *testing.T) {
		var out bytes.Buffer
		if err := serve(strings.NewReader("{bad-json\n"), &out, newClient()); err == nil {
			t.Fatal("expected error for malformed JSON")
		}
	})

	t.Run("invalid protocol version or zero ID rejected", func(t *testing.T) {
		var out bytes.Buffer
		if err := serve(strings.NewReader(`{"ID":1,"Version":99,"Op":"ping"}`+"\n"), &out, newClient()); err == nil {
			t.Fatal("expected error for invalid protocol version")
		}
		if err := serve(strings.NewReader(`{"ID":0,"Version":1,"Op":"ping"}`+"\n"), &out, newClient()); err == nil {
			t.Fatal("expected error for zero ID")
		}
	})

	t.Run("ping and unknown op responses", func(t *testing.T) {
		inR, inW := io.Pipe()
		outR, outW := io.Pipe()
		defer func() { _ = inW.Close() }()
		defer func() { _ = outR.Close() }()
		done := make(chan error, 1)
		go func() {
			done <- serve(inR, outW, newClient())
			_ = outW.Close()
		}()

		requests := []string{
			`{"ID":1,"Version":1,"Op":"ping","TimeoutMS":1000}`,
			`{"ID":2,"Version":1,"Op":"unknown-op","TimeoutMS":1000}`,
			`{"ID":3,"Version":1,"Op":"taskbar-plan","Title":"Hello (Live)","Artist":"Singer","TimeoutMS":1000}`,
		}
		scanner := bufio.NewScanner(outR)
		var lines []string
		for _, reqLine := range requests {
			if _, err := io.WriteString(inW, reqLine+"\n"); err != nil {
				t.Fatalf("write request failed: %v", err)
			}
			if !scanner.Scan() {
				t.Fatalf("expected response line for %s", reqLine)
			}
			lines = append(lines, scanner.Text())
		}
		_ = inW.Close()
		if err := <-done; err != nil {
			t.Fatalf("unexpected serve error: %v", err)
		}
		body := strings.Join(lines, "\n")
		if !strings.Contains(body, `"ID":1`) {
			t.Fatalf("missing ping response: %s", body)
		}
		if !strings.Contains(body, `"unknown lyric operation"`) {
			t.Fatalf("missing unknown-op error response: %s", body)
		}
		if !strings.Contains(body, `"ID":3`) {
			t.Fatalf("missing taskbar-plan response: %s", body)
		}
	})
}
