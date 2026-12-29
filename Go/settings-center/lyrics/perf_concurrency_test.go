package lyrics

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

func resetLrclibCooldownForTest(t *testing.T) {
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

func TestLrclibConcurrentNoHeadOfLineBlocking(t *testing.T) {
	resetLrclibCooldownForTest(t)

	startedSlow := make(chan struct{})
	releaseSlow := make(chan struct{})
	var inFlight atomic.Int32
	var maxConcurrent atomic.Int32

	c := newClient()
	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		cur := inFlight.Add(1)
		for {
			prev := maxConcurrent.Load()
			if cur <= prev || maxConcurrent.CompareAndSwap(prev, cur) {
				break
			}
		}
		defer inFlight.Add(-1)

		if strings.Contains(r.URL.RawQuery, "track_name=SlowTrack") {
			close(startedSlow)
			select {
			case <-releaseSlow:
				return tbResponse(`{"syncedLyrics":"[00:01.00]slow"}`), nil
			case <-r.Context().Done():
				return nil, r.Context().Err()
			}
		}
		return tbResponse(`{"syncedLyrics":"[00:01.00]fast"}`), nil
	})

	var slowErr error
	slowDone := make(chan struct{})
	go func() {
		defer close(slowDone)
		_, slowErr = c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=SlowTrack&artist_name=A&duration=200", "")
	}()

	select {
	case <-startedSlow:
	case <-time.After(2 * time.Second):
		t.Fatal("slow LRCLIB request did not start in time")
	}

	// Fast request must complete immediately without being blocked by SlowTrack.
	fastCtx, cancelFast := context.WithTimeout(context.Background(), time.Second)
	defer cancelFast()
	start := time.Now()
	got, err := c.tbGet(fastCtx, "https://lrclib.net/api/get?track_name=FastTrack&artist_name=B&duration=200", "")
	elapsed := time.Since(start)
	if err != nil {
		close(releaseSlow)
		<-slowDone
		t.Fatalf("fast LRCLIB request failed: %v", err)
	}
	if text(field(got, "syncedLyrics")) != "[00:01.00]fast" {
		close(releaseSlow)
		<-slowDone
		t.Fatalf("unexpected fast payload: %#v", got)
	}
	if elapsed > 300*time.Millisecond {
		close(releaseSlow)
		<-slowDone
		t.Fatalf("fast LRCLIB request took %v, expected immediate completion without HOL blocking", elapsed)
	}
	if maxConcurrent.Load() < 2 {
		close(releaseSlow)
		<-slowDone
		t.Fatalf("expected concurrent LRCLIB flights >= 2, got %d", maxConcurrent.Load())
	}

	close(releaseSlow)
	<-slowDone
	if slowErr != nil {
		t.Fatalf("slow LRCLIB request failed: %v", slowErr)
	}
}

func TestLrclibContextCancellationDuringConcurrentFlight(t *testing.T) {
	resetLrclibCooldownForTest(t)

	startedA := make(chan struct{})
	releaseA := make(chan struct{})

	c := newClient()
	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		if strings.Contains(r.URL.RawQuery, "track_name=BlockedA") {
			close(startedA)
			select {
			case <-releaseA:
				return tbResponse(`{"syncedLyrics":"[00:01.00]a"}`), nil
			case <-r.Context().Done():
				return nil, r.Context().Err()
			}
		}
		<-r.Context().Done()
		return nil, r.Context().Err()
	})

	doneA := make(chan struct{})
	go func() {
		defer close(doneA)
		_, _ = c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=BlockedA&artist_name=A&duration=200", "")
	}()
	<-startedA

	// Pre-canceled context returns immediately.
	preCtx, preCancel := context.WithCancel(context.Background())
	preCancel()
	if _, err := c.tbGet(preCtx, "https://lrclib.net/api/get?track_name=PreCanceled&artist_name=B&duration=200", ""); !errors.Is(err, context.Canceled) {
		close(releaseA)
		<-doneA
		t.Fatalf("expected context.Canceled for pre-canceled ctx, got %v", err)
	}

	// Active request canceled while BlockedA is still running returns promptly.
	cancelCtx, cancel := context.WithCancel(context.Background())
	go func() {
		time.Sleep(30 * time.Millisecond)
		cancel()
	}()
	start := time.Now()
	_, err := c.tbGet(cancelCtx, "https://lrclib.net/api/get?track_name=CancelMe&artist_name=C&duration=200", "")
	if !errors.Is(err, context.Canceled) {
		close(releaseA)
		<-doneA
		t.Fatalf("expected context.Canceled, got %v", err)
	}
	if elapsed := time.Since(start); elapsed > 500*time.Millisecond {
		close(releaseA)
		<-doneA
		t.Fatalf("canceled LRCLIB request took %v, expected prompt cancellation", elapsed)
	}

	close(releaseA)
	<-doneA
}

