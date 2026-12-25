package mailbox

import (
	"cmp"
	"slices"
	"testing"
)

func TestMessageUIDDescendingSortEquivalence(t *testing.T) {
	sortDesc := func(msgs []Message) {
		slices.SortFunc(msgs, func(a, b Message) int { return cmp.Compare(b.UID, a.UID) })
	}

	// Nil and empty slices must not panic.
	var nilSlice []Message
	sortDesc(nilSlice)
	emptySlice := []Message{}
	sortDesc(emptySlice)

	// Single element.
	single := []Message{{UID: 42, Subject: "only"}}
	sortDesc(single)
	if len(single) != 1 || single[0].UID != 42 {
		t.Fatalf("single sort = %+v", single)
	}

	// Unsorted with duplicates -> descending UID order.
	msgs := []Message{
		{UID: 10, Subject: "a"},
		{UID: 300, Subject: "b"},
		{UID: 10, Subject: "c"},
		{UID: 50, Subject: "d"},
		{UID: 0, Subject: "e"},
	}
	sortDesc(msgs)
	wantUIDs := []uint32{300, 50, 10, 10, 0}
	for i, want := range wantUIDs {
		if msgs[i].UID != want {
			t.Fatalf("msgs[%d].UID = %d, want %d", i, msgs[i].UID, want)
		}
	}
}
