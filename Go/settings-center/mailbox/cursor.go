package mailbox

// InboxCursor belongs to one account. The first successful check and any
// UIDVALIDITY change establish a baseline without replaying old messages.
type InboxCursor struct {
	validity, seen uint32
}

func (c *InboxCursor) Observe(inbox Inbox) []Message {
	var fresh []Message
	if inbox.Validity != 0 && inbox.Validity == c.validity {
		// Recent returns messages in descending UID order; bound body checks.
		for _, msg := range inbox.Messages {
			if len(fresh) == 3 || msg.UID <= c.seen {
				break
			}
			fresh = append(fresh, msg)
		}
	}
	if c.validity != inbox.Validity {
		c.seen = 0
	}
	c.validity = inbox.Validity
	if len(inbox.Messages) != 0 {
		c.seen = max(c.seen, inbox.Messages[0].UID)
	}
	return fresh
}
