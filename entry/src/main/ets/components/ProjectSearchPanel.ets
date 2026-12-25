import {
  ProjectDescriptor,
  ProjectSearchFileGroup,
  ProjectSearchMatchItem,
  ProjectSearchState
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_PROJECT_SEARCH,
  UI_KEY_SAFE_BOTTOM_VP,
  WORKSPACE_REVISION_KEY,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  LOCAL_STATE_ANIM,
  createAccordionContentTransition,
  createTopBannerTransition,
  createTreeRowExpandTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

interface ProjectSearchDisplayRow {
  key: string;
  isHeader: boolean;
  relPath: string;
  expanded: boolean;
  matchCount: number;
  matchItem: ProjectSearchMatchItem | null;
}

@Component
struct ProjectSearchGroupHeaderView {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('syncGroupState') storeRevision: number = 0;
  @Prop relPath: string = '';
  @Prop initialExpanded: boolean = true;
  @Prop initialMatchCount: number = 0;
  @Prop isTouchCompact: boolean = false;
  @State expanded: boolean = true;
  @State matchCount: number = 0;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.expanded = this.initialExpanded;
    this.matchCount = this.initialMatchCount;
    this.syncGroupState();
  }

  syncGroupState(): void {
    const store: WorkspaceStore = this.getStore();
    const nextExpanded: boolean = store.isProjectSearchGroupExpanded(this.relPath);
    const nextCount: number = store.getProjectSearchGroupMatchCount(this.relPath);
    if (nextExpanded !== this.expanded) {
      this.expanded = nextExpanded;
    }
    if (nextCount > 0 && nextCount !== this.matchCount) {
      this.matchCount = nextCount;
    }
  }

  build() {
    Row({ space: 5 }) {
      SymbolGlyph($r('sys.symbol.chevron_right'))
        .fontSize(11)
        .fontColor([this.getPalette().textMuted])
        .width(14)
        .rotate({ angle: this.expanded ? 90 : 0 })
        .animation(LOCAL_STATE_ANIM)

      SymbolGlyph($r('sys.symbol.doc_plaintext'))
        .fontSize(13)
        .fontColor([this.getPalette().accentText])
        .width(15)

      Text(this.relPath)
        .fontSize(this.isTouchCompact ? 12 : 11)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().textPrimary)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      Text(`${this.matchCount}`)
        .fontSize(10)
        .fontColor(this.getPalette().textSecondary)
        .padding({ left: 6, right: 6, top: 1, bottom: 1 })
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
    }
    .width('100%')
    .height(this.isTouchCompact ? 34 : 26)
    .padding({ left: 8, right: 8 })
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
    .onClick(() => {
      this.getStore().toggleProjectSearchGroupExpanded(this.relPath);
    })
  }
}

@Component
export struct ProjectSearchPanel {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_PROJECT_SEARCH) projectSearch: ProjectSearchState = {
    query: '',
    caseSensitive: true,
    subDirOverride: '',
    subDirInput: '',
    subDirPickerOpen: false,
    availableSubDirs: [],
    loadingSubDirs: false,
    running: false,
    taskId: '',
    filesDone: 0,
    filesTotal: 0,
    currentFile: '',
    hasSearched: false,
    cancelled: false,
    filesScanned: 0,
    totalMatches: 0,
    matchedFiles: 0,
    truncated: false,
    groups: []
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

  private buildFlattenedRows(search: ProjectSearchState): Array<ProjectSearchDisplayRow> {
    const out: Array<ProjectSearchDisplayRow> = [];
    for (let i = 0; i < search.groups.length; i++) {
      const grp: ProjectSearchFileGroup = search.groups[i];
      out.push({
        key: `hdr:${grp.relPath}`,
        isHeader: true,
        relPath: grp.relPath,
        expanded: grp.expanded,
        matchCount: grp.matches.length,
        matchItem: null
      });
      if (grp.expanded) {
        for (let j = 0; j < grp.matches.length; j++) {
          const item: ProjectSearchMatchItem = grp.matches[j];
          out.push({
            key: `m:${grp.relPath}:${item.line}:${item.startCol}:${j}`,
            isHeader: false,
            relPath: grp.relPath,
            expanded: true,
            matchCount: 0,
            matchItem: item
          });
        }
      }
    }
    return out;
  }

