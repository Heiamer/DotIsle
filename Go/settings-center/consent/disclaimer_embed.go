package consent

import _ "embed"

//go:embed disclaimer.zh-CN.txt
var disclaimerZhCN string

//go:embed disclaimer.en-US.txt
var disclaimerEnUS string

// Text preserves backwards compatibility with callers expecting the default disclaimer text.
var Text = disclaimerZhCN
