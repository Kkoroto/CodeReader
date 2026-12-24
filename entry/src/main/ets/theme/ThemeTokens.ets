import ConfigurationConstant from '@ohos.app.ability.ConfigurationConstant';

export const THEME_COLOR_MODE_KEY: string = 'appColorMode';

export interface ThemePalette {
  isDark: boolean;
  bgCanvas: string;
  bgGutter: string;
  bgSidebar: string;
  bgRailAndTabbar: string;
  bgOverlayMenu: string;
  bgCard: string;
  bgInput: string;
  borderSubtle: string;
  accentPrimary: string;
  accentPrimarySubtle: string;
  highlightActiveLine: string;
  highlightSameToken: string;
  highlightSearchAll: string;
  highlightSearchCurrent: string;
  highlightSelection: string;
  textPrimary: string;
  textSecondary: string;
  textMuted: string;
  codeText: string;
  gutterText: string;
  badgeInPlaceBg: string;
  badgeInPlaceText: string;
  badgeSandboxBg: string;
  badgeSandboxText: string;
  bannerWarnBg: string;
  bannerWarnText: string;
  bannerWarnBorder: string;
  bannerInfoBg: string;
  bannerInfoText: string;
  bannerInfoBorder: string;
  bannerDangerBg: string;
  bannerDangerText: string;
  bannerDangerBorder: string;
  dangerAction: string;
}

export const DARK_MODERN_PALETTE: ThemePalette = {
  isDark: true,
  bgCanvas: '#181A1F',
  bgGutter: '#181A1F',
  bgSidebar: '#1F2229',
  bgRailAndTabbar: '#14161A',
  bgOverlayMenu: '#252932',
  bgCard: '#20242C',
  bgInput: '#14161A',
  borderSubtle: '#2C313C',
  accentPrimary: '#3B82F6',
  accentPrimarySubtle: '#1E3A5F',
  highlightActiveLine: '#222733',
  highlightSameToken: '#3338BDF8',
  highlightSearchAll: '#4DEAB308',
  highlightSearchCurrent: '#80F97316',
  highlightSelection: '#592563EB',
  textPrimary: '#E2E8F0',
  textSecondary: '#94A3B8',
  textMuted: '#64748B',
  codeText: '#D8DEE9',
  gutterText: '#6B7688',
  badgeInPlaceBg: '#1E3A5F',
  badgeInPlaceText: '#60A5FA',
  badgeSandboxBg: '#422B12',
  badgeSandboxText: '#FBBF24',
  bannerWarnBg: '#33240E',
  bannerWarnText: '#FCD34D',
  bannerWarnBorder: '#854D0E',
  bannerInfoBg: '#17253B',
  bannerInfoText: '#93C5FD',
  bannerInfoBorder: '#1E40AF',
  bannerDangerBg: '#3B181C',
  bannerDangerText: '#FCA5A5',
  bannerDangerBorder: '#991B1B',
  dangerAction: '#DC2626'
};

export const LIGHT_MODERN_PALETTE: ThemePalette = {
  isDark: false,
  bgCanvas: '#FFFFFF',
  bgGutter: '#F8F9FB',
  bgSidebar: '#F3F4F7',
  bgRailAndTabbar: '#E9ECF1',
  bgOverlayMenu: '#FFFFFF',
  bgCard: '#FFFFFF',
  bgInput: '#FFFFFF',
  borderSubtle: '#DCDFE6',
  accentPrimary: '#2563EB',
  accentPrimarySubtle: '#DBEAFE',
  highlightActiveLine: '#F0F4FA',
  highlightSameToken: '#2E0284C7',
  highlightSearchAll: '#59FACC15',
  highlightSearchCurrent: '#73FB923C',
  highlightSelection: '#403B82F6',
  textPrimary: '#0F172A',
  textSecondary: '#475569',
  textMuted: '#94A3B8',
  codeText: '#1E293B',
  gutterText: '#94A3B8',
  badgeInPlaceBg: '#DBEAFE',
  badgeInPlaceText: '#1D4ED8',
  badgeSandboxBg: '#FEF3C7',
  badgeSandboxText: '#B45309',
  bannerWarnBg: '#FEF3C7',
  bannerWarnText: '#92400E',
  bannerWarnBorder: '#F59E0B',
  bannerInfoBg: '#EFF6FF',
  bannerInfoText: '#1E40AF',
  bannerInfoBorder: '#93C5FD',
  bannerDangerBg: '#FEE2E2',
  bannerDangerText: '#991B1B',
  bannerDangerBorder: '#F87171',
  dangerAction: '#DC2626'
};

export function getThemePalette(colorMode: number): ThemePalette {
  if (colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_LIGHT) {
    return LIGHT_MODERN_PALETTE;
  }
  return DARK_MODERN_PALETTE;
}

export function getSymbolKindBadgeColor(kind: string, palette: ThemePalette): string {
  const upper: string = kind.toUpperCase();
  if (
    upper === 'CLASS' ||
    upper === 'STRUCT' ||
    upper === 'INTERFACE' ||
    upper === 'ENUM'
  ) {
    return palette.accentPrimary;
  }
  if (upper === 'METHOD' || upper === 'FUNCTION') {
    return palette.badgeSandboxText;
  }
  if (
    upper === 'EVENT' ||
    upper === 'SIGNAL' ||
    upper === 'PROPERTY' ||
    upper === 'FIELD' ||
    upper === 'VARIABLE' ||
    upper === 'CONST' ||
    upper === 'CONSTANT'
  ) {
    return palette.badgeInPlaceText;
  }
  return palette.textSecondary;
}