  private getPrefixSnippet(item: ProjectSearchMatchItem): string {
    const len: number = item.linePreview.length;
    const start: number = Math.max(0, Math.min(item.previewMatchStartCol, len));
    return item.linePreview.substring(0, start);
  }

  private getMatchedSnippet(item: ProjectSearchMatchItem): string {
    const len: number = item.linePreview.length;
    const start: number = Math.max(0, Math.min(item.previewMatchStartCol, len));
    const end: number = Math.max(start, Math.min(item.previewMatchEndCol, len));
    return item.linePreview.substring(start, end);
  }

  private getSuffixSnippet(item: ProjectSearchMatchItem): string {
    const len: number = item.linePreview.length;
    const start: number = Math.max(0, Math.min(item.previewMatchStartCol, len));
    const end: number = Math.max(start, Math.min(item.previewMatchEndCol, len));
    return item.linePreview.substring(end);
  }

  private formatSummaryText(search: ProjectSearchState): string {
    if (search.cancelled) {
      return `搜索已取消（已扫描 ${search.filesScanned} 个文件，已找到 ${search.totalMatches} 个结果）`;
    }
    if (search.totalMatches === 0) {
      return `0 个结果（已扫描 ${search.filesScanned} 个文件）`;
    }
    const base: string = `共 ${search.totalMatches} 个结果（分布在 ${search.matchedFiles} 个文件中）`;
    return search.truncated ? `${base} · 已达上限截断` : base;
  }

  @Builder
  private buildMatchRow(item: ProjectSearchMatchItem) {
    Row({ space: 6 }) {
      Text(`${item.line}:`)
        .fontSize(11)
        .fontColor(this.getPalette().textMuted)
        .constraintSize({ minWidth: 32 })
        .textAlign(TextAlign.End)

      Text() {
        Span(this.getPrefixSnippet(item))
          .fontColor(this.getPalette().textSecondary)
        Span(this.getMatchedSnippet(item))
          .fontColor(this.getPalette().badgeSandboxText)
          .fontWeight(FontWeight.Bold)
        Span(this.getSuffixSnippet(item))
          .fontColor(this.getPalette().textSecondary)
      }
      .fontSize(this.isTouchCompact ? 12 : 11)
      .maxLines(1)
      .textOverflow({ overflow: TextOverflow.Ellipsis })
      .layoutWeight(1)
    }
    .width('100%')
    .height(this.isTouchCompact ? 34 : 26)
    .padding({ left: 16, right: 8 })
    .onClick(() => {
      this.getStore().jumpToProjectSearchMatch(item);
    })
  }