func TestLrclibRetryAfterCooldownConcurrentRace(t *testing.T) {
	resetLrclibCooldownForTest(t)

	var hits atomic.Int32
	c := newClient()
	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		n := hits.Add(1)
		if n <= 2 {
			h := http.Header{}
			h.Set("Retry-After", "2")
			return &http.Response{
				StatusCode: http.StatusTooManyRequests,
				Body:       io.NopCloser(strings.NewReader("rate limited")),
				Header:     h,
			}, nil
		}
		return tbResponse(`{"syncedLyrics":"ok"}`), nil
	})

	var wg sync.WaitGroup
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			_, _ = c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=RateLimit&artist_name=A&duration=200", "")
		}()
	}
	wg.Wait()

	// Subsequent call must hit cooldown immediately without issuing HTTP call.
	before := hits.Load()
	_, err := c.tbGet(context.Background(), "https://lrclib.net/api/get?track_name=After429&artist_name=A&duration=200", "")
	if err == nil || !strings.Contains(err.Error(), "cooldown") {
		t.Fatalf("expected LRCLIB retry cooldown error, got %v", err)
	}
	if hits.Load() != before {
		t.Fatalf("cooldown call unexpectedly hit HTTP transport: before=%d after=%d", before, hits.Load())
	}
}

func TestWorkerPanicRecoveryAndSlotReuse(t *testing.T) {
	resetLrclibCooldownForTest(t)

	c := newClient()
	c.http.Transport = tbTransport(func(r *http.Request) (*http.Response, error) {
		if strings.Contains(r.URL.RawQuery, "track_name=PanicTrack") {
			panic("simulated transport explosion")
		}
		return tbResponse(`{"syncedLyrics":"[00:01.00]alive"}`), nil
	})

	inR, inW := io.Pipe()
	outR, outW := io.Pipe()
	serveErrCh := make(chan error, 1)
	go func() {
		err := serve(inR, outW, c)
		_ = outW.Close()
		serveErrCh <- err
	}()

	results := make(map[uint64]result)
	readDone := make(chan error, 1)
	go func() {
		scanner := bufio.NewScanner(outR)
		for scanner.Scan() {
			var r result
			if err := json.Unmarshal(scanner.Bytes(), &r); err != nil {
				readDone <- fmt.Errorf("unmarshal response: %w", err)
				return
			}
			if _, dup := results[r.ID]; dup {
				readDone <- fmt.Errorf("duplicate response emitted for request ID %d", r.ID)
				return
			}
			results[r.ID] = r
			if len(results) == 35 {
				_ = inW.Close()
			}
		}
		readDone <- scanner.Err()
	}()

	enc := json.NewEncoder(inW)
	// 先发送 2 条会触发 panic 的请求与 30 条正常并发请求，随后再发送 3 条请求验证 panic 后槽位已完整回收。
	for id := uint64(1); id <= 35; id++ {
		title := fmt.Sprintf("Track-%d", id)
		if id == 1 || id == 5 {
			title = "PanicTrack"
		}
		if err := enc.Encode(request{
			ID:         id,
			Version:    Protocol,
			Op:         "taskbar-fetch",
			Source:     "LRCLIB",
			Title:      title,
			Artist:     "Artist",
			DurationMS: 180000,
			TimeoutMS:  5000,
		}); err != nil {
			t.Fatalf("encode request %d: %v", id, err)
		}
	}

	if err := <-readDone; err != nil {
		t.Fatalf("read responses: %v", err)
	}
	if err := <-serveErrCh; err != nil {
		t.Fatalf("serve failed after recovered panic: %v", err)
	}
	if len(results) != 35 {
		t.Fatalf("expected 35 responses, got %d", len(results))
	}
	for _, panicID := range []uint64{1, 5} {
		r := results[panicID]
		if !strings.Contains(r.Error, "lyric worker panic: simulated transport explosion") {
			t.Fatalf("request %d expected panic error response, got %+v", panicID, r)
		}
	}
	okCount := 0
	for id := uint64(1); id <= 35; id++ {
		if id == 1 || id == 5 {
			continue
		}
		r := results[id]
		if r.Error == "" && r.Payload != nil && r.Payload.Original == "[00:01.00]alive" {
			okCount++
		}
	}
	if okCount == 0 {
		t.Fatalf("expected healthy concurrent requests to succeed after panic recovery, got 0")
	}
}

