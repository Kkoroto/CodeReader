import { SplitPaneLayoutState, TabViewState } from '../model/WorkspaceModels';
import {
  UI_KEY_PANE0_ACTIVE_TAB_PATH,
  UI_KEY_PANE0_TABS,
  UI_KEY_PANE1_ACTIVE_TAB_PATH,
  UI_KEY_PANE1_TABS,
  UI_KEY_SPLIT_LAYOUT,
  WORKSPACE_REVISION_KEY,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  createTabItemTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

@Component
struct TabBarItemView {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_SPLIT_LAYOUT) splitLayout: SplitPaneLayoutState = {
    supported: false,
    enabled: false,
    activePaneId: 0,
    splitRatio: 0.5,
    sidebarWidthVp: 260,
    lastFocusedMdRelPath: ''
  };
  @StorageLink(UI_KEY_PANE0_ACTIVE_TAB_PATH) pane0ActiveTabRelPath: string = '';
  @StorageLink(UI_KEY_PANE1_ACTIVE_TAB_PATH) pane1ActiveTabRelPath: string = '';
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('syncDisplayTitle') storeRevision: number = 0;
  @Prop paneId: number = 0;
  @Prop isPaneFocused: boolean = true;
  @Prop relPath: string = '';
  @Prop initialTitle: string = '';
  @State displayTitle: string = '';

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private isTabActive(): boolean {
    const activePath: string = this.paneId === 1
      ? this.pane1ActiveTabRelPath
      : this.pane0ActiveTabRelPath;
    return this.relPath === activePath;
  }

  aboutToAppear(): void {
    this.displayTitle = this.initialTitle;
    this.syncDisplayTitle();
  }

  syncDisplayTitle(): void {
    const latest: string = this.getStore().getTabDisambiguatedTitleForPane(this.relPath, this.paneId);
    if (latest.length > 0 && latest !== this.displayTitle) {
      this.displayTitle = latest;
    }
  }

  @Builder
  private buildTabContextMenu() {
    Menu() {
      if (this.splitLayout.supported) {
        MenuItemGroup() {
          MenuItem({ content: '移至另一分栏' })
            .onClick(() => {
              this.getStore().moveTabToOtherPane(this.relPath, this.paneId);
            })
          MenuItem({ content: '在另一分栏对照打开' })
            .onClick(() => {
              this.getStore().duplicateTabToOtherPane(this.relPath, this.paneId);
            })
        }
        MenuItemGroup() {
          MenuItem({ content: '关闭当前标签页' })
            .onClick(() => {
              this.getStore().closeTabInPane(this.relPath, this.paneId);
            })
          MenuItem({ content: '关闭其他标签页' })
            .onClick(() => {
              this.getStore().closeOtherTabsInPane(this.relPath, this.paneId);
            })
          MenuItem({ content: '关闭全部标签页' })
            .onClick(() => {
              this.getStore().closeAllTabsInPane(this.paneId);
            })
        }
      } else {
        MenuItem({ content: '关闭当前标签页' })
          .onClick(() => {
            this.getStore().closeTabInPane(this.relPath, this.paneId);
          })
        MenuItem({ content: '关闭其他标签页' })
          .onClick(() => {
            this.getStore().closeOtherTabsInPane(this.relPath, this.paneId);
          })
        MenuItem({ content: '关闭全部标签页' })
          .onClick(() => {
            this.getStore().closeAllTabsInPane(this.paneId);
          })
      }
    }
  }

  build() {
    Row({ space: 4 }) {
      Row({ space: 6 }) {
        SymbolGlyph($r('sys.symbol.doc_plaintext'))
          .fontSize(13)
          .fontColor([
            this.isTabActive()
              ? ((!this.splitLayout.enabled || this.isPaneFocused)
                ? this.getPalette().accentText
                : this.getPalette().textSecondary)
              : this.getPalette().textMuted
          ])

        Text(this.displayTitle.length > 0 ? this.displayTitle : this.initialTitle)
          .fontSize(12)
          .fontColor(
            this.isTabActive()
              ? ((!this.splitLayout.enabled || this.isPaneFocused)
                ? this.getPalette().textPrimary
                : this.getPalette().textSecondary)
              : this.getPalette().textSecondary
          )
          .fontWeight(
            this.isTabActive()
              ? FontWeight.Medium
              : FontWeight.Normal
          )
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .constraintSize({ maxWidth: 180 })
      }
      .height('100%')
      .onClick(() => {
        this.getStore().activateTabInPane(this.relPath, this.paneId);
      })

      Button() {
        SymbolGlyph($r('sys.symbol.xmark'))
          .fontSize(11)
          .fontColor([this.getPalette().textMuted])
      }
      .type(ButtonType.Normal)
      .width(24)
      .height(24)
      .padding(0)
      .backgroundColor(Color.Transparent)
      .borderRadius(4)
      .onClick(() => {
        this.getStore().closeTabInPane(this.relPath, this.paneId);
      })
    }
    .height('100%')
    .padding({ left: 10, right: 6 })
    .backgroundColor(
      this.isTabActive()
        ? this.getPalette().bgCanvas
        : this.getPalette().bgRailAndTabbar
    )
    .border({
      width: {
        top: this.isTabActive() ? 2 : 0,
        right: 1
      },
      color: {
        top: (!this.splitLayout.enabled || this.isPaneFocused)
          ? this.getPalette().accentPrimary
          : this.getPalette().borderSubtle,
        right: this.getPalette().borderSubtle
      }
    })
    .animation(LOCAL_COLOR_ANIM)
    .transition(createTabItemTransition())
    .bindContextMenu(this.buildTabContextMenu(), ResponseType.LongPress)
  }
}