  build() {
    Column() {
      // Header (36vp)
      Row({ space: 6 }) {
        Text('当前项目文本搜索')
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .layoutWeight(1)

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

      // Independent Search Entrance #2: Pure substring + Aa (ON by default)
      Column({ space: 6 }) {
        Row({ space: 5 }) {
          TextInput({
            text: this.projectSearch.query,
            placeholder: '在当前项目中搜索子串...'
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
              this.getStore().updateProjectSearchQuery(val);
            })
            .onSubmit((_enterKey: EnterKeyType) => {
              this.getStore().runProjectTextSearch();
            })

          Button('Aa')
            .type(ButtonType.Normal)
            .height(30)
            .padding({ left: 7, right: 7 })
            .fontSize(12)
            .fontWeight(FontWeight.Bold)
            .backgroundColor(
              this.projectSearch.caseSensitive
                ? this.getPalette().accentPrimarySubtle
                : Color.Transparent
            )
            .fontColor(
              this.projectSearch.caseSensitive
                ? this.getPalette().accentText
                : this.getPalette().textSecondary
            )
            .border({
              width: 1,
              color: this.projectSearch.caseSensitive
                ? this.getPalette().accentPrimary
                : this.getPalette().borderSubtle,
              radius: 5
            })
            .animation(LOCAL_COLOR_ANIM)
            .onClick(() => {
              this.getStore().toggleProjectSearchCaseSensitive();
            })

          Button('搜索')
            .type(ButtonType.Normal)
            .height(30)
            .fontSize(11)
            .padding({ left: 8, right: 8 })
            .backgroundColor(this.getPalette().accentPrimary)
            .fontColor('#FFFFFF')
            .borderRadius(5)
            .enabled(this.projectSearch.query.length > 0)
            .onClick(() => {
              this.getStore().runProjectTextSearch();
            })
        }
        .width('100%')

        // Scope & Subdirectory Penetration Controls (AT-SCOPE-02)
        Row({ space: 6 }) {
          if (this.projectSearch.subDirOverride.length === 0) {
            Text(
              this.activeProject !== null
                ? `仅限当前项目「${this.activeProject.displayName}」(排除构建/.gitignore)`
                : '仅限当前打开项目 (排除构建依赖/.gitignore)'
            )
              .fontSize(10)
              .fontColor(this.getPalette().textSecondary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          } else {
            Text(`当前项目子目录: ${this.projectSearch.subDirOverride}`)
              .fontSize(10)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().badgeSandboxText)
              .padding({ left: 6, right: 6, top: 2, bottom: 2 })
              .backgroundColor(this.getPalette().badgeSandboxBg)
              .borderRadius(4)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            Button('× 恢复当前项目')
              .type(ButtonType.Normal)
              .height(22)
              .fontSize(10)
              .padding({ left: 6, right: 6 })
              .backgroundColor(this.getPalette().bgCard)
              .fontColor(this.getPalette().textPrimary)
              .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
              .onClick(() => {
                this.getStore().clearProjectSearchSubDir();
              })
          }
        }
        .width('100%')

        Row({ space: 5 }) {
          TextInput({
            text: this.projectSearch.subDirInput,
            placeholder: '指定子目录路径 (如 build 或 secret_dir)'
          })
            .layoutWeight(1)
            .height(30)
            .fontSize(10)
            .placeholderFont({ size: 10 })
            .backgroundColor(this.getPalette().bgInput)
            .fontColor(this.getPalette().textPrimary)
            .placeholderColor(this.getPalette().textMuted)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
            .padding({ left: 7, right: 7, top: 0, bottom: 0 })
            .onChange((val: string) => {
              this.getStore().updateProjectSearchSubDirInput(val);
            })
            .onSubmit((_enterKey: EnterKeyType) => {
              this.getStore().runProjectTextSearch();
            })

          Button(this.projectSearch.subDirPickerOpen ? '收起目录' : '选择目录')
            .type(ButtonType.Normal)
            .height(28)
            .fontSize(10)
            .padding({ left: 7, right: 7 })
            .backgroundColor(
              this.projectSearch.subDirPickerOpen
                ? this.getPalette().accentPrimarySubtle
                : this.getPalette().bgCard
            )
            .fontColor(
              this.projectSearch.subDirPickerOpen
                ? this.getPalette().accentText
                : this.getPalette().textPrimary
            )
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
            .animation(LOCAL_COLOR_ANIM)
            .onClick(() => {
              this.getStore().toggleProjectSearchSubDirPicker();
            })
        }
        .width('100%')

        if (this.projectSearch.subDirPickerOpen) {
          Column() {
            if (this.projectSearch.loadingSubDirs) {
              Text('正在读取项目目录列表...')
                .fontSize(11)
                .fontColor(this.getPalette().textMuted)
                .padding(8)
            } else if (this.projectSearch.availableSubDirs.length === 0) {
              Text('当前项目暂无可选子目录')
                .fontSize(11)
                .fontColor(this.getPalette().textMuted)
                .padding(8)
            } else {
              List() {
                ForEach(
                  this.projectSearch.availableSubDirs,
                  (dirPath: string) => {
                    ListItem() {
                      Row({ space: 6 }) {
                        SymbolGlyph($r('sys.symbol.folder'))
                          .fontSize(12)
                          .fontColor([this.getPalette().accentText])
                        Text(dirPath)
                          .fontSize(11)
                          .fontColor(
                            this.projectSearch.subDirOverride === dirPath
                              ? this.getPalette().accentText
                              : this.getPalette().textPrimary
                          )
                          .maxLines(1)
                          .textOverflow({ overflow: TextOverflow.Ellipsis })
                          .layoutWeight(1)
                      }
                      .width('100%')
                      .height(26)
                      .padding({ left: 8, right: 8 })
                      .backgroundColor(
                        this.projectSearch.subDirOverride === dirPath
                          ? this.getPalette().highlightActiveLine
                          : Color.Transparent
                      )
                      .onClick(() => {
                        this.getStore().setProjectSearchSubDir(dirPath);
                      })
                    }
                  },
                  (dirPath: string) => `subdir:${dirPath}:${this.projectSearch.subDirOverride === dirPath}`
                )
              }
              .width('100%')
              .constraintSize({ maxHeight: 140 })
              .scrollBar(BarState.Auto)
              .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
            }
          }
          .width('100%')
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
          .transition(createAccordionContentTransition())
        }
      }
      .width('100%')
      .padding({ left: 8, right: 8, top: 8, bottom: 8 })
      .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

      // Streaming Progress Banner (AT-SEARCH-03)
      if (this.projectSearch.running) {
        Column({ space: 4 }) {
          Row({ space: 6 }) {
            Text(
              `正在扫描... (${this.projectSearch.filesDone}/${this.projectSearch.filesTotal})`
            )
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.getPalette().bannerInfoText)
              .layoutWeight(1)

            Button('取消')
              .type(ButtonType.Normal)
              .height(24)
              .fontSize(11)
              .padding({ left: 8, right: 8 })
              .backgroundColor(this.getPalette().bgCard)
              .fontColor(this.getPalette().dangerAction)
              .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
              .onClick(() => {
                this.getStore().cancelProjectTextSearch();
              })
          }
          .width('100%')

          if (this.projectSearch.currentFile.length > 0) {
            Text(this.projectSearch.currentFile)
              .fontSize(10)
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .width('100%')
          }
        }
        .width('100%')
        .padding({ left: 8, right: 8, top: 6, bottom: 6 })
        .backgroundColor(this.getPalette().bannerInfoBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerInfoBorder })
        .transition(createTopBannerTransition())
      }

      // Results Summary
      if (
        this.projectSearch.hasSearched &&
        !this.projectSearch.running
      ) {
        Row() {
          Text(this.formatSummaryText(this.projectSearch))
            .fontSize(11)
            .fontColor(
              this.projectSearch.totalMatches === 0
                ? this.getPalette().textMuted
                : this.getPalette().textSecondary
            )
            .maxLines(2)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 6, bottom: 6 })
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
        .transition(createTopBannerTransition())
      }

