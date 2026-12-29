package ui

import "dotisle/settings/i18n"

func settingsHubName(tab uint8) string {
	switch tab {
	case 9:
		return tr(i18n.KeyUiPages72eefc49)
	case 135:
		return tr(i18n.KeyUiCoui20A0e8d425)
	case 0:
		return tr(i18n.KeyUiPages9930a859)
	case 1:
		return tr(i18n.KeyUiPages22506923)
	case 2:
		return tr(i18n.KeyUiPagesA59e1406)
	case 3:
		return tr(i18n.KeyUiPages0902e6b9)
	case 4:
		return tr(i18n.KeyUiPagesA4d67a15)
	case 5:
		return tr(i18n.KeyUiPages0da10a73)
	case 6:
		return tr(i18n.KeyUiPagesC47664e1)
	case 7:
		return tr(i18n.KeyUiPages61074587)
	case 8:
		return tr(i18n.KeyUiPages1c07ebab)
	case 128:
		return tr(i18n.KeyUiPages71e7452a)
	case 129:
		return tr(i18n.KeyUiIslandGroups60Ca266d9c)
	case 130:
		return tr(i18n.KeyUiPagesFf74235c)
	case 131:
		return tr(i18n.KeyUiPages0266d5d6)
	case 132:
		return tr(i18n.KeyUiPages09b2a4a3)
	case 133:
		return tr(i18n.KeyUiPages8ca0d22c)
	case 134:
		return tr(i18n.KeyUiLayoutEditor8cc18397)
	}
	return tr(i18n.KeyCommonActionSettings)
}
