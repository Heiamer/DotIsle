package lyrics

import (
	"bufio"
	"bytes"
	"encoding/json"
	"io"
	"strings"
	"testing"
)

// TestLyricsWorkerServeEndToEnd verifies the headless --lyrics-worker JSON-RPC
// protocol over streaming pipes: ping, taskbar-plan, unknown-op error handling,
// and clean EOF termination.
func TestLyricsWorkerServeEndToEnd(t *testing.T) {
	inR, inW := io.Pipe()
	outR, outW := io.Pipe()

	serveErr := make(chan error, 1)
	go func() {
		serveErr <- Serve(inR, outW)
		_ = outW.Close()
	}()

	enc := json.NewEncoder(inW)
	dec := bufio.NewScanner(outR)

	readReply := func() result {
		t.Helper()
		if !dec.Scan() {
			t.Fatalf("unexpected EOF from lyrics worker (err=%v)", dec.Err())
		}
		var r result
		if err := json.Unmarshal(dec.Bytes(), &r); err != nil {
			t.Fatalf("decode worker reply %q: %v", dec.Text(), err)
		}
		return r
	}

	// 1. Ping request
	if err := enc.Encode(request{ID: 1, Version: Protocol, Op: "ping", TimeoutMS: 2000}); err != nil {
		t.Fatalf("encode ping: %v", err)
	}
	r1 := readReply()
	if r1.ID != 1 || r1.Error != "" {
		t.Fatalf("ping reply = %+v, want ID=1 without error", r1)
	}

	// 2. Deterministic local taskbar-plan query normalization (offline)
	if err := enc.Encode(request{
		ID:        2,
		Version:   Protocol,
		Op:        "taskbar-plan",
		Title:     "Afterglow (Live)",
		Artist:    "DotIsle",
		TimeoutMS: 2000,
	}); err != nil {
		t.Fatalf("encode taskbar-plan: %v", err)
	}
	r2 := readReply()
	if r2.ID != 2 || r2.Error != "" || len(r2.Hits) == 0 {
		t.Fatalf("taskbar-plan reply = %+v, want non-empty hits without error", r2)
	}

	// 3. Unknown op returns structured error without terminating worker
	if err := enc.Encode(request{ID: 3, Version: Protocol, Op: "nonexistent-op", TimeoutMS: 2000}); err != nil {
		t.Fatalf("encode unknown op: %v", err)
	}
	r3 := readReply()
	if r3.ID != 3 || !strings.Contains(r3.Error, "unknown lyric operation") {
		t.Fatalf("unknown op reply = %+v, want unknown lyric operation error", r3)
	}

	// 4. Closing stdin cleanly stops Serve with nil error
	_ = inW.Close()
	if err := <-serveErr; err != nil {
		t.Fatalf("Serve returned error on clean EOF: %v", err)
	}
}

func TestLyricsWorkerRejectsInvalidProtocolVersion(t *testing.T) {
	in := bytes.NewBufferString(`{"ID":1,"Version":99,"Op":"ping","TimeoutMS":1000}` + "\n")
	var out bytes.Buffer
	if err := Serve(in, &out); err == nil {
		t.Fatal("expected Serve to reject unsupported protocol version")
	}
}
