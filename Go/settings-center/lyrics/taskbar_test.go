package lyrics

import (
	"context"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"os"
	"reflect"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

func TestTaskbarOriginalCppParity(t *testing.T) {
	data, err := os.ReadFile("testdata/taskbar-parity.json")
	if err != nil {
		t.Fatal(err)
	}
	var cases []struct {
		Title, Artist, CandidateTitle, CandidateArtist string
		Duration, CandidateDuration                    int64
		Score                                          int
		Variants                                       []struct{ Title, Artist, Query string }
	}
	if err = json.Unmarshal(data, &cases); err != nil {
		t.Fatal(err)
	}
	for i, c := range cases {
		r := request{Title: c.Title, Artist: c.Artist, DurationMS: c.Duration}
		h := hit{Title: c.CandidateTitle, Artists: []string{c.CandidateArtist}, DurationMS: c.CandidateDuration}
		if got := tbScore(r, h); got != c.Score {
			t.Errorf("case %d %q/%q vs %q/%q score=%d want=%d", i, c.Title, c.Artist, c.CandidateTitle, c.CandidateArtist, got, c.Score)
		}
		variants := tbVariants(r)
		if len(variants) != len(c.Variants) {
			t.Errorf("case %d variant count=%d want=%d: %#v", i, len(variants), len(c.Variants), variants)
			continue
		}
		for j, h := range variants {
			v := c.Variants[j]
			if h.Title != v.Title || strings.Join(h.Artists, "/") != v.Artist || h.Extra["query"] != v.Query {
				t.Errorf("case %d variant %d: %#v want %#v", i, j, h, v)
			}
		}
	}
}

type tbTransport func(*http.Request) (*http.Response, error)

func (f tbTransport) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }
func tbResponse(s string) *http.Response {
	return &http.Response{StatusCode: 200, Body: io.NopCloser(strings.NewReader(s)), Header: http.Header{}}
}
func TestTaskbarEndpointContractsAndRanking(t *testing.T) {
	c := newClient()
	var urls []string
	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		urls = append(urls, r.URL.String())
		if r.Method != "GET" {
			t.Fatal(r.Method)
		}
		switch r.URL.Hostname() {
		case "c.y.qq.com":
			if r.URL.Path == "/soso/fcgi-bin/client_search_cp" {
				if r.URL.Query().Get("n") != "10" || r.URL.Query().Get("new_json") != "1" {
					t.Fatal(r.URL)
				}
				return tbResponse(`{"data":{"song":{"list":[{"id":1,"mid":"a","name":"Song","singer":[{"name":"A"}],"interval":200},{"id":2,"mid":"b","name":"Song","singer":[{"name":"A"}],"interval":204},{"id":3,"mid":"a","name":"duplicate"},{"id":4,"mid":"wrong","name":"Song (Live)","singer":[{"name":"A"}],"interval":200}]}}}`), nil
			}
			if r.URL.Path == "/qqmusic/fcgi-bin/lyric_download.fcg" {
				if r.URL.Query().Get("lrctype") != "4" || r.Header.Get("Referer") != "https://c.y.qq.com/" {
					t.Fatal(r)
				}
				return tbResponse(`<content><![CDATA[abcd]]></content>`), nil
			}
			if r.URL.Query().Get("songmid") != "a" || r.URL.Query().Get("nobase64") != "0" || r.Header.Get("Referer") != "https://y.qq.com/portal/player.html" {
				t.Fatal(r)
			}
			return tbResponse(`{"retcode":0,"lyric":"WzAwOjAxXXg="}`), nil
		case "mobilecdn.kugou.com":
			if r.URL.Scheme != "http" || r.URL.Query().Get("pagesize") != "10" {
				t.Fatal(r.URL)
			}
			return tbResponse(`{"data":{"info":[{"hash":"abc","songname":"Song","singername":"A","duration":200}]}}`), nil
		case "lyrics.kugou.com":
			if r.URL.Scheme != "http" {
				t.Fatal(r.URL)
			}
			return tbResponse(`{"candidates":[{"id":"1","accesskey":"a"},{"id":"2","accesskey":"b"},{"id":"3","accesskey":"c"},{"id":"4","accesskey":"d"}]}`), nil
		}
		t.Fatalf("unexpected URL %s", r.URL)
		return nil, nil
	})
	r := request{Source: "QQMusic", Title: "Song", Artist: "A", DurationMS: 200000, Hit: tbVariants(request{Title: "Song", Artist: "A"})[0]}
	h, err := c.tbSearch(context.Background(), r)
	if err != nil || len(h) != 2 || h[0].ID != "1" || h[1].ID != "2" {
		t.Fatalf("%+v %v", h, err)
	}
	r.Hit = h[0]
	r.Op = "taskbar-qrc"
	p, err := c.tbFetch(context.Background(), r)
	if err != nil || p.Original != "abcd" {
		t.Fatal(p, err)
	}
	r.Op = "taskbar-fetch"
	p, err = c.tbFetch(context.Background(), r)
	if err != nil || p.Original != "[00:01]x" {
		t.Fatal(p, err)
	}
	r.Source = "Kugou"
	_, err = c.tbSearch(context.Background(), r)
	if err != nil {
		t.Fatal(err)
	}
	candidates, err := c.tbKugouCandidates(context.Background(), r)
	if err != nil || len(candidates) != 3 {
		t.Fatal(candidates, err)
	}
}
func TestTaskbarLyricsfileValidationAndTiming(t *testing.T) {
	doc := tbLyricsfile("version: '1.0'\nlines:\n - start_ms: 1000\n   end_ms: 4000\n   words:\n    - {start_ms: 1000, text: 'hello '}\n    - {start_ms: 2000, text: world}\n")
	if doc == nil || doc.Lines[0].Text != "hello world" || doc.Lines[0].Words[0].Until != 2000 || doc.Lines[0].Words[1].Until != 4000 {
		t.Fatal(doc)
	}
	for _, s := range []string{"version: '1.0'\nversion: '1.0'\nlines: []", "version: '1.0'\nlines: []\n---\nx: y", "version: '2.0'\nlines: []"} {
		if tbLyricsfile(s) != nil {
			t.Fatal("invalid document accepted", s)
		}
	}
	if !reflect.DeepEqual(tbPreview(200000, 60000, 30000, 30000), int64(60000)) || tbPreview(200000, 60000, 30000, 200000) != 0 {
		t.Fatal("preview mismatch")
	}
}