func TestTBQueryScoreParityAndConcurrentSafety(t *testing.T) {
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
	var wg sync.WaitGroup
	for g := 0; g < 4; g++ {
		start := g * len(cases) / 4
		end := (g + 1) * len(cases) / 4
		wg.Add(1)
		go func(sliceIdx int) {
			defer wg.Done()
			for i := start; i < end; i++ {
				c := cases[i]
				r := request{Title: c.Title, Artist: c.Artist, DurationMS: c.Duration}
				h := hit{Title: c.CandidateTitle, Artists: []string{c.CandidateArtist}, DurationMS: c.CandidateDuration}
				q := newTBQuery(r)
				if got := q.score(h); got != c.Score {
					t.Errorf("worker %d case %d: q.score=%d want=%d", sliceIdx, i, got, c.Score)
				}
			}
		}(g)
	}
	wg.Wait()
}

// baselineContainsLegacy mirrors the pre-optimization tbContains implementation
// (re-normalizing on every alias and allocating string slices per character position)
// for apples-to-apples benchmark comparison on the same host.
func baselineContainsLegacy(raw, word string) bool {
	s, w := []rune(tbLower(tbSimple(raw))), []rune(tbLower(word))
	if len(w) == 0 {
		return false
	}
	ascii := true
	for _, r := range w {
		if r >= 128 || !tbAlnum(r) && r != '.' {
			ascii = false
		}
	}
	for i := 0; i+len(w) <= len(s); i++ {
		if string(s[i:i+len(w)]) == string(w) && (!ascii || i == 0 || !tbAlnum(s[i-1])) && (!ascii || i+len(w) == len(s) || !tbAlnum(s[i+len(w)])) {
			return true
		}
	}
	return false
}

func baselineTagsTextLegacy(s string) []string {
	var tags []string
	for _, g := range tbVersionWords {
		for _, a := range g.aliases {
			if baselineContainsLegacy(s, a) {
				tags = append(tags, g.tag)
				break
			}
		}
	}
	if len(tags) == 0 {
		for _, a := range []string{"version", "ver.", "edit", "special", "anniversary"} {
			if baselineContainsLegacy(s, a) {
				tags = append(tags, "version")
				break
			}
		}
	}
	return tags
}

func BenchmarkTBTagsTextBaselineLegacy(b *testing.B) {
	samples := []string{
		"海闊天空 (Live 演唱會版)",
		"Love Story (Taylor's Version)",
		"晴天 (2024 Remastered)",
		"Ordinary Acoustic Track",
	}
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		_ = baselineTagsTextLegacy(samples[i%len(samples)])
	}
}

func BenchmarkTBTagsTextOptimized(b *testing.B) {
	samples := []string{
		"海闊天空 (Live 演唱會版)",
		"Love Story (Taylor's Version)",
		"晴天 (2024 Remastered)",
		"Ordinary Acoustic Track",
	}
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		_ = tbTagsText(samples[i%len(samples)])
	}
}

func BenchmarkTBScoreBatchPerCandidate(b *testing.B) {
	r := request{Title: "海闊天空 (Live)", Artist: "Beyond / 黃家駒", DurationMS: 326000}
	candidates := make([]hit, 20)
	for i := range candidates {
		candidates[i] = hit{
			ID:         "id",
			Title:      "海阔天空 (Live)",
			Artists:    []string{"Beyond", "黄家驹"},
			DurationMS: 326000 + int64(i*200),
		}
	}
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		for _, h := range candidates {
			_ = tbScore(r, h)
		}
	}
}

func BenchmarkTBScoreBatchPreNormalized(b *testing.B) {
	r := request{Title: "海闊天空 (Live)", Artist: "Beyond / 黃家駒", DurationMS: 326000}
	candidates := make([]hit, 20)
	for i := range candidates {
		candidates[i] = hit{
			ID:         "id",
			Title:      "海阔天空 (Live)",
			Artists:    []string{"Beyond", "黄家驹"},
			DurationMS: 326000 + int64(i*200),
		}
	}
	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		q := newTBQuery(r)
		for _, h := range candidates {
			_ = q.score(h)
		}
	}
}
