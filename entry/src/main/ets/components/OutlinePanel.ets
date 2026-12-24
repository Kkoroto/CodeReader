import {
  DocumentMetaModel,
  DocumentStructureModel,
  FlattenedOutlineRow
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_DOC_META,
  UI_KEY_ACTIVE_DOC_STRUCTURE,
  UI_KEY_OUTLINE_ROWS,
  WorkspaceStore
} from '../state/WorkspaceStore';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

@Component
export struct OutlinePanel {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_ACTIVE_DOC_META) activeDocMeta: DocumentMetaModel | null = null;
  @StorageLink(UI_KEY_ACTIVE_DOC_STRUCTURE) activeDocStructure: DocumentStructureModel | null = null;
  @StorageLink(UI_KEY_OUTLINE_ROWS) @Watch('onOutlineRowsChanged') outlineRows: Array<FlattenedOutlineRow> = [];
  @Prop isTouchCompact: boolean = false;
  @Prop showCloseDrawerBtn: boolean = false;

  private outlineScroller: Scroller = new Scroller();
  private lastScrolledActiveKey: string = '';

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  onOutlineRowsChanged(): void {
    for (let i = 0; i < this.outlineRows.length; i++) {
      if (this.outlineRows[i].isActive) {
        if (this.outlineRows[i].key !== this.lastScrolledActiveKey) {
          this.lastScrolledActiveKey = this.outlineRows[i].key;
          this.outlineScroller.scrollToIndex(i, true, ScrollAlign.AUTO);
        }
        return;
      }
    }
    this.lastScrolledActiveKey = '';
  }

  private getKindBadgeText(kind: string): string {
    const upper: string = kind.toUpperCase();
    if (upper === 'CLASS') {
      return '[C]';
    }
    if (upper === 'INTERFACE') {
      return '[I]';
    }
    if (upper === 'STRUCT') {
      return '[S]';
    }
    if (upper === 'ENUM') {
      return '[E]';
    }
    if (upper === 'METHOD') {
      return '[M]';
    }
    if (upper === 'FUNCTION') {
      return '[F]';
    }
    if (upper === 'PROPERTY' || upper === 'FIELD') {
      return '[P]';
    }
    if (upper === 'EVENT') {
      return '[⚡]';
    }
    if (upper === 'JSON_OBJECT' || upper === 'OBJECT') {
      return '[{}]';
    }
    if (upper === 'JSON_ARRAY' || upper === 'ARRAY') {
      return '[]';
    }
    if (upper === 'JSON_KEY' || upper === 'KEY' || upper === 'PAIR') {
      return '[K]';
    }
    if (upper === 'NAMESPACE' || upper === 'MODULE' || upper === 'PACKAGE') {
      return '[N]';
    }
    return '[•]';
  }

  private getKindBadgeColor(kind: string, palette: ThemePalette): string {
    const upper: string = kind.toUpperCase();
    if (
      upper === 'CLASS' ||
      upper === 'STRUCT' ||
      upper === 'INTERFACE' ||
      upper === 'ENUM' ||
      upper === 'JSON_OBJECT' ||
      upper === 'OBJECT'
    ) {
      return palette.accentPrimary;
    }
    if (upper === 'METHOD' || upper === 'FUNCTION' || upper === 'JSON_ARRAY' || upper === 'ARRAY') {
      return palette.badgeSandboxText;
    }
    if (upper === 'EVENT' || upper === 'PROPERTY' || upper === 'FIELD' || upper === 'JSON_KEY') {
      return palette.badgeInPlaceText;
    }
    return palette.textSecondary;
  }

  @Builder
  private buildEmptyState(message: string) {
    Column() {
      Text(message)
        .fontSize(12)
        .fontColor(this.getPalette().textSecondary)
        .textAlign(TextAlign.Center)
        .lineHeight(18)
    }
    .width('100%')
    .layoutWeight(1)
    .padding(20)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
  }

  @Builder
  private buildOutlineRow(row: FlattenedOutlineRow) {
    Row({ space: 5 }) {
      if (row.depth > 0) {
        Blank().width(row.depth * 12)
      }

      if (row.hasChildren) {
        Button() {
          SymbolGlyph(
            row.expanded ? $r('sys.symbol.chevron_down') : $r('sys.symbol.chevron_right')
          )
            .fontSize(11)
            .fontColor([this.getPalette().textMuted])
        }
        .type(ButtonType.Normal)
        .width(18)
        .height(22)
        .backgroundColor(Color.Transparent)
        .borderRadius(4)
        .onClick(() => {
          this.getStore().toggleOutlineNodeExpanded(row.node.id);
        })
      } else {
        Blank().width(18)
      }

      Row({ space: 5 }) {
        Text(this.getKindBadgeText(row.node.kind))
          .fontSize(10)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getKindBadgeColor(row.node.kind, this.getPalette()))
          .width(24)

        Text(row.node.name.length > 0 ? row.node.name : '(anonymous)')
          .fontSize(this.isTouchCompact ? 13 : 12)
          .fontColor(row.isActive ? this.getPalette().textPrimary : this.getPalette().textSecondary)
          .fontWeight(row.isActive ? FontWeight.Bold : FontWeight.Normal)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })

        if (row.node.detail.length > 0) {
          Text(row.node.detail)
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
        } else {
          Blank()
        }

        Text(`:L${row.node.startLine}`)
          .fontSize(10)
          .fontColor(row.isActive ? this.getPalette().accentPrimary : this.getPalette().textMuted)
      }
      .layoutWeight(1)
      .height('100%')
      .alignItems(VerticalAlign.Center)
      .onClick(() => {
        this.getStore().jumpToOutlineNode(row.node);
      })
    }
    .width('100%')
    .height(this.isTouchCompact ? 38 : 28)
    .padding({ left: 6, right: 8 })
    .backgroundColor(row.isActive ? this.getPalette().highlightActiveLine : Color.Transparent)
    .border({
      width: { left: row.isActive ? 2 : 0 },
      color: this.getPalette().accentPrimary
    })
  }

  @Builder
  private buildBody() {
    if (this.activeDocMeta === null) {
      this.buildEmptyState('未打开代码文件');
    } else if (this.activeDocMeta.tier === 'TIER2_LARGE_LITE') {
      this.buildEmptyState('大文件精简阅读模式已跳过语法树大纲');
    } else if (
      !this.activeDocMeta.ok ||
      this.activeDocMeta.tier === 'BINARY_REJECTED' ||
      this.activeDocMeta.tier === 'TIER3_OVERSIZE' ||
      this.activeDocMeta.tier === 'NOT_FOUND'
    ) {
      this.buildEmptyState('当前文件不支持结构大纲');
    } else if (this.activeDocMeta.fileSizeBytes === 0) {
      this.buildEmptyState('当前文件为空，无代码结构');
    } else if (this.activeDocStructure === null) {
      this.buildEmptyState('正在解析语法树大纲...');
    } else if (this.activeDocStructure.skippedLiteMode) {
      this.buildEmptyState('大文件精简阅读模式已跳过语法树大纲');
    } else if (this.activeDocStructure.outline.length === 0) {
      this.buildEmptyState('当前文件未识别到结构化大纲节点');
    } else {
      Column() {
        if (this.activeDocStructure.hasSyntaxError) {
          Row() {
            Text('部分语法容错解析（含未闭合或错误片段）')
              .fontSize(10)
              .fontColor(this.getPalette().bannerWarnText)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
          }
          .width('100%')
          .padding({ left: 10, right: 10, top: 4, bottom: 4 })
          .backgroundColor(this.getPalette().bannerWarnBg)
          .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
        }

        List({ scroller: this.outlineScroller }) {
          ForEach(this.outlineRows, (row: FlattenedOutlineRow) => {
            ListItem() {
              this.buildOutlineRow(row);
            }
          }, (row: FlattenedOutlineRow) => `${row.key}:${row.expanded}:${row.isActive}`)
        }
        .width('100%')
        .layoutWeight(1)
        .scrollBar(BarState.Auto)
      }
      .width('100%')
      .layoutWeight(1)
    }
  }

  private canControlCodeFolds(): boolean {
    return this.activeDocMeta !== null &&
      this.activeDocMeta.ok &&
      this.activeDocMeta.tier === 'TIER1_FULL' &&
      this.activeDocStructure !== null &&
      this.activeDocStructure.foldRanges.length > 0;
  }

  build() {
    Column() {
      // Header (36vp)
      Row({ space: 4 }) {
        Text('文件大纲')
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .layoutWeight(1)

        Button('展开代码')
          .type(ButtonType.Normal)
          .height(24)
          .fontSize(10)
          .padding({ left: 6, right: 6 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(
            this.canControlCodeFolds()
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          )
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          .enabled(this.canControlCodeFolds())
          .onClick(() => {
            this.getStore().expandAllActiveFolds();
          })

        Button('折叠代码')
          .type(ButtonType.Normal)
          .height(24)
          .fontSize(10)
          .padding({ left: 6, right: 6 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(
            this.canControlCodeFolds()
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          )
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          .enabled(this.canControlCodeFolds())
          .onClick(() => {
            this.getStore().collapseAllActiveFolds();
          })

        if (this.showCloseDrawerBtn) {
          Button() {
            SymbolGlyph($r('sys.symbol.xmark'))
              .fontSize(14)
              .fontColor([this.getPalette().textSecondary])
          }
          .type(ButtonType.Normal)
          .width(28)
          .height(28)
          .backgroundColor(Color.Transparent)
          .borderRadius(4)
          .onClick(() => {
            this.getStore().setDrawerOpen(false);
          })
        }
      }
      .width('100%')
      .height(36)
      .padding({ left: 10, right: 6 })
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      this.buildBody();
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgSidebar)
  }
}