func TestTaskbarPreparedQueryParity(t *testing.T) {
	data, err := os.ReadFile("testdata/taskbar-parity.json")
	if err != nil {
		t.Fatal(err)
	}
	var cases []struct {
		Title, Artist, CandidateTitle, CandidateArtist string
		Duration, CandidateDuration                    int64
		Score                                          int
	}
	if err = json.Unmarshal(data, &cases); err != nil {
		t.Fatal(err)
	}
	for i, c := range cases {
		r := request{Title: c.Title, Artist: c.Artist, DurationMS: c.Duration}
		h := hit{Title: c.CandidateTitle, Artists: []string{c.CandidateArtist}, DurationMS: c.CandidateDuration}
		q := tbPrepareQuery(r)
		got := q.score(h)
		want := tbScore(r, h)
		if got != want || got != c.Score {
			t.Errorf("case %d %q/%q vs %q/%q prepared=%d tbScore=%d fixture=%d", i, c.Title, c.Artist, c.CandidateTitle, c.CandidateArtist, got, want, c.Score)
		}
	}

	edgeCases := []struct {
		r    request
		h    hit
		want int
	}{
		{request{Title: "", Artist: "A"}, hit{Title: "Song", Artists: []string{"A"}}, 0},
		{request{Title: "   ", Artist: "A"}, hit{Title: "Song", Artists: []string{"A"}}, 0},
		{request{Title: "Unknown Title", Artist: "A"}, hit{Title: "Unknown Title", Artists: []string{"A"}}, 0},
		{request{Title: "Song [AI孙燕姿]", Artist: "A"}, hit{Title: "Song [AI 孙燕姿]", Artists: []string{"A"}}, 99},
		{request{Title: "Song (live版)", Artist: "A"}, hit{Title: "Song (Live)", Artists: []string{"A"}}, 99},
		{request{Title: "夜航🎵", Artist: "Élodie"}, hit{Title: "夜航🎵", Artists: []string{"Élodie"}}, 100},
		{request{Title: "夜航🎵", Artist: "Élodie"}, hit{Title: "夜航🎵", Artists: []string{"élodie"}}, 0},
	}
	if !reflect.DeepEqual(tbTags("Song [AI孙燕姿]"), []string{"ai"}) {
		t.Fatalf("tbTags CJK-adjacent ai=%v want [ai]", tbTags("Song [AI孙燕姿]"))
	}
	if !reflect.DeepEqual(tbTags("Song (live版)"), []string{"live"}) {
		t.Fatalf("tbTags CJK-adjacent live=%v want [live]", tbTags("Song (live版)"))
	}
	for i, tc := range edgeCases {
		q := tbPrepareQuery(tc.r)
		got := q.score(tc.h)
		direct := tbScore(tc.r, tc.h)
		if got != direct {
			t.Errorf("edge %d prepared=%d != tbScore=%d", i, got, direct)
		}
		if tc.want >= 0 && got != tc.want {
			t.Errorf("edge %d got=%d want=%d", i, got, tc.want)
		}
	}
}