      // Results List or Empty Guidance
      if (
        !this.projectSearch.running &&
        !this.projectSearch.hasSearched
      ) {
        Column({ space: 6 }) {
          Text('当前项目纯文本子串检索')
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.getPalette().textSecondary)
          Text(
            this.activeProject !== null
              ? `仅在当前打开项目「${this.activeProject.displayName}」内检索（不跨历史项目）；可通过「指定子目录路径」穿透构建或隐藏目录。`
              : '仅在当前打开项目内检索，默认排除构建产物与 .gitignore 目录。'
          )
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .textAlign(TextAlign.Center)
            .lineHeight(17)
        }
        .width('100%')
        .layoutWeight(1)
        .padding(20)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else if (
        !this.projectSearch.running &&
        this.projectSearch.groups.length === 0
      ) {
        Column() {
          Text('未找到匹配该子串的文本行')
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
            this.buildFlattenedRows(this.projectSearch),
            (row: ProjectSearchDisplayRow) => {
              ListItem() {
                if (row.isHeader) {
                  ProjectSearchGroupHeaderView({
                    relPath: row.relPath,
                    initialExpanded: row.expanded,
                    initialMatchCount: row.matchCount,
                    isTouchCompact: this.isTouchCompact
                  })
                } else if (row.matchItem !== null) {
                  this.buildMatchRow(row.matchItem);
                }
              }
              .transition(
                !row.isHeader ? createTreeRowExpandTransition() : TransitionEffect.IDENTITY
              )
            },
            (row: ProjectSearchDisplayRow) => row.key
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
