//go:build !windows

package themes

import "fmt"

func callService(method string, _ map[string]any, _ any) error {
	return fmt.Errorf("%w: dotisle_themes.dll (%s)", ErrUnsupportedPlatform, method)
}
