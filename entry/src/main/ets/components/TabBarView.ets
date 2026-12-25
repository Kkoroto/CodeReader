import { TabViewState } from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_TAB_PATH,
  UI_KEY_TABS,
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
  @StorageLink(UI_KEY_ACTIVE_TAB_PATH) activeTabRelPath: string = '';
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('syncDisplayTitle') storeRevision: number = 0;
  @Prop relPath: string = '';
  @Prop initialTitle: string = '';
  @State displayTitle: string = '';

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.displayTitle = this.initialTitle;
    this.syncDisplayTitle();
  }

  syncDisplayTitle(): void {
    const latest: string = this.getStore().getTabDisambiguatedTitle(this.relPath);
    if (latest.length > 0 && latest !== this.displayTitle) {
      this.displayTitle = latest;
    }
  }

  @Builder
  private buildTabContextMenu() {
    Menu() {
      MenuItem({ content: '关闭当前标签页' })
        .onClick(() => {
          this.getStore().closeTab(this.relPath);
        })
      MenuItem({ content: '关闭其他标签页' })
        .onClick(() => {
          this.getStore().closeOtherTabs(this.relPath);
        })
      MenuItem({ content: '关闭全部标签页' })
        .onClick(() => {
          this.getStore().closeAllTabs();
        })
    }
  }

  build() {
    Row({ space: 4 }) {
      Row({ space: 6 }) {
        SymbolGlyph($r('sys.symbol.doc_plaintext'))
          .fontSize(13)
          .fontColor([
            this.relPath === this.activeTabRelPath
              ? this.getPalette().accentPrimary
              : this.getPalette().textMuted
          ])

        Text(this.displayTitle.length > 0 ? this.displayTitle : this.initialTitle)
          .fontSize(12)
          .fontColor(
            this.relPath === this.activeTabRelPath
              ? this.getPalette().textPrimary
              : this.getPalette().textSecondary
          )
          .fontWeight(
            this.relPath === this.activeTabRelPath
              ? FontWeight.Medium
              : FontWeight.Normal
          )
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .constraintSize({ maxWidth: 180 })
      }
      .height('100%')
      .onClick(() => {
        this.getStore().activateTab(this.relPath);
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
        this.getStore().closeTab(this.relPath);
      })
    }
    .height('100%')
    .padding({ left: 10, right: 6 })
    .backgroundColor(
      this.relPath === this.activeTabRelPath
        ? this.getPalette().bgCanvas
        : this.getPalette().bgRailAndTabbar
    )
    .border({
      width: {
        top: this.relPath === this.activeTabRelPath ? 2 : 0,
        right: 1
      },
      color: {
        top: this.getPalette().accentPrimary,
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
  @StorageLink(UI_KEY_TABS) tabs: Array<TabViewState> = [];
  @StorageLink(UI_KEY_ACTIVE_TAB_PATH) activeTabRelPath: string = '';

  private tabScroller: Scroller = new Scroller();

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  @Builder
  private buildOpenedTabsDropdown() {
    Menu() {
      ForEach(this.tabs, (tab: TabViewState) => {
        MenuItem({
          content:
            tab.relPath === this.activeTabRelPath
              ? `✓ ${tab.disambiguatedTitle} (${tab.relPath})`
              : `${tab.disambiguatedTitle} (${tab.relPath})`
        })
          .onClick(() => {
            this.getStore().activateTab(tab.relPath);
          })
      }, (tab: TabViewState) => `drop:${tab.relPath}:${tab.disambiguatedTitle}`)

      if (this.activeTabRelPath.length > 0) {
        MenuItem({ content: '关闭当前标签页' })
          .onClick(() => {
            this.getStore().closeTab(this.activeTabRelPath);
          })
        MenuItem({ content: '关闭其他标签页' })
          .onClick(() => {
            this.getStore().closeOtherTabs(this.activeTabRelPath);
          })
        MenuItem({ content: '关闭全部标签页' })
          .onClick(() => {
            this.getStore().closeAllTabs();
          })
      }
    }
  }

  build() {
    Row() {
      if (this.tabs.length === 0) {
        Row() {
          Text('未打开文件标签')
            .fontSize(12)
            .fontColor(this.getPalette().textMuted)
            .padding({ left: 12 })
        }
        .layoutWeight(1)
        .height('100%')
      } else {
        Scroll(this.tabScroller) {
          Row() {
            ForEach(this.tabs, (tab: TabViewState) => {
              TabBarItemView({
                relPath: tab.relPath,
                initialTitle: tab.disambiguatedTitle
              })
            }, (tab: TabViewState) => tab.relPath)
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

        // Fixed right dropdown [▾ 已打开标签 (N)]
        Button(`▾ 已打开标签 (${this.tabs.length})`)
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
    .width('100%')
    .height(36)
    .backgroundColor(this.getPalette().bgRailAndTabbar)
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
  }
}
