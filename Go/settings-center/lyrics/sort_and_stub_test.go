package lyrics

import (
	"cmp"
	"slices"
	"strconv"
	"sync"
	"testing"
)

func TestParseLyricsFileStableSortEdgeCases(t *testing.T) {
	// Empty and invalid YAML inputs must return nil safely.
	for _, raw := range []string{"", "   ", "not: [valid", "lines: []"} {
		if doc := tbLyricsfile(raw); doc != nil {
			t.Fatalf("tbLyricsfile(%q) = %+v, want nil", raw, doc)
		}
	}

	// Single line edge case.
	single := "version: \"1.0\"\nlines:\n  - start_ms: 1500\n    text: solo\n"
	doc := tbLyricsfile(single)
	if doc == nil || len(doc.Lines) != 1 || doc.Lines[0].At != 1500 || doc.Lines[0].Text != "solo" {
		t.Fatalf("single line parse = %+v, want 1 line at 1500", doc)
	}

	// Out-of-order + duplicate timestamps must sort ascending by At while preserving
	// input order for equal At values (stable sort).
	dupYAML := `version: "1.0"
lines:
  - start_ms: 3000
    text: third
  - start_ms: 1000
    text: first-a
  - start_ms: 1000
    text: first-b
  - start_ms: 2000
    text: second
  - start_ms: 1000
    text: first-c
`
	doc = tbLyricsfile(dupYAML)
	if doc == nil || len(doc.Lines) != 5 {
		t.Fatalf("duplicate timestamp parse = %+v, want 5 lines", doc)
	}
	wantTexts := []string{"first-a", "first-b", "first-c", "second", "third"}
	wantAts := []int64{1000, 1000, 1000, 2000, 3000}
	for i := range wantTexts {
		if doc.Lines[i].Text != wantTexts[i] || doc.Lines[i].At != wantAts[i] {
			t.Fatalf("line[%d] = (%d, %q), want (%d, %q)", i, doc.Lines[i].At, doc.Lines[i].Text, wantAts[i], wantTexts[i])
		}
	}
}

func TestQueryTagsSortEquivalence(t *testing.T) {
	// Reordered version tags in title must normalize to the same sorted tagsKey.
	q1 := newTBQuery(request{Title: "Song (Live) (Acoustic)", Artist: "Artist", DurationMS: 200000})
	q2 := newTBQuery(request{Title: "Song (Acoustic) (Live)", Artist: "Artist", DurationMS: 200000})
	if q1.tagsKey != q2.tagsKey {
		t.Fatalf("reordered tagsKey mismatch: %q vs %q", q1.tagsKey, q2.tagsKey)
	}

	score := q1.score(hit{Title: "Song (Acoustic) (Live)", Artists: []string{"Artist"}, DurationMS: 200000})
	if score < 90 {
		t.Fatalf("reordered tag match score = %d, want >= 90", score)
	}
	if mismatch := q1.score(hit{Title: "Song (Acoustic)", Artists: []string{"Artist"}, DurationMS: 200000}); mismatch != 0 {
		t.Fatalf("mismatched tag score = %d, want 0", mismatch)
	}

	// Empty and single-tag titles must not panic or mis-score.
	qEmpty := newTBQuery(request{Title: "", Artist: ""})
	if qEmpty.valid {
		t.Fatalf("empty title query should be invalid")
	}
	qSingle := newTBQuery(request{Title: "Track (Remix)", Artist: "Band", DurationMS: 180000})
	if got := qSingle.score(hit{Title: "Track (Remix)", Artists: []string{"Band"}, DurationMS: 180000}); got < 95 {
		t.Fatalf("single tag match score = %d, want >= 95", got)
	}
}

func TestScoreRankingStableSortEquivalence(t *testing.T) {
	rank := func(in []hit) []hit {
		out := slices.Clone(in)
		slices.SortStableFunc(out, func(a, b hit) int {
			sa, _ := strconv.Atoi(a.Extra["score"])
			sb, _ := strconv.Atoi(b.Extra["score"])
			return cmp.Compare(sb, sa)
		})
		return out
	}

	// Nil and empty slices.
	if got := rank(nil); got != nil {
		t.Fatalf("rank(nil) = %v, want nil", got)
	}
	if got := rank([]hit{}); len(got) != 0 {
		t.Fatalf("rank(empty) len = %d, want 0", len(got))
	}

	// Single element.
	single := rank([]hit{{ID: "only", Extra: map[string]string{"score": "85"}}})
	if len(single) != 1 || single[0].ID != "only" {
		t.Fatalf("rank(single) = %+v", single)
	}

	// Duplicate scores + invalid/missing scores preserve relative order.
	input := []hit{
		{ID: "a-80", Extra: map[string]string{"score": "80"}},
		{ID: "b-95", Extra: map[string]string{"score": "95"}},
		{ID: "c-bad", Extra: map[string]string{"score": "invalid"}},
		{ID: "d-95", Extra: map[string]string{"score": "95"}},
		{ID: "e-80", Extra: map[string]string{"score": "80"}},
		{ID: "f-nil", Extra: nil},
	}
	got := rank(input)
	wantIDs := []string{"b-95", "d-95", "a-80", "e-80", "c-bad", "f-nil"}
	for i, want := range wantIDs {
		if got[i].ID != want {
			t.Fatalf("rank[%d] = %q, want %q (full=%+v)", i, got[i].ID, want, got)
		}
	}
}

func TestPlatformCharHelpersAndSimpleOSConcurrent(t *testing.T) {
	if tbLowerUnit('A') != 'a' || tbLowerUnit('z') != 'z' || tbLowerUnit('5') != '5' {
		t.Fatal("tbLowerUnit ASCII mismatch")
	}
	if !tbSpaceUnit(' ') || !tbSpaceUnit('\t') || !tbSpaceUnit('\n') || tbSpaceUnit('a') {
		t.Fatal("tbSpaceUnit ASCII mismatch")
	}
	if !tbAlnumUnit('0') || !tbAlnumUnit('Z') || !tbAlnumUnit('m') || tbAlnumUnit('-') {
		t.Fatal("tbAlnumUnit ASCII mismatch")
	}
	if got := tbSimpleOS(""); got != "" {
		t.Fatalf("tbSimpleOS empty = %q", got)
	}
	if got := tbSimpleOS("Hello World"); got != "Hello World" {
		t.Fatalf("tbSimpleOS ASCII = %q", got)
	}
	if got := tbSimpleOS("陳奕迅 現場"); got != "陈奕迅 现场" {
		t.Fatalf("tbSimpleOS traditional = %q, want %q", got, "陈奕迅 现场")
	}

	var wg sync.WaitGroup
	for i := 0; i < 8; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			if got := tbSimpleOS("音樂專輯"); got != "音乐专辑" {
				t.Errorf("concurrent tbSimpleOS = %q, want %q", got, "音乐专辑")
			}
		}()
	}
	wg.Wait()
}
