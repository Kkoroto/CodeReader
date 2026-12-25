import {
  ProjectDescriptor,
  ProjectIndexStatusModel,
  SymbolSearchItemModel,
  SymbolSearchState,
  getSymbolKindBadgeText
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_INDEX_STATUS,
  UI_KEY_SAFE_BOTTOM_VP,
  UI_KEY_SYMBOL_SEARCH,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  createTopBannerTransition,
  createTreeRowExpandTransition
} from '../theme/MotionTokens';
import {
  THEME_COLOR_MODE_KEY,
  ThemePalette,
  getSymbolKindBadgeColor,
  getThemePalette
} from '../theme/ThemeTokens';

@Component
export struct SymbolSearchPanel {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_INDEX_STATUS) indexStatus: ProjectIndexStatusModel = {
    ok: true,
    projectId: '',
    state: 'IDLE',
    percent: 0,
    indexedFiles: 0,
    totalFiles: 0,
    totalSymbols: 0,
    activeTaskId: ''
  };
  @StorageLink(UI_KEY_SYMBOL_SEARCH) symbolSearch: SymbolSearchState = {
    query: '',
    caseSensitive: true,
    loading: false,
    hasSearched: false,
    totalMatches: 0,
    items: []
  };
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @Prop isTouchCompact: boolean = false;
  @Prop showCloseDrawerBtn: boolean = false;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private shouldShowIndexingBanner(): boolean {
    if (this.indexStatus.state === 'INDEXING') {
      return true;
    }
    return this.activeProject !== null &&
      this.indexStatus.percent < 100 &&
      this.indexStatus.state !== 'READY';
  }

  private formatMatchCountText(): string {
    if (this.symbolSearch.loading) {
      return '正在检索符号索引...';
    }
    if (this.symbolSearch.totalMatches === 0) {
      return '0 个结果';
    }
    return `匹配符号：${this.symbolSearch.totalMatches} 个`;
  }

  @Builder
  private buildSymbolRow(item: SymbolSearchItemModel) {
    Column({ space: 2 }) {
      Row({ space: 5 }) {
        Text(getSymbolKindBadgeText(item.kind))
          .fontSize(10)
          .fontWeight(FontWeight.Bold)
          .fontColor(getSymbolKindBadgeColor(item.kind, this.getPalette()))
          .constraintSize({ minWidth: 22 })

        Text(item.name)
          .fontSize(this.isTouchCompact ? 13 : 12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })

        if (item.containerName.length > 0) {
          Text(`  (${item.containerName})`)
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .layoutWeight(1)
        } else {
          Blank()
        }
      }
      .width('100%')

      Text(`${item.relPath} : 第 ${item.line} 行`)
        .fontSize(10)
        .fontColor(this.getPalette().textSecondary)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .width('100%')
        .padding({ left: 27 })
    }
    .width('100%')
    .height(this.isTouchCompact ? 54 : 46)
    .padding({ left: 8, right: 8, top: 5, bottom: 5 })
    .justifyContent(FlexAlign.Center)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
    .onClick(() => {
      this.getStore().jumpToSymbolSearchItem(item);
    })
  }

  build() {
    Column() {
      // Header (36vp)
      Row({ space: 4 }) {
        Text('当前项目符号搜索')
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .layoutWeight(1)

        Button('↻ 重建')
          .type(ButtonType.Normal)
          .height(24)
          .fontSize(10)
          .padding({ left: 6, right: 6 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(
            this.activeProject !== null
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          )
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
          .enabled(this.activeProject !== null)
          .onClick(() => {
            this.getStore().rebuildActiveProjectIndex();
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

      // Scope indicator pinned to currently open project only
      if (this.activeProject !== null) {
        Row() {
          Text(`范围: 当前项目「${this.activeProject.displayName}」`)
            .fontSize(10)
            .fontColor(this.getPalette().textSecondary)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 4, bottom: 4 })
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
      }

      // Mandatory Indexing Progress Banner (AT-SEARCH-05 item 1)
      if (this.shouldShowIndexingBanner()) {
        Row({ space: 6 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(13)
            .fontColor([this.getPalette().bannerWarnText])
          Text(
            `后台索引构建中（${this.indexStatus.percent}%），当前结果可能尚不完整`
          )
            .fontSize(11)
            .fontColor(this.getPalette().bannerWarnText)
            .layoutWeight(1)
            .lineHeight(15)
        }
        .width('100%')
        .padding({ left: 8, right: 8, top: 6, bottom: 6 })
        .backgroundColor(this.getPalette().bannerWarnBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
        .transition(createTopBannerTransition())
      }

      // Independent Search Entrance #3: Pure SQLite symbol query + Aa (ON by default)
      Row({ space: 5 }) {
        TextInput({
          text: this.symbolSearch.query,
          placeholder: '搜索类/接口/方法/函数/属性/信号...'
        })
          .layoutWeight(1)
          .height(32)
          .fontSize(11)
          .placeholderFont({ size: 11 })
          .backgroundColor(this.getPalette().bgInput)
          .fontColor(this.getPalette().textPrimary)
          .placeholderColor(this.getPalette().textMuted)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
          .padding({ left: 8, right: 8, top: 0, bottom: 0 })
          .onChange((val: string) => {
            this.getStore().updateSymbolSearchQuery(val);
          })
          .onSubmit((_enterKey: EnterKeyType) => {
            this.getStore().runSymbolSearch();
          })

        Button('Aa')
          .type(ButtonType.Normal)
          .height(30)
          .padding({ left: 7, right: 7 })
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .backgroundColor(
            this.symbolSearch.caseSensitive
              ? this.getPalette().accentPrimarySubtle
              : Color.Transparent
          )
          .fontColor(
            this.symbolSearch.caseSensitive
              ? this.getPalette().accentText
              : this.getPalette().textSecondary
          )
          .border({
            width: 1,
            color: this.symbolSearch.caseSensitive
              ? this.getPalette().accentPrimary
              : this.getPalette().borderSubtle,
            radius: 5
          })
          .animation(LOCAL_COLOR_ANIM)
          .onClick(() => {
            this.getStore().toggleSymbolSearchCaseSensitive();
          })

        Button('搜索')
          .type(ButtonType.Normal)
          .height(30)
          .fontSize(11)
          .padding({ left: 8, right: 8 })
          .backgroundColor(this.getPalette().accentPrimary)
          .fontColor('#FFFFFF')
          .borderRadius(5)
          .enabled(this.symbolSearch.query.trim().length > 0)
          .onClick(() => {
            this.getStore().runSymbolSearch();
          })
      }
      .width('100%')
      .padding({ left: 8, right: 8, top: 8, bottom: 8 })
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      // Match count bar
      if (this.symbolSearch.hasSearched || this.symbolSearch.loading) {
        Row() {
          Text(this.formatMatchCountText())
            .fontSize(11)
            .fontColor(
              this.symbolSearch.totalMatches === 0
                ? this.getPalette().textMuted
                : this.getPalette().textSecondary
            )
            .width('100%')
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 6, bottom: 6 })
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
        .transition(createTopBannerTransition())
      }

      // Results List or Empty Guidance
      if (
        !this.symbolSearch.loading &&
        !this.symbolSearch.hasSearched
      ) {
        Column({ space: 6 }) {
          Text('当前项目 SQLite 真实符号检索')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textSecondary)
          Text('仅检索当前打开项目内语法树解析的真实符号（不包含其他历史项目），绝不混入注释或普通文本。')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
            .lineHeight(17)
          if (this.indexStatus.state === 'READY') {
            Text(`当前已索引 ${this.indexStatus.totalSymbols} 个符号`)
              .fontSize(10)
              .fontColor(this.getPalette().accentText)
              .padding({ top: 4 })
          }
        }
        .width('100%')
        .layoutWeight(1)
        .padding(20)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (
        !this.symbolSearch.loading &&
        this.symbolSearch.items.length === 0
      ) {
        Column() {
          Text('未在符号索引中找到匹配项')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        List() {
          ForEach(
            this.symbolSearch.items,
            (item: SymbolSearchItemModel, idx: number) => {
              ListItem() {
                this.buildSymbolRow(item);
              }
              .transition(createTreeRowExpandTransition())
            },
            (item: SymbolSearchItemModel, idx: number) =>
              `sym:${idx}:${item.relPath}:${item.line}:${item.startCol}:${item.name}`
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
  }
}