@Component
export struct TabBarView {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_SPLIT_LAYOUT) splitLayout: SplitPaneLayoutState = {
    supported: false,
    enabled: false,
    activePaneId: 0,
    splitRatio: 0.5,
    sidebarWidthVp: 260,
    lastFocusedMdRelPath: ''
  };
  @StorageLink(UI_KEY_PANE0_TABS) pane0Tabs: Array<TabViewState> = [];
  @StorageLink(UI_KEY_PANE0_ACTIVE_TAB_PATH) pane0ActiveTabRelPath: string = '';
  @StorageLink(UI_KEY_PANE1_TABS) pane1Tabs: Array<TabViewState> = [];
  @StorageLink(UI_KEY_PANE1_ACTIVE_TAB_PATH) pane1ActiveTabRelPath: string = '';
  @Prop paneId: number = 0;
  @Prop showOpenedTabsButton: boolean = true;

  private tabScroller: Scroller = new Scroller();

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private getPaneTabs(): Array<TabViewState> {
    return this.paneId === 1 ? this.pane1Tabs : this.pane0Tabs;
  }

  private getPaneActiveTabPath(): string {
    return this.paneId === 1 ? this.pane1ActiveTabRelPath : this.pane0ActiveTabRelPath;
  }

  private isPaneFocused(): boolean {
    return !this.splitLayout.enabled || this.splitLayout.activePaneId === this.paneId;
  }

  @Builder
  private buildOpenedTabsDropdown() {
    Menu() {
      ForEach(this.getPaneTabs(), (tab: TabViewState) => {
        MenuItem({
          content:
            tab.relPath === this.getPaneActiveTabPath()
              ? `✓ ${tab.disambiguatedTitle} (${tab.relPath})`
              : `${tab.disambiguatedTitle} (${tab.relPath})`
        })
          .onClick(() => {
            this.getStore().activateTabInPane(tab.relPath, this.paneId);
          })
      }, (tab: TabViewState) => `drop:${this.paneId}:${tab.relPath}:${tab.disambiguatedTitle}:${tab.relPath === this.getPaneActiveTabPath()}`)

      if (this.getPaneActiveTabPath().length > 0) {
        MenuItem({ content: '关闭当前标签页' })
          .onClick(() => {
            this.getStore().closeTabInPane(this.getPaneActiveTabPath(), this.paneId);
          })
        MenuItem({ content: '关闭其他标签页' })
          .onClick(() => {
            this.getStore().closeOtherTabsInPane(this.getPaneActiveTabPath(), this.paneId);
          })
        MenuItem({ content: '关闭全部标签页' })
          .onClick(() => {
            this.getStore().closeAllTabsInPane(this.paneId);
          })
      }
    }
  }

  build() {
    Row() {
      // Subtle active-pane indicator badge when split-pane mode is active
      if (this.splitLayout.enabled) {
        Row({ space: 4 }) {
          Column()
            .width(6)
            .height(6)
            .borderRadius(3)
            .backgroundColor(
              this.isPaneFocused()
                ? this.getPalette().accentPrimary
                : this.getPalette().textMuted
            )
          Text(`${this.paneId + 1}`)
            .fontSize(10)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              this.isPaneFocused()
                ? this.getPalette().accentText
                : this.getPalette().textMuted
            )
        }
        .height(22)
        .padding({ left: 7, right: 7 })
        .margin({ left: 6, right: 4 })
        .borderRadius(11)
        .backgroundColor(
          this.isPaneFocused()
            ? this.getPalette().accentPrimarySubtle
            : this.getPalette().bgCard
        )
        .border({
          width: 1,
          color: this.isPaneFocused()
            ? this.getPalette().accentPrimary
            : this.getPalette().borderSubtle
        })
        .animation(LOCAL_COLOR_ANIM)
        .onClick(() => {
          this.getStore().setActivePane(this.paneId);
        })
      }

      if (this.getPaneTabs().length === 0) {
        if (this.paneId === 1) {
          Row({ space: 8 }) {
            Text('分栏 2（点击左侧文件在此打开）')
              .fontSize(12)
              .fontColor(this.getPalette().textMuted)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
              .padding({ left: 4 })

            Button('关闭分栏')
              .type(ButtonType.Normal)
              .height(24)
              .fontSize(11)
              .padding({ left: 8, right: 8 })
              .margin({ right: 8 })
              .backgroundColor(this.getPalette().bgCard)
              .fontColor(this.getPalette().textSecondary)
              .border({ width: 1, color: this.getPalette().borderSubtle, radius: 5 })
              .onClick(() => {
                this.getStore().toggleSplitPane();
              })
          }
          .layoutWeight(1)
          .height('100%')
          .alignItems(VerticalAlign.Center)
          .onClick(() => {
            this.getStore().setActivePane(1);
          })
        } else {
          Row() {
            Text('未打开文件标签')
              .fontSize(12)
              .fontColor(this.getPalette().textMuted)
              .padding({ left: this.splitLayout.enabled ? 4 : 12 })
          }
          .layoutWeight(1)
          .height('100%')
          .alignItems(VerticalAlign.Center)
          .onClick(() => {
            if (this.splitLayout.enabled) {
              this.getStore().setActivePane(0);
            }
          })
        }
      } else {
        Scroll(this.tabScroller) {
          Row() {
            ForEach(this.getPaneTabs(), (tab: TabViewState) => {
              TabBarItemView({
                paneId: this.paneId,
                isPaneFocused: this.isPaneFocused(),
                relPath: tab.relPath,
                initialTitle: tab.disambiguatedTitle
              })
            }, (tab: TabViewState) => `${this.paneId}:${tab.relPath}`)
          }
          .height('100%')
          .justifyContent(FlexAlign.Start)
        }
        .scrollable(ScrollDirection.Horizontal)
        .scrollBar(BarState.Off)
        .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
        .align(Alignment.Start)
        .layoutWeight(1)
        .height('100%')

        // Fixed right dropdown [▾ 已打开标签 (N)] — hidden in split mode so toolbar renders ONE unified menu
        if (this.showOpenedTabsButton && this.getPaneTabs().length > 0) {
          Button(`▾ 已打开标签 (${this.getPaneTabs().length})`)
            .type(ButtonType.Normal)
            .height('100%')
            .fontSize(11)
            .padding({ left: 10, right: 10 })
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .fontColor(this.getPalette().textSecondary)
            .border({ width: { left: 1 }, color: this.getPalette().borderSubtle })
            .bindMenu(this.buildOpenedTabsDropdown())
        }
      }
    }
    .width('100%')
    .height(36)
    .alignItems(VerticalAlign.Center)
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }
}
