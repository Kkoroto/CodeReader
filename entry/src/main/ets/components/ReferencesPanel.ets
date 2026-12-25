import {
  ReferencesPanelState,
  SemanticLocationModel,
  getSymbolKindBadgeText
} from '../model/WorkspaceModels';
import {
  UI_KEY_REFERENCES_PANEL,
  UI_KEY_SAFE_BOTTOM_VP,
  WorkspaceStore
} from '../state/WorkspaceStore';
import { LOCAL_COLOR_ANIM } from '../theme/MotionTokens';
import {
  THEME_COLOR_MODE_KEY,
  ThemePalette,
  getSymbolKindBadgeColor,
  getThemePalette
} from '../theme/ThemeTokens';

interface HighlightParts {
  prefix: string;
  match: string;
  suffix: string;
}

@Component
export struct ReferencesPanel {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @StorageLink(UI_KEY_REFERENCES_PANEL) referencesPanel: ReferencesPanelState = {
    visible: false,
    symbolName: '',
    activeIndex: -1,
    locations: []
  };
  @Prop isCompact: boolean = false;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private splitHighlightedLabel(label: string, symbolName: string): HighlightParts {
    if (symbolName.length === 0 || label.length === 0) {
      return { prefix: label, match: '', suffix: '' };
    }
    const idx: number = label.indexOf(symbolName);
    if (idx < 0) {
      return { prefix: label, match: '', suffix: '' };
    }
    return {
      prefix: label.substring(0, idx),
      match: label.substring(idx, idx + symbolName.length),
      suffix: label.substring(idx + symbolName.length)
    };
  }

  @Builder
  private buildHighlightedSnippet(parts: HighlightParts) {
    Text() {
      Span(parts.prefix)
        .fontColor(this.getPalette().textPrimary)
      Span(parts.match)
        .fontColor(this.getPalette().badgeSandboxText)
        .fontWeight(FontWeight.Bold)
      Span(parts.suffix)
        .fontColor(this.getPalette().textPrimary)
    }
    .fontSize(this.isCompact ? 12 : 11)
    .fontFamily('monospace')
    .maxLines(1)
    .textOverflow({ overflow: TextOverflow.Ellipsis })
    .width('100%')
  }

  @Builder
  private buildReferenceRow(loc: SemanticLocationModel, idx: number) {
    Row({ space: 6 }) {
      // Left 3vp accent bar on activeIndex
      Column()
        .width(3)
        .height('100%')
        .backgroundColor(
          idx === this.referencesPanel.activeIndex
            ? this.getPalette().accentPrimary
            : Color.Transparent
        )

      Column({ space: 2 }) {
        Row({ space: 5 }) {
          if (loc.kind.length > 0) {
            Text(getSymbolKindBadgeText(loc.kind))
              .fontSize(10)
              .fontWeight(FontWeight.Bold)
              .fontColor(getSymbolKindBadgeColor(loc.kind, this.getPalette()))
          }

          Text(`${loc.relPath}:${loc.line}`)
            .fontSize(this.isCompact ? 11 : 10)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              idx === this.referencesPanel.activeIndex
                ? this.getPalette().accentText
                : this.getPalette().textSecondary
            )
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
        }
        .width('100%')

        this.buildHighlightedSnippet(
          this.splitHighlightedLabel(loc.displayLabel, this.referencesPanel.symbolName)
        );
      }
      .layoutWeight(1)
      .padding({ top: 5, bottom: 5, right: 8 })
    }
    .width('100%')
    .height(this.isCompact ? 48 : 42)
    .backgroundColor(
      idx === this.referencesPanel.activeIndex
        ? this.getPalette().highlightActiveLine
        : this.getPalette().bgSidebar
    )
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
    .animation(LOCAL_COLOR_ANIM)
    .onClick(() => {
      this.getStore().selectReferenceLocation(idx);
    })
  }

  build() {
    Column() {
      // Header (34vp)
      Row({ space: 6 }) {
        Text(
          `精确语义引用：${this.referencesPanel.symbolName} — 共 ${this.referencesPanel.locations.length} 处引用`
        )
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)

        Button() {
          SymbolGlyph($r('sys.symbol.xmark'))
            .fontSize(13)
            .fontColor([this.getPalette().textSecondary])
        }
          .type(ButtonType.Normal)
          .width(26)
          .height(26)
          .padding(0)
          .backgroundColor(Color.Transparent)
          .borderRadius(4)
          .onClick(() => {
            this.getStore().closeReferencesPanel();
          })
      }
      .width('100%')
      .height(34)
      .padding({ left: 10, right: 6 })
      .backgroundColor(this.getPalette().bgRailAndTabbar)
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      if (this.referencesPanel.locations.length === 0) {
        Column() {
          Text('未在当前项目源码中找到该符号的静态确证引用')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(16)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        List() {
          ForEach(
            this.referencesPanel.locations,
            (loc: SemanticLocationModel, idx: number) => {
              ListItem() {
                this.buildReferenceRow(loc, idx);
              }
            },
            (loc: SemanticLocationModel, idx: number) =>
              `ref:${idx}:${loc.relPath}:${loc.line}:${loc.startCol}:${this.referencesPanel.activeIndex === idx}`
          )
        }
        .width('100%')
        .layoutWeight(1)
        .scrollBar(BarState.Auto)
        .contentEndOffset(this.safeBottomVp)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgSidebar)
    .border({
      width: { top: 1 },
      color: this.getPalette().borderSubtle,
      radius: this.isCompact ? { topLeft: 12, topRight: 12 } : 0
    })
  }
}