func BenchmarkTbScoreSearch(b *testing.B) {
	r := request{Title: "海闊天空 (Live)", Artist: "BEYOND / 周杰倫 (feat. 陈奕迅)", DurationMS: 326000}
	hits := []hit{
		{Title: "海阔天空 (Live)", Artists: []string{"BEYOND", "周杰伦", "陈奕迅"}, DurationMS: 326000},
		{Title: "海阔天空 (现场版)", Artists: []string{"BEYOND"}, DurationMS: 325000},
		{Title: "海闊天空 (Deluxe)", Artists: []string{"BEYOND"}, DurationMS: 326500},
		{Title: "海阔天空 (Acoustic)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "海阔天空 [AI 孙燕姿]", Artists: []string{"AI 孙燕姿"}, DurationMS: 326000},
		{Title: "海阔天空 (Instrumental)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "光辉岁月 (Live)", Artists: []string{"BEYOND"}, DurationMS: 300000},
		{Title: "Song (English Version)", Artists: []string{"Élodie"}, DurationMS: 240000},
		{Title: "海阔天空 - Live", Artists: []string{"BEYOND / 周杰伦 / 陈奕迅"}, DurationMS: 327000},
		{Title: "海阔天空 (Remix)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "晴天", Artists: []string{"周杰伦"}, DurationMS: 269000},
		{Title: "夜航🎵", Artists: []string{"陈奕迅"}, DurationMS: 240000},
		{Title: "海阔天空 (演唱会)", Artists: []string{"BEYOND", "周杰伦", "陈奕迅"}, DurationMS: 328000},
		{Title: "海阔天空 (Remastered)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "海阔天空 (Cover)", Artists: []string{"未知歌手"}, DurationMS: 326000},
		{Title: "海阔天空 (Demo)", Artists: []string{"BEYOND"}, DurationMS: 310000},
		{Title: "海阔天空 (DJ版)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "海阔天空 (国语版)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "海阔天空 (Ver. 2024)", Artists: []string{"BEYOND"}, DurationMS: 326000},
		{Title: "海阔天空", Artists: []string{"BEYOND", "周杰伦", "陈奕迅"}, DurationMS: 326000},
	}
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		q := tbPrepareQuery(r)
		total := 0
		for _, h := range hits {
			total += q.score(h)
		}
		if total < 0 {
			b.Fatal(total)
		}
	}
}

func BenchmarkTbTagsText(b *testing.B) {
	inputs := []string{
		"Live Version",
		"Deluxe Edition",
		"AI翻唱",
		"Acoustic Unplugged",
		"普通话 现场版",
		"Anniversary Special Edit",
		"Remastered 2024",
		"Instrumental Karaoke",
	}
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		n := 0
		for _, s := range inputs {
			n += len(tbTagsText(s))
		}
		if n < 0 {
			b.Fatal(n)
		}
	}
}

func BenchmarkTbLyricsfile(b *testing.B) {
	var sb strings.Builder
	sb.WriteString("version: '1.0'\nlines:\n")
	for line := 0; line < 60; line++ {
		start := line * 4000
		sb.WriteString("  - start_ms: ")
		sb.WriteString(string(rune('0' + (start/100000)%10)))
		sb.WriteString(string(rune('0' + (start/10000)%10)))
		sb.WriteString(string(rune('0' + (start/1000)%10)))
		sb.WriteString("000\n    end_ms: ")
		end := start + 3800
		sb.WriteString(string(rune('0' + (end/100000)%10)))
		sb.WriteString(string(rune('0' + (end/10000)%10)))
		sb.WriteString(string(rune('0' + (end/1000)%10)))
		sb.WriteString("800\n    words:\n")
		for w := 0; w < 20; w++ {
			ws := start + w*180
			sb.WriteString("      - {start_ms: ")
			sb.WriteString(string(rune('0' + (ws/100000)%10)))
			sb.WriteString(string(rune('0' + (ws/10000)%10)))
			sb.WriteString(string(rune('0' + (ws/1000)%10)))
			sb.WriteString(string(rune('0' + (ws/100)%10)))
			sb.WriteString(string(rune('0' + (ws/10)%10)))
			sb.WriteString("0, text: 'word '}\n")
		}
	}
	doc := sb.String()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if d := tbLyricsfile(doc); d == nil || len(d.Lines) != 60 {
			b.Fatal(d)
		}
	}
}

func resetLRCLIBCooldownForTest(t *testing.T) {
	t.Helper()
	tbLrclib.Lock()
	tbLrclib.retryAt = time.Time{}
	tbLrclib.Unlock()
	t.Cleanup(func() {
		tbLrclib.Lock()
		tbLrclib.retryAt = time.Time{}
		tbLrclib.Unlock()
	})
}

func TestTaskbarLRCLIBConcurrentRequestsDoNotBlock(t *testing.T) {
	resetLRCLIBCooldownForTest(t)

	c := newClient()
	var inFlight atomic.Int32
	bothStarted := make(chan struct{})
	release := make(chan struct{})
	var closeOnce sync.Once

	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		if inFlight.Add(1) == 2 {
			closeOnce.Do(func() { close(bothStarted) })
		}
		select {
		case <-release:
			return tbResponse(`{"syncedLyrics":"[00:01.00]ok"}`), nil
		case <-r.Context().Done():
			return nil, r.Context().Err()
		}
	})

	errs := make(chan error, 2)
	for i := 0; i < 2; i++ {
		go func() {
			_, err := c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=Song", "")
			errs <- err
		}()
	}

	select {
	case <-bothStarted:
		close(release)
	case <-time.After(2 * time.Second):
		close(release)
		t.Fatal("second LRCLIB request was blocked by the first request")
	}

	for i := 0; i < 2; i++ {
		if err := <-errs; err != nil {
			t.Fatalf("concurrent LRCLIB request %d failed: %v", i, err)
		}
	}
}

