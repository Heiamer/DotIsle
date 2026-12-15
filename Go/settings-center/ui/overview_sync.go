package ui

import "dotisle/settings/prefs"

// legacyOverviewCardKey maps the DotIsle 1.0 overview card vocabulary onto the
// legacy 5.x center-overview.json keys.
func legacyOverviewCardKey(key string) string {
	switch key {
	case "usage":
		return "widget:screenTime"
	case "calendar":
		return "widget:calendar"
	}
	return key
}

// layoutOverviewCardKey maps legacy 5.x center-overview.json keys onto the
// DotIsle 1.0 center-layout.json vocabulary.
func layoutOverviewCardKey(key string) string {
	switch key {
	case "widget:screenTime":
		return "usage"
	case "widget:calendar":
		return "calendar"
	}
	return key
}

// syncLegacyOverviewCardsFromLayout mirrors the active Shell 6.0 card list
// into center-overview.json so both persisted models stay consistent.
func (a *App) syncLegacyOverviewCardsFromLayout() {
	a.loadOverview()
	cards := make([]string, 0, len(a.layout.OverviewCards))
	for _, key := range a.layout.OverviewCards {
		cards = append(cards, legacyOverviewCardKey(key))
	}
	a.overview.config.Cards = cards
	a.saveOverview()
}

// addOverviewCard adds a card to the active overview model and mirrors the
// write to the legacy center-overview.json. In the 6.0 shell the active model is
// a.layout.OverviewCards (center-layout.json), which is what visibleCards60 and
// the layout editor read.
func (a *App) addOverviewCard(key, addedMessage, existingMessage string) {
	a.loadOverview()
	a.loadCenterLayout()
	if a.Shell60 {
		cards := a.visibleCards60()
		if containsString(cards, key) {
			a.pushToast(existingMessage)
			return
		}
		a.layout.OverviewCards = append(cards, key)
		a.saveCenterLayout60()
		a.syncLegacyOverviewCardsFromLayout()
		a.pushToast(addedMessage)
		return
	}
	legacyKey := legacyOverviewCardKey(key)
	if containsString(a.overview.config.Cards, legacyKey) {
		a.pushToast(existingMessage)
		return
	}
	a.overview.config.Cards = append(a.overview.config.Cards, legacyKey)
	a.saveOverview()
	a.pushToast(addedMessage)
}

// commitLayout60 applies the layout editor draft to a.layout and persists both
// models. Plugin keys hidden from the current options (disabled or removed
// plugins) are retained from the saved layout, matching the editor's promise
// that a removed plugin's card slot stays inert until the plugin returns.
func (a *App) commitLayout60() {
	options := a.overviewOptions60()
	saved := make([]string, 0, len(a.layoutDraft60))
	for _, key := range options {
		if containsString(a.layoutDraft60, key) {
			saved = append(saved, key)
		}
	}
	for _, key := range a.layout.OverviewCards {
		if prefs.ValidPluginKey(key) && !containsString(options, key) {
			saved = append(saved, key)
		}
	}
	a.layout.OverviewCards = saved
	a.saveCenterLayout60()
	a.syncLegacyOverviewCardsFromLayout()
}
