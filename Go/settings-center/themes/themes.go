// Package themes calls the island's own dotisle_themes.dll over its stable C/JSON ABI
// (dotisle-module-api), so the Go front-end resolves palettes with exactly the same
// algorithm as the Vello UI — no duplicated color math.
package themes

import (
	"errors"
	"os"
	"path/filepath"
)

// ErrUnsupportedPlatform is returned on non-Windows platforms where dotisle_themes.dll
// cannot be loaded.
var ErrUnsupportedPlatform = errors.New("themes native module is only supported on Windows")

func moduleDir() string {
	if dir := os.Getenv("DOTISLE_MODULE_DIR"); dir != "" {
		return dir
	}
	exe, err := os.Executable()
	if err != nil {
		return ""
	}
	return filepath.Dir(exe)
}

// Call sends {"method":..., "args":...} and fills out with reply.value.
func Call(method string, args map[string]any, out any) error {
	return callService(method, args, out)
}

// Scheme is the 16-role palette the Vello widgets consume.
type Scheme struct {
	Primary              uint32 `json:"primary"`
	OnPrimary            uint32 `json:"on_primary"`
	PrimaryContainer     uint32 `json:"primary_container"`
	OnPrimaryContainer   uint32 `json:"on_primary_container"`
	SecondaryContainer   uint32 `json:"secondary_container"`
	OnSecondaryContainer uint32 `json:"on_secondary_container"`
	TertiaryContainer    uint32 `json:"tertiary_container"`
	OnTertiaryContainer  uint32 `json:"on_tertiary_container"`
	Surface              uint32 `json:"surface"`
	Container            uint32 `json:"container"`
	High                 uint32 `json:"high"`
	OnSurface            uint32 `json:"on_surface"`
	OnSurfaceVariant     uint32 `json:"on_surface_variant"`
	Outline              uint32 `json:"outline"`
	OutlineVariant       uint32 `json:"outline_variant"`
	Error                uint32 `json:"error"`
}

// Roles is the full resolve_center role set before the neutral override.
type Roles struct {
	Primary                uint32 `json:"primary"`
	PrimaryContainer       uint32 `json:"primary_container"`
	SecondaryContainer     uint32 `json:"secondary_container"`
	TertiaryContainer      uint32 `json:"tertiary_container"`
	Surface                uint32 `json:"surface"`
	OnSurface              uint32 `json:"on_surface"`
	OnSurfaceVariant       uint32 `json:"on_surface_variant"`
	Outline                uint32 `json:"outline"`
	OutlineVariant         uint32 `json:"outline_variant"`
	SurfaceContainer       uint32 `json:"surface_container"`
	SurfaceContainerHigh   uint32 `json:"surface_container_high"`
	SurfaceContainerLow    uint32 `json:"surface_container_low"`
	SurfaceContainerLowest uint32 `json:"surface_container_lowest"`
}

// SchemeOf mirrors dotisle_domain::dynamic_color::scheme(seed, dark).
func SchemeOf(seed uint32, dark bool) (Scheme, error) {
	var s Scheme
	err := Call("scheme", map[string]any{"seed": seed, "dark": dark}, &s)
	return s, err
}

// RolesOf mirrors dynamic_color::roles(seed, dark, content, high_contrast).
func RolesOf(seed uint32, dark, content, highContrast bool) (Roles, error) {
	var r Roles
	err := Call("roles", map[string]any{
		"seed":          seed,
		"dark":          dark,
		"content":       content,
		"high_contrast": highContrast,
	}, &r)
	return r, err
}

// ResolveCenter mirrors dynamic_color::resolve_center — the control center palette source.
func ResolveCenter(requested string, content, system any, custom uint32, dark, high bool) (map[string]any, error) {
	var r map[string]any
	err := Call("resolve_center", map[string]any{
		"requested": requested,
		"content":   content,
		"system":    system,
		"custom":    custom,
		"dark":      dark,
		"high":      high,
	}, &r)
	return r, err
}

// RolesUi maps a resolved role set through themes "roles.ui" into a widget Scheme.
func RolesUi(roles map[string]any) (Scheme, error) {
	var s Scheme
	err := Call("roles.ui", map[string]any{"self": roles}, &s)
	return s, err
}

// Mix blends two role sets (themes "roles.mix") for palette transitions.
func RolesMix(self, other map[string]any, t float64) (map[string]any, error) {
	var r map[string]any
	err := Call("roles.mix", map[string]any{"self": self, "other": other, "t": t}, &r)
	return r, err
}
