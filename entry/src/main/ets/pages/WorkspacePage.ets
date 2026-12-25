import { CandidatePickerModal } from '../components/CandidatePickerModal';
import { CodeViewportContainer } from '../components/CodeViewportContainer';
import { FileTreePanel } from '../components/FileTreePanel';
import { GotoLineDialog } from '../components/GotoLineDialog';
import { OutlinePanel } from '../components/OutlinePanel';
import { ProjectSearchPanel } from '../components/ProjectSearchPanel';
import { ReferencesPanel } from '../components/ReferencesPanel';
import { SymbolSearchPanel } from '../components/SymbolSearchPanel';
import { TabBarView } from '../components/TabBarView';
import {
  WelcomeAndSandboxView,
  WorkspaceModalsOverlay
} from '../components/WelcomeAndSandboxView';
import {
  InFileSearchState,
  LayoutBreakpoint,
  NavHistoryEntryModel,
  NavHistorySnapshotModel,
  ProjectDescriptor,
  ProjectIndexStatusModel,
  ReferencesPanelState,
  SidebarSection,
  SingleFileBannerState,
  WorkspaceMode
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_ACTIVE_SOFT_WRAP,
  UI_KEY_DRAWER_OPEN,
  UI_KEY_FONT_SIZE_FP,
  UI_KEY_HAS_READABLE_DOC,
  UI_KEY_HISTORY_OPEN,
  UI_KEY_INDEX_STATUS,
  UI_KEY_IN_FILE_SEARCH,
  UI_KEY_MODE,
  UI_KEY_NAV_HISTORY,
  UI_KEY_REFERENCES_PANEL,
  UI_KEY_SHOW_SANDBOX_VIEW,
  UI_KEY_SIDEBAR_COLLAPSED,
  UI_KEY_SIDEBAR_SECTION,
  UI_KEY_SINGLE_FILE_BANNER,
  UI_KEY_SUSPENDED_PROJECT,
  UI_KEY_TOAST_IS_ERROR,
  UI_KEY_TOAST_MESSAGE,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  DURATION_LOCAL_MS,
  LOCAL_COLOR_ANIM,
  createBottomSheetTransition,
  createDesktopSidebarTransition,
  createHierarchyBaseTransition,
  createHierarchyForwardTransition,
  createLeftDrawerTransition,
  createModalOverlayShellTransition,
  createModalPageTransition,
  createModalScrimTransition,
  createPopoverMenuTransition,
  createSidebarSectionTransition,
  createToastTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

@Entry
@Component
struct WorkspacePage {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_MODE) mode: WorkspaceMode = 'WELCOME_IDLE';
  @StorageLink(UI_KEY_SIDEBAR_SECTION) activeSidebarSection: SidebarSection = 'EXPLORER';
  @StorageLink(UI_KEY_SIDEBAR_COLLAPSED) sidebarCollapsedDesktop: boolean = false;
  @StorageLink(UI_KEY_DRAWER_OPEN) drawerOpenOverlay: boolean = false;
  @StorageLink(UI_KEY_SHOW_SANDBOX_VIEW) showSandboxViewInWelcome: boolean = false;
  @StorageLink(UI_KEY_FONT_SIZE_FP) fontSizeFp: number = 14;
  @StorageLink(UI_KEY_ACTIVE_SOFT_WRAP) activeSoftWrap: boolean = false;
  @StorageLink(UI_KEY_HAS_READABLE_DOC) hasReadableDoc: boolean = false;
  @StorageLink(UI_KEY_HISTORY_OPEN) historyDropdownOpen: boolean = false;
  @StorageLink(UI_KEY_TOAST_MESSAGE) toastMessage: string = '';
  @StorageLink(UI_KEY_TOAST_IS_ERROR) toastIsError: boolean = false;
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_SUSPENDED_PROJECT) suspendedProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_SINGLE_FILE_BANNER) singleFileBanner: SingleFileBannerState | null = null;
  @StorageLink(UI_KEY_NAV_HISTORY) navHistory: NavHistorySnapshotModel = {
    ok: true,
    canGoBack: false,
    canGoForward: false,
    cursor: -1,
    hasTarget: false,
    target: null,
    entries: []
  };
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
  @StorageLink(UI_KEY_IN_FILE_SEARCH) inFileSearch: InFileSearchState = {
    visible: false,
    query: '',
    caseSensitive: true,
    totalMatches: 0,
    activeMatchIndex: 0
  };
  @StorageLink(UI_KEY_REFERENCES_PANEL) referencesPanel: ReferencesPanelState = {
    visible: false,
    symbolName: '',
    activeIndex: -1,
    locations: []
  };
  @State windowWidthVp: number = 1024;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private getBreakpoint(): LayoutBreakpoint {
    if (this.windowWidthVp >= 840) {
      return 'EXPANDED';
    }
    if (this.windowWidthVp >= 600) {
      return 'MEDIUM';
    }
    return 'COMPACT';
  }

  private isRailSectionActive(section: SidebarSection): boolean {
    if (section === 'SANDBOX_PROJECTS') {
      return this.showSandboxViewInWelcome;
    }
    if (this.showSandboxViewInWelcome || this.activeSidebarSection !== section) {
      return false;
    }
    return this.getBreakpoint() === 'EXPANDED'
      ? !this.sidebarCollapsedDesktop
      : this.drawerOpenOverlay;
  }

  private onRailClick(section: SidebarSection): void {
    const store: WorkspaceStore = this.getStore();
    const bp: LayoutBreakpoint = this.getBreakpoint();
    if (section === 'SANDBOX_PROJECTS') {
      store.drawerOpenOverlay = false;
      store.setSandboxViewVisible(!store.showSandboxViewInWelcome);
      return;
    }

    store.showSandboxViewInWelcome = false;
    if (bp === 'EXPANDED') {
      if (store.activeSidebarSection === section) {
        store.sidebarCollapsedDesktop = !store.sidebarCollapsedDesktop;
      } else {
        store.activeSidebarSection = section;
        store.sidebarCollapsedDesktop = false;
      }
    } else {
      if (store.activeSidebarSection === section && store.drawerOpenOverlay) {
        store.drawerOpenOverlay = false;
      } else {
        store.activeSidebarSection = section;
        store.drawerOpenOverlay = true;
      }
    }
    store.notifyUiRefresh();
  }

  @Builder
  private buildActivityRail() {
    Column() {
      // Top 4 pure workbench entries (Explorer / Outline[M3] / ProjectSearch[M3] / SymbolSearch[M4])
      Column({ space: 6 }) {
        this.buildRailIconButton($r('sys.symbol.folder'), 'EXPLORER');
        this.buildRailIconButton($r('sys.symbol.list_bullet'), 'OUTLINE');
        this.buildRailIconButton($r('sys.symbol.magnifyingglass'), 'PROJECT_SEARCH');
        this.buildRailIconButton($r('sys.symbol.dot_grid_2x2'), 'SYMBOL_SEARCH');
      }
      .padding({ top: 8 })

      Blank()

      // Bottom 5th entry: Projects & Sandbox Center
      Column() {
        this.buildRailIconButton($r('sys.symbol.archivebox'), 'SANDBOX_PROJECTS');
      }
      .padding({ bottom: 10 })
    }
    .width(this.getBreakpoint() === 'EXPANDED' ? 48 : 44)
    .height('100%')
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildRailIconButton(symbolRes: Resource, section: SidebarSection) {
    Button() {
      SymbolGlyph(symbolRes)
        .fontSize(20)
        .fontColor([
          this.isRailSectionActive(section)
            ? this.getPalette().accentPrimary
            : this.getPalette().textSecondary
        ])
    }
    .type(ButtonType.Normal)
    .width(38)
    .height(38)
    .backgroundColor(
      this.isRailSectionActive(section)
        ? this.getPalette().accentPrimarySubtle
        : Color.Transparent
    )
    .borderRadius(8)
    .animation(LOCAL_COLOR_ANIM)
    .onClick(() => {
      this.onRailClick(section);
    })
  }

  @Builder
  private buildSidebarContent(isTouchCompact: boolean, showClose: boolean) {
    Stack() {
      if (this.activeSidebarSection === 'EXPLORER') {
        FileTreePanel({
          isTouchCompact: isTouchCompact,
          showCloseDrawerBtn: showClose
        })
          .width('100%')
          .height('100%')
          .transition(createSidebarSectionTransition())
      } else if (this.activeSidebarSection === 'OUTLINE') {
        OutlinePanel({
          isTouchCompact: isTouchCompact,
          showCloseDrawerBtn: showClose
        })
          .width('100%')
          .height('100%')
          .transition(createSidebarSectionTransition())
      } else if (this.activeSidebarSection === 'PROJECT_SEARCH') {
        ProjectSearchPanel({
          isTouchCompact: isTouchCompact,
          showCloseDrawerBtn: showClose
        })
          .width('100%')
          .height('100%')
          .transition(createSidebarSectionTransition())
      } else {
        SymbolSearchPanel({
          isTouchCompact: isTouchCompact,
          showCloseDrawerBtn: showClose
        })
          .width('100%')
          .height('100%')
          .transition(createSidebarSectionTransition())
      }
    }
    .width('100%')
    .height('100%')
    .clip(true)
  }

  @Builder
  private buildProjectTopToolbar() {
    Row({ space: 6 }) {
      if (this.getBreakpoint() === 'COMPACT') {
        Button() {
          SymbolGlyph($r('sys.symbol.line_3_horizontal'))
            .fontSize(18)
            .fontColor([this.getPalette().textPrimary])
        }
        .type(ButtonType.Normal)
        .width(34)
        .height(34)
        .backgroundColor(Color.Transparent)
        .borderRadius(6)
        .onClick(() => {
          this.getStore().setDrawerOpen(true);
        })
      }

      // M3 NavHistory Back [←], Forward [→], and [🕒 最近历史轨迹]
      Row({ space: 2 }) {
        Button() {
          SymbolGlyph($r('sys.symbol.arrow_left'))
            .fontSize(15)
            .fontColor([
              this.navHistory.canGoBack
                ? this.getPalette().textPrimary
                : this.getPalette().textMuted
            ])
        }
          .type(ButtonType.Normal)
          .width(28)
          .height(28)
          .padding(0)
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
          .enabled(this.navHistory.canGoBack)
          .opacity(this.navHistory.canGoBack ? 1.0 : 0.45)
          .onClick(() => {
            this.getStore().goBackHistory();
          })

        Button() {
          SymbolGlyph($r('sys.symbol.arrow_right'))
            .fontSize(15)
            .fontColor([
              this.navHistory.canGoForward
                ? this.getPalette().textPrimary
                : this.getPalette().textMuted
            ])
        }
          .type(ButtonType.Normal)
          .width(28)
          .height(28)
          .padding(0)
          .backgroundColor(this.getPalette().bgCard)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
          .enabled(this.navHistory.canGoForward)
          .opacity(this.navHistory.canGoForward ? 1.0 : 0.45)
          .onClick(() => {
            this.getStore().goForwardHistory();
          })

        Button(this.getBreakpoint() === 'COMPACT' ? '🕒' : '🕒 历史')
          .type(ButtonType.Normal)
          .height(28)
          .fontSize(11)
          .padding({ left: 6, right: 6 })
          .backgroundColor(
            this.historyDropdownOpen
              ? this.getPalette().accentPrimarySubtle
              : this.getPalette().bgCard
          )
          .fontColor(
            this.historyDropdownOpen
              ? this.getPalette().accentPrimary
              : this.getPalette().textPrimary
          )
          .border({
            width: 1,
            color: this.historyDropdownOpen
              ? this.getPalette().accentPrimary
              : this.getPalette().borderSubtle,
            radius: 5
          })
          .animation(LOCAL_COLOR_ANIM)
          .onClick(() => {
            this.getStore().toggleHistoryDropdown();
          })
      }

      if (this.activeProject !== null) {
        Text(this.activeProject.displayName)
          .fontSize(13)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .constraintSize({ maxWidth: this.getBreakpoint() === 'COMPACT' ? 76 : 200 })

        if (this.getBreakpoint() !== 'COMPACT') {
          Text(
            this.activeProject.sourceKind === 'IN_PLACE_AUTHORIZED'
              ? '本地授权只读'
              : '沙箱只读副本'
          )
            .fontSize(10)
            .fontColor(
              this.activeProject.sourceKind === 'IN_PLACE_AUTHORIZED'
                ? this.getPalette().badgeInPlaceText
                : this.getPalette().badgeSandboxText
            )
            .padding({ left: 6, right: 6, top: 2, bottom: 2 })
            .backgroundColor(
              this.activeProject.sourceKind === 'IN_PLACE_AUTHORIZED'
                ? this.getPalette().badgeInPlaceBg
                : this.getPalette().badgeSandboxBg
            )
            .borderRadius(4)
        }

        if (this.indexStatus.state === 'INDEXING') {
          Text(`索引 ${this.indexStatus.percent}%`)
            .fontSize(10)
            .fontColor(this.getPalette().bannerInfoText)
            .padding({ left: 6, right: 6, top: 2, bottom: 2 })
            .backgroundColor(this.getPalette().bannerInfoBg)
            .border({ width: 1, color: this.getPalette().bannerInfoBorder, radius: 4 })
        } else if (
          this.getBreakpoint() === 'EXPANDED' &&
          this.indexStatus.state === 'READY'
        ) {
          Text(`索引就绪 (${this.indexStatus.totalSymbols})`)
            .fontSize(10)
            .fontColor(this.getPalette().textSecondary)
            .padding({ left: 6, right: 6, top: 2, bottom: 2 })
            .backgroundColor(this.getPalette().bgCard)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 4 })
        }
      }

      Blank()

      this.buildReaderViewControls();

      if (this.getBreakpoint() === 'COMPACT') {
        Button() {
          SymbolGlyph($r('sys.symbol.archivebox'))
            .fontSize(16)
            .fontColor([this.getPalette().textSecondary])
        }
        .type(ButtonType.Normal)
        .width(36)
        .height(36)
        .backgroundColor(Color.Transparent)
        .borderRadius(6)
        .onClick(() => {
          this.getStore().setSandboxViewVisible(!this.showSandboxViewInWelcome);
        })
      }
    }
    .width('100%')
    .height(44)
    .padding({ left: 8, right: 10 })
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildSingleFileTopBar() {
    Row({ space: 8 }) {
      Button(
        this.suspendedProject !== null
          ? `← 关闭单文件并返回原项目: ${this.suspendedProject.displayName}`
          : '× 关闭单文件'
      )
        .height(34)
        .fontSize(12)
        .fontWeight(FontWeight.Medium)
        .backgroundColor(this.getPalette().accentPrimary)
        .fontColor('#FFFFFF')
        .borderRadius(6)
        .constraintSize({ maxWidth: this.getBreakpoint() === 'COMPACT' ? 210 : 360 })
        .onClick(() => {
          this.getStore().closeSingleFileMode();
        })

      if (this.singleFileBanner !== null) {
        Text(this.singleFileBanner.fileName)
          .fontSize(13)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
      } else {
        Blank()
      }

      if (this.getBreakpoint() !== 'COMPACT') {
        Text('只读临时副本')
          .fontSize(10)
          .fontColor(this.getPalette().badgeSandboxText)
          .padding({ left: 6, right: 6, top: 2, bottom: 2 })
          .backgroundColor(this.getPalette().badgeSandboxBg)
          .borderRadius(4)
      }

      this.buildReaderViewControls();
    }
    .width('100%')
    .height(48)
    .padding({ left: 10, right: 10 })
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }

  @Builder
  private buildReaderViewControls() {
    Row({ space: 4 }) {
      if (this.hasReadableDoc) {
        Button('查找')
          .type(ButtonType.Normal)
          .height(30)
          .fontSize(11)
          .padding({ left: 7, right: 7 })
          .backgroundColor(
            this.inFileSearch.visible
              ? this.getPalette().accentPrimarySubtle
              : this.getPalette().bgCard
          )
          .fontColor(
            this.inFileSearch.visible
              ? this.getPalette().accentPrimary
              : this.getPalette().textPrimary
          )
          .border({
            width: 1,
            color: this.inFileSearch.visible
              ? this.getPalette().accentPrimary
              : this.getPalette().borderSubtle,
            radius: 6
          })
          .animation(LOCAL_COLOR_ANIM)
          .onClick(() => {
            this.getStore().toggleInFileSearch();
          })

        Button('#行')
          .type(ButtonType.Normal)
          .height(30)
          .fontSize(11)
          .padding({ left: 7, right: 7 })
          .backgroundColor(this.getPalette().bgCard)
          .fontColor(this.getPalette().textPrimary)
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
          .onClick(() => {
            this.getStore().openGotoLineDialog();
          })
      }

      Button(this.activeSoftWrap ? '换行:开' : '换行:关')
        .type(ButtonType.Normal)
        .height(30)
        .fontSize(11)
        .padding({ left: 8, right: 8 })
        .backgroundColor(
          this.activeSoftWrap
            ? this.getPalette().accentPrimarySubtle
            : this.getPalette().bgCard
        )
        .fontColor(this.getPalette().textPrimary)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
        .animation(LOCAL_COLOR_ANIM)
        .onClick(() => {
          this.getStore().toggleSoftWrap();
        })

      Button('A-')
        .type(ButtonType.Normal)
        .height(30)
        .fontSize(11)
        .padding({ left: 7, right: 7 })
        .backgroundColor(this.getPalette().bgCard)
        .fontColor(this.getPalette().textPrimary)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
        .onClick(() => {
          this.getStore().adjustFontSize(-1);
        })

      Text(`${this.fontSizeFp}`)
        .fontSize(11)
        .fontColor(this.getPalette().textSecondary)
        .width(20)
        .textAlign(TextAlign.Center)

      Button('A+')
        .type(ButtonType.Normal)
        .height(30)
        .fontSize(11)
        .padding({ left: 7, right: 7 })
        .backgroundColor(this.getPalette().bgCard)
        .fontColor(this.getPalette().textPrimary)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
        .onClick(() => {
          this.getStore().adjustFontSize(1);
        })
    }
  }

  @Builder
  private buildCompactModalDrawer() {
    Stack({ alignContent: Alignment.TopStart }) {
      // Scrim to dismiss drawer
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#66000000')
        .transition(createModalScrimTransition())
        .onClick(() => {
          this.getStore().setDrawerOpen(false);
        })

      Column() {
        // 4 segmented tabs in Compact drawer: 文件树 | 大纲 | 项目搜索 | 符号搜索
        Row({ space: 4 }) {
          this.buildCompactDrawerSegment('文件树', 'EXPLORER');
          this.buildCompactDrawerSegment('大纲', 'OUTLINE');
          this.buildCompactDrawerSegment('项目搜索', 'PROJECT_SEARCH');
          this.buildCompactDrawerSegment('符号搜索', 'SYMBOL_SEARCH');
        }
        .width('100%')
        .padding(6)
        .backgroundColor(this.getPalette().bgRailAndTabbar)
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

        Column() {
          this.buildSidebarContent(true, true);
        }
        .layoutWeight(1)
        .width('100%')

        // Bottom link to Projects & Sandbox Management
        Row() {
          Button('项目列表与沙箱存储管理')
            .type(ButtonType.Normal)
            .width('100%')
            .height(38)
            .fontSize(12)
            .backgroundColor(this.getPalette().bgCard)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
            .borderRadius(8)
            .onClick(() => {
              const store: WorkspaceStore = this.getStore();
              store.drawerOpenOverlay = false;
              store.showSandboxViewInWelcome = true;
              store.refreshSandboxStats();
            })
        }
        .width('100%')
        .padding(10)
        .backgroundColor(this.getPalette().bgRailAndTabbar)
        .border({ width: { top: 1 }, color: this.getPalette().borderSubtle })
      }
      .width('82%')
      .constraintSize({ maxWidth: 320 })
      .height('100%')
      .backgroundColor(this.getPalette().bgSidebar)
      .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })
      .shadow({ radius: 20, color: '#55000000', offsetX: 4 })
      .transition(createLeftDrawerTransition())
    }
    .width('100%')
    .height('100%')
    .transition(createModalOverlayShellTransition())
  }

  @Builder
  private buildCompactDrawerSegment(label: string, targetSection: SidebarSection) {
    Button(label)
      .type(ButtonType.Normal)
      .layoutWeight(1)
      .height(30)
      .fontSize(11)
      .backgroundColor(
        this.activeSidebarSection === targetSection
          ? this.getPalette().accentPrimary
          : Color.Transparent
      )
      .fontColor(
        this.activeSidebarSection === targetSection
          ? '#FFFFFF'
          : this.getPalette().textSecondary
      )
      .borderRadius(6)
      .animation(LOCAL_COLOR_ANIM)
      .onClick(() => {
        const store: WorkspaceStore = this.getStore();
        store.activeSidebarSection = targetSection;
        store.notifyUiRefresh();
      })
  }

  private extractHistoryFileName(relPath: string): string {
    const idx: number = relPath.lastIndexOf('/');
    if (idx >= 0 && idx + 1 < relPath.length) {
      return relPath.substring(idx + 1);
    }
    return relPath;
  }

  private getRecentHistoryIndices(entries: Array<NavHistoryEntryModel>): Array<number> {
    const out: Array<number> = [];
    const startIdx: number = Math.max(0, entries.length - 15);
    for (let i = entries.length - 1; i >= startIdx; i--) {
      out.push(i);
    }
    return out;
  }

  @Builder
  private buildHistoryTrajectoryDropdown() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor(Color.Transparent)
        .onClick(() => {
          this.getStore().closeHistoryDropdown();
        })

      Column({ space: 2 }) {
        Row() {
          Text('最近历史轨迹（最多 15 条）')
            .fontSize(11)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .layoutWeight(1)

          Button() {
            SymbolGlyph($r('sys.symbol.xmark'))
              .fontSize(12)
              .fontColor([this.getPalette().textSecondary])
          }
            .type(ButtonType.Normal)
            .width(24)
            .height(24)
            .padding(0)
            .backgroundColor(Color.Transparent)
            .borderRadius(4)
            .onClick(() => {
              this.getStore().closeHistoryDropdown();
            })
        }
        .width('100%')
        .padding({ left: 8, right: 4, top: 4, bottom: 4 })
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

        if (this.navHistory.entries.length === 0) {
          Text('暂无跳转历史（点击大纲、搜索结果或指定行跳转后将自动记录）')
            .fontSize(11)
            .fontColor(this.getPalette().textMuted)
            .padding(12)
            .lineHeight(16)
        } else {
          List() {
            ForEach(
              this.getRecentHistoryIndices(this.navHistory.entries),
              (idx: number) => {
                ListItem() {
                  Row({ space: 6 }) {
                    Text(idx === this.navHistory.cursor ? '✓' : ' ')
                      .fontSize(11)
                      .fontWeight(FontWeight.Bold)
                      .fontColor(this.getPalette().accentPrimary)
                      .width(14)

                    Column({ space: 1 }) {
                      Text(
                        `${this.extractHistoryFileName(this.navHistory.entries[idx].relPath)} :L${this.navHistory.entries[idx].line}`
                      )
                        .fontSize(12)
                        .fontWeight(
                          idx === this.navHistory.cursor
                            ? FontWeight.Bold
                            : FontWeight.Normal
                        )
                        .fontColor(
                          idx === this.navHistory.cursor
                            ? this.getPalette().textPrimary
                            : this.getPalette().textSecondary
                        )
                        .maxLines(1)
                        .textOverflow({ overflow: TextOverflow.Ellipsis })

                      Text(this.navHistory.entries[idx].relPath)
                        .fontSize(10)
                        .fontColor(this.getPalette().textMuted)
                        .maxLines(1)
                        .textOverflow({ overflow: TextOverflow.Ellipsis })
                    }
                    .alignItems(HorizontalAlign.Start)
                    .layoutWeight(1)
                  }
                  .width('100%')
                  .padding({ left: 8, right: 8, top: 6, bottom: 6 })
                  .backgroundColor(
                    idx === this.navHistory.cursor
                      ? this.getPalette().highlightActiveLine
                      : Color.Transparent
                  )
                  .borderRadius(4)
                  .onClick(() => {
                    this.getStore().jumpToHistoryIndex(idx);
                  })
                }
              },
              (idx: number) => `hist:${idx}:${this.navHistory.entries[idx].relPath}:${this.navHistory.entries[idx].line}:${this.navHistory.cursor === idx}`
            )
          }
          .width('100%')
          .constraintSize({ maxHeight: 320 })
          .scrollBar(BarState.Auto)
          .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
        }
      }
      .width(this.getBreakpoint() === 'COMPACT' ? '88%' : 300)
      .constraintSize({ maxWidth: 320 })
      .padding(4)
      .margin({
        top: 46,
        left: this.getBreakpoint() === 'EXPANDED'
          ? (this.sidebarCollapsedDesktop ? 56 : 316)
          : (this.getBreakpoint() === 'MEDIUM' ? 52 : 12)
      })
      .backgroundColor(this.getPalette().bgOverlayMenu)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
      .shadow({ radius: 14, color: '#33000000', offsetY: 4 })
      .transition(createPopoverMenuTransition())
    }
    .width('100%')
    .height('100%')
    .transition(TransitionEffect.IDENTITY.animation({ duration: DURATION_LOCAL_MS }))
  }

  build() {
    Stack({ alignContent: Alignment.Bottom }) {
      // Root Hierarchy Container: Stack allows Welcome <-> Project Workspace <-> Single-File Modal to cross-transition cleanly
      Stack() {
        if (this.mode === 'SINGLE_FILE_MODAL') {
          // Single-file mode (REQ-OPEN-05): no file tree, no project/symbol search, no tab bar
          Column() {
            this.buildSingleFileTopBar();
            CodeViewportContainer()
              .layoutWeight(1)
              .width('100%')
          }
          .width('100%')
          .height('100%')
          .backgroundColor(this.getPalette().bgCanvas)
          .transition(createModalPageTransition())
        } else if (this.mode === 'WELCOME_IDLE') {
          WelcomeAndSandboxView({
            isCompact: this.getBreakpoint() === 'COMPACT'
          })
            .width('100%')
            .height('100%')
            .transition(createHierarchyBaseTransition())
        } else {
          // PROJECT_ACTIVE: Responsive 3-tier layout
          Row() {
            if (this.getBreakpoint() !== 'COMPACT') {
              this.buildActivityRail();
            }

            Stack() {
              if (this.showSandboxViewInWelcome) {
                WelcomeAndSandboxView({
                  isCompact: this.getBreakpoint() === 'COMPACT'
                })
                  .width('100%')
                  .height('100%')
                  .transition(createHierarchyBaseTransition())
              } else {
                Row() {
                  if (
                    this.getBreakpoint() === 'EXPANDED' &&
                    !this.sidebarCollapsedDesktop
                  ) {
                    Column() {
                      this.buildSidebarContent(false, false);
                    }
                    .width(260)
                    .height('100%')
                    .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })
                    .transition(createDesktopSidebarTransition())
                  }

                  Column() {
                    this.buildProjectTopToolbar();
                    TabBarView()
                    CodeViewportContainer()
                      .layoutWeight(1)
                      .width('100%')

                    if (
                      this.referencesPanel.visible &&
                      this.mode === 'PROJECT_ACTIVE' &&
                      this.getBreakpoint() !== 'COMPACT'
                    ) {
                      ReferencesPanel({ isCompact: false })
                        .width('100%')
                        .height(210)
                        .transition(createBottomSheetTransition())
                    }
                  }
                  .layoutWeight(1)
                  .height('100%')
                }
                .width('100%')
                .height('100%')
                .transition(createHierarchyForwardTransition())
              }
            }
            .layoutWeight(1)
            .height('100%')
            .clip(true)
          }
          .width('100%')
          .height('100%')
          .backgroundColor(this.getPalette().bgCanvas)
          .transition(createHierarchyForwardTransition())
        }
      }
      .width('100%')
      .height('100%')
      .backgroundColor(this.getPalette().bgCanvas)
      .clip(true)

      // Medium / Compact Overlay Sidebar Drawer
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        !this.showSandboxViewInWelcome &&
        this.drawerOpenOverlay &&
        this.getBreakpoint() !== 'EXPANDED'
      ) {
        if (this.getBreakpoint() === 'COMPACT') {
          this.buildCompactModalDrawer();
        } else {
          // MEDIUM overlay drawer (260vp + scrim)
          Stack({ alignContent: Alignment.TopStart }) {
            Column()
              .width('100%')
              .height('100%')
              .backgroundColor('#55000000')
              .transition(createModalScrimTransition())
              .onClick(() => {
                this.getStore().setDrawerOpen(false);
              })

            Column() {
              this.buildSidebarContent(true, true);
            }
            .width(260)
            .height('100%')
            .backgroundColor(this.getPalette().bgSidebar)
            .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })
            .shadow({ radius: 20, color: '#44000000', offsetX: 4 })
            .transition(createLeftDrawerTransition())
          }
          .width('100%')
          .height('100%')
          .transition(createModalOverlayShellTransition())
        }
      }

      // Compact Phone Bottom Sheet for Semantic References (AT-INT-06)
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        !this.showSandboxViewInWelcome &&
        !this.drawerOpenOverlay &&
        this.referencesPanel.visible &&
        this.getBreakpoint() === 'COMPACT'
      ) {
        Column() {
          ReferencesPanel({ isCompact: true })
        }
        .width('100%')
        .height('46%')
        .shadow({ radius: 16, color: '#44000000', offsetY: -2 })
        .transition(createBottomSheetTransition())
      }

      // Floating NavHistory Trajectory Dropdown Overlay (AT-HIST-01)
      if (
        this.mode === 'PROJECT_ACTIVE' &&
        !this.showSandboxViewInWelcome &&
        this.historyDropdownOpen
      ) {
        this.buildHistoryTrajectoryDropdown();
      }

      // Non-blocking Toast Banner
      if (this.toastMessage.length > 0) {
        Row({ space: 8 }) {
          Text(this.toastMessage)
            .fontSize(12)
            .fontColor(
              this.toastIsError
                ? this.getPalette().bannerDangerText
                : this.getPalette().textPrimary
            )
            .layoutWeight(1)
            .maxLines(3)

          Button() {
            SymbolGlyph($r('sys.symbol.xmark'))
              .fontSize(13)
              .fontColor([this.getPalette().textSecondary])
          }
            .type(ButtonType.Normal)
            .width(24)
            .height(24)
            .padding(0)
            .backgroundColor(Color.Transparent)
            .borderRadius(4)
            .onClick(() => {
              this.getStore().dismissToast();
            })
        }
        .width('92%')
        .constraintSize({ maxWidth: 560 })
        .padding({ left: 12, right: 8, top: 8, bottom: 8 })
        .margin({ bottom: 16 })
        .backgroundColor(
          this.toastIsError
            ? this.getPalette().bannerDangerBg
            : this.getPalette().bgOverlayMenu
        )
        .border({
          width: 1,
          color: this.toastIsError
            ? this.getPalette().bannerDangerBorder
            : this.getPalette().borderSubtle,
          radius: 8
        })
        .shadow({ radius: 12, color: '#33000000', offsetY: 3 })
        .transition(createToastTransition())
        .onClick(() => {
          this.getStore().dismissToast();
        })
      }

      // Global Modals (Import Progress, .zip Conflict, Safe Delete Confirmation, Goto Line, Candidate Picker)
      WorkspaceModalsOverlay()
      GotoLineDialog()
      CandidatePickerModal()
    }
    .width('100%')
    .height('100%')
    .onAreaChange((_oldArea: Area, newArea: Area) => {
      const w: number = Number(newArea.width);
      if (w > 0 && Math.abs(w - this.windowWidthVp) > 1) {
        this.windowWidthVp = w;
      }
    })
  }
}
