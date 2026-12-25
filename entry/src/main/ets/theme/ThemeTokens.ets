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
  accentText: string;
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
  // Git & Unified Diff semantic tokens
  diffAddBg: string;
  diffAddInlineBg: string;
  diffAddText: string;
  diffAddGutterBg: string;
  diffDelBg: string;
  diffDelInlineBg: string;
  diffDelText: string;
  diffDelGutterBg: string;
  diffHunkBg: string;
  diffHunkText: string;
  gitStatusAdded: string;
  gitStatusModified: string;
  gitStatusDeleted: string;
  gitStatusUntracked: string;
  gitStatusRenamed: string;
}

/**
 * Obsidian-Violet Dark Theme (matched to CodeReader app icon):
 * - 95.5% black rail/tabbar/inputs (#0B0A0F) -> 93.5% black main canvas (#100F14)
 *   -> 92% black sidebar (#14131A) -> 90% black cards (#191721) -> 88% elevated overlays (#201D2B)
 * - Deep royal violet accent (#7243E6) for primary buttons & highlights;
 *   luminous lavender (#B89BFF) for dark-surface text/icons.
 */
export const DARK_MODERN_PALETTE: ThemePalette = {
  isDark: true,
  bgCanvas: '#100F14',
  bgGutter: '#100F14',
  bgSidebar: '#14131A',
  bgRailAndTabbar: '#0B0A0F',
  bgOverlayMenu: '#201D2B',
  bgCard: '#191721',
  bgInput: '#0C0B11',
  borderSubtle: '#2B273A',
  accentPrimary: '#7243E6',
  accentText: '#B89BFF',
  accentPrimarySubtle: '#231A3D',
  highlightActiveLine: '#1B1826',
  highlightSameToken: '#44A78BFA',
  highlightSearchAll: '#4DEAB308',
  highlightSearchCurrent: '#80F97316',
  highlightSelection: '#667243E6',
  textPrimary: '#ECEAF5',
  textSecondary: '#A5A0BA',
  textMuted: '#6D6785',
  codeText: '#E4E1F0',
  gutterText: '#655F7B',
  badgeInPlaceBg: '#231A3D',
  badgeInPlaceText: '#C4B5FD',
  badgeSandboxBg: '#302311',
  badgeSandboxText: '#F5BC56',
  bannerWarnBg: '#2A1E0C',
  bannerWarnText: '#FCD34D',
  bannerWarnBorder: '#854D0E',
  bannerInfoBg: '#19142B',
  bannerInfoText: '#C4B5FD',
  bannerInfoBorder: '#4C3390',
  bannerDangerBg: '#2D1318',
  bannerDangerText: '#FDA4AF',
  bannerDangerBorder: '#991B1B',
  dangerAction: '#DC2626',
  diffAddBg: '#10261C',
  diffAddInlineBg: '#1D4B34',
  diffAddText: '#6EE7B7',
  diffAddGutterBg: '#0C1F16',
  diffDelBg: '#2B1319',
  diffDelInlineBg: '#57222E',
  diffDelText: '#FCA5A5',
  diffDelGutterBg: '#220F14',
  diffHunkBg: '#1B1630',
  diffHunkText: '#B89BFF',
  gitStatusAdded: '#34D399',
  gitStatusModified: '#B89BFF',
  gitStatusDeleted: '#F87171',
  gitStatusUntracked: '#F5BC56',
  gitStatusRenamed: '#60A5FA'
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
  accentText: '#2563EB',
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
  dangerAction: '#DC2626',
  diffAddBg: '#ECFDF3',
  diffAddInlineBg: '#BBF7D0',
  diffAddText: '#15803D',
  diffAddGutterBg: '#DCFCE7',
  diffDelBg: '#FEF2F2',
  diffDelInlineBg: '#FECACA',
  diffDelText: '#B91C1C',
  diffDelGutterBg: '#FEE2E2',
  diffHunkBg: '#EFF6FF',
  diffHunkText: '#1D4ED8',
  gitStatusAdded: '#16A34A',
  gitStatusModified: '#2563EB',
  gitStatusDeleted: '#DC2626',
  gitStatusUntracked: '#B45309',
  gitStatusRenamed: '#0284C7'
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
    return palette.accentText;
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