func TestTaskbarLRCLIBCancelNotBlockedBySlowRequest(t *testing.T) {
	resetLRCLIBCooldownForTest(t)

	c := newClient()
	firstStarted := make(chan struct{})
	releaseFirst := make(chan struct{})
	var firstOnce sync.Once

	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		if r.URL.Query().Get("track_name") == "slow" {
			firstOnce.Do(func() { close(firstStarted) })
			<-releaseFirst
			return tbResponse(`{"syncedLyrics":"[00:01.00]slow"}`), nil
		}
		<-r.Context().Done()
		return nil, r.Context().Err()
	})

	firstDone := make(chan error, 1)
	go func() {
		_, err := c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=slow", "")
		firstDone <- err
	}()

	select {
	case <-firstStarted:
	case <-time.After(2 * time.Second):
		close(releaseFirst)
		t.Fatal("slow request did not start")
	}

	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	start := time.Now()
	_, err := c.tbGet(ctx, "https://lrclib.net/api/get?track_name=fast", "")
	elapsed := time.Since(start)
	close(releaseFirst)

	if !errors.Is(err, context.Canceled) {
		t.Fatalf("expected context.Canceled, got %v", err)
	}
	if elapsed > 500*time.Millisecond {
		t.Fatalf("canceled LRCLIB request took %v, expected immediate return", elapsed)
	}
	if err := <-firstDone; err != nil {
		t.Fatalf("slow request failed: %v", err)
	}
}

func TestTaskbarLRCLIBMonotonicCooldown(t *testing.T) {
	resetLRCLIBCooldownForTest(t)

	c := newClient()
	firstEntered := make(chan struct{})
	secondEntered := make(chan struct{})
	releaseFirst := make(chan struct{})
	releaseSecond := make(chan struct{})

	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		switch r.URL.Query().Get("track_name") {
		case "long":
			close(firstEntered)
			<-releaseFirst
			return &http.Response{
				StatusCode: 429,
				Header:     http.Header{"Retry-After": []string{"60"}},
				Body:       io.NopCloser(strings.NewReader("")),
			}, nil
		case "short":
			close(secondEntered)
			<-releaseSecond
			return &http.Response{
				StatusCode: 503,
				Header:     http.Header{"Retry-After": []string{"5"}},
				Body:       io.NopCloser(strings.NewReader("")),
			}, nil
		default:
			return tbResponse(`{}`), nil
		}
	})

	doneLong := make(chan error, 1)
	doneShort := make(chan error, 1)
	go func() {
		_, err := c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=long", "")
		doneLong <- err
	}()
	go func() {
		_, err := c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=short", "")
		doneShort <- err
	}()

	<-firstEntered
	<-secondEntered

	// Finish the 60s 429 first, then the 5s 503 out of order.
	close(releaseFirst)
	if err := <-doneLong; err == nil {
		t.Fatal("expected HTTP 429 error")
	}
	tbLrclib.Lock()
	afterLong := tbLrclib.retryAt
	tbLrclib.Unlock()

	close(releaseSecond)
	if err := <-doneShort; err == nil {
		t.Fatal("expected HTTP 503 error")
	}
	tbLrclib.Lock()
	afterShort := tbLrclib.retryAt
	tbLrclib.Unlock()

	if afterShort.Before(afterLong) {
		t.Fatalf("shorter Retry-After overwrote longer cooldown: %v < %v", afterShort, afterLong)
	}
	if time.Until(afterShort) < 50*time.Second {
		t.Fatalf("expected cooldown >= 50s remaining, got %v", time.Until(afterShort))
	}

	_, err := c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=blocked", "")
	if err == nil || err.Error() != "LRCLIB retry cooldown" {
		t.Fatalf("expected LRCLIB retry cooldown error, got %v", err)
	}
}
