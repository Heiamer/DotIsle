package main

func field(state map[string]any, path ...string) any {
	var cur any = state
	for i, key := range path {
		m, ok := cur.(map[string]any)
		if !ok {
			return nil
		}
		cur = m[key]
		if i == len(path)-1 {
			return cur
		}
	}
	return nil
}
