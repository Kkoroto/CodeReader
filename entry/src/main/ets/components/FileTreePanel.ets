import { FileTreeNode, FlattenedTreeRow, ProjectDescriptor } from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_ACTIVE_TAB_PATH,
  UI_KEY_SAFE_BOTTOM_VP,
  UI_KEY_TREE_HIGHLIGHT_PATH,
  UI_KEY_TREE_LOADING,
  UI_KEY_TREE_ROWS,
  WORKSPACE_REVISION_KEY,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  LOCAL_STATE_ANIM,
  createTreeRowExpandTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

@Component
struct FileTreeRowView {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_ACTIVE_TAB_PATH) activeTabRelPath: string = '';
  @StorageLink(UI_KEY_TREE_HIGHLIGHT_PATH) treeHighlightPath: string = '';
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('syncRowState') storeRevision: number = 0;
  @Prop node: FileTreeNode;
  @Prop isTouchCompact: boolean = false;
  @State expanded: boolean = false;
  @State loading: boolean = false;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.syncRowState();
  }

  syncRowState(): void {
    if (!this.node.isDir) {
      return;
    }
    const store: WorkspaceStore = this.getStore();
    const nextExpanded: boolean = store.isTreeNodeExpanded(this.node.relPath);
    const nextLoading: boolean = store.isTreeNodeLoading(this.node.relPath);
    if (nextExpanded !== this.expanded) {
      this.expanded = nextExpanded;
    }
    if (nextLoading !== this.loading) {
      this.loading = nextLoading;
    }
  }

  build() {
    Row({ space: 4 }) {
      // Depth indent guide spacer
      if (this.node.depth > 0) {
        Row()
          .width(this.node.depth * 14)
          .height('100%')
          .border({ width: { right: 1 }, color: this.getPalette().borderSubtle })
      }

      if (this.node.isDir) {
        SymbolGlyph($r('sys.symbol.chevron_right'))
          .fontSize(12)
          .fontColor([this.getPalette().textMuted])
          .width(14)
          .rotate({ angle: this.expanded ? 90 : 0 })
          .animation(LOCAL_STATE_ANIM)

        SymbolGlyph(this.expanded ? $r('sys.symbol.folder_fill') : $r('sys.symbol.folder'))
          .fontSize(14)
          .fontColor([this.getPalette().accentText])
          .width(16)
      } else {
        Blank().width(14)
        SymbolGlyph($r('sys.symbol.doc_plaintext'))
          .fontSize(14)
          .fontColor([this.getPalette().textSecondary])
          .width(16)
      }

      Text(this.node.name)
        .fontSize(this.isTouchCompact ? 13 : 12)
        .fontColor(
          !this.node.isDir && this.activeTabRelPath === this.node.relPath
            ? this.getPalette().textPrimary
            : this.getPalette().textSecondary
        )
        .fontWeight(
          !this.node.isDir && this.activeTabRelPath === this.node.relPath
            ? FontWeight.Bold
            : FontWeight.Normal
        )
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .layoutWeight(1)

      if (this.node.isSymlink) {
        Text('LNK')
          .fontSize(9)
          .fontColor(this.getPalette().textMuted)
          .padding({ left: 3, right: 3 })
          .border({ width: 1, color: this.getPalette().borderSubtle, radius: 3 })
      }
      if (this.loading) {
        Text('...')
          .fontSize(11)
          .fontColor(this.getPalette().textMuted)
      }
    }
    .width('100%')
    .height(this.isTouchCompact ? 38 : 28)
    .padding({ left: 8, right: 8 })
    .backgroundColor(
      !this.node.isDir &&
      (this.activeTabRelPath === this.node.relPath || this.treeHighlightPath === this.node.relPath)
        ? this.getPalette().highlightActiveLine
        : this.getPalette().bgSidebar
    )
    .animation(LOCAL_COLOR_ANIM)
    .onClick(() => {
      if (this.node.isDir) {
        this.getStore().toggleDirectoryNode(this.node);
      } else {
        this.getStore().openFileFromTree(this.node);
      }
    })
  }
}

@Component
export struct FileTreePanel {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('onStoreRevisionChange') storeRevision: number = 0;
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_ACTIVE_TAB_PATH) activeTabRelPath: string = '';
  @StorageLink(UI_KEY_TREE_LOADING) treeLoading: boolean = false;
  @StorageLink(UI_KEY_TREE_ROWS) treeRows: Array<FlattenedTreeRow> = [];
  @StorageLink(UI_KEY_TREE_HIGHLIGHT_PATH) treeHighlightPath: string = '';
  @StorageLink(UI_KEY_SAFE_BOTTOM_VP) safeBottomVp: number = 0;
  @Prop isTouchCompact: boolean = false;
  @Prop showCloseDrawerBtn: boolean = false;

  private treeScroller: Scroller = new Scroller();

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  onStoreRevisionChange(): void {
    const store: WorkspaceStore = this.getStore();
    if (store.treeLocateScrollIndex >= 0) {
      const idx: number = store.treeLocateScrollIndex;
      store.treeLocateScrollIndex = -1;
      this.treeScroller.scrollToIndex(idx, true, ScrollAlign.CENTER);
    }
  }

  build() {
    Column() {
      // Panel Header (36vp)
      Row({ space: 6 }) {
        Text(
          this.activeProject !== null
            ? this.activeProject.displayName
            : '项目文件树'
        )
          .fontSize(12)
          .fontWeight(FontWeight.Bold)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)

        Button() {
          SymbolGlyph($r('sys.symbol.chevron_down_2_viewfinder'))
            .fontSize(15)
            .fontColor([this.getPalette().textSecondary])
        }
        .type(ButtonType.Normal)
        .width(30)
        .height(30)
        .backgroundColor(Color.Transparent)
        .borderRadius(4)
        .enabled(this.activeTabRelPath.length > 0)
        .onClick(() => {
          this.getStore().locateActiveFileInTree();
        })

        Button() {
          SymbolGlyph($r('sys.symbol.list_bullet'))
            .fontSize(15)
            .fontColor([this.getPalette().textSecondary])
        }
        .type(ButtonType.Normal)
        .width(30)
        .height(30)
        .backgroundColor(Color.Transparent)
        .borderRadius(4)
        .onClick(() => {
          this.getStore().collapseAllTreeNodes();
        })

        if (this.showCloseDrawerBtn) {
          Button() {
            SymbolGlyph($r('sys.symbol.xmark'))
              .fontSize(14)
              .fontColor([this.getPalette().textSecondary])
          }
          .type(ButtonType.Normal)
          .width(30)
          .height(30)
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

      // Zero-Exclusion Subheader Note
      Row() {
        Text('零排除完整目录（按需懒加载）')
          .fontSize(10)
          .fontColor(this.getPalette().textMuted)
      }
      .width('100%')
      .padding({ left: 10, right: 10, top: 4, bottom: 4 })

      if (this.treeLoading && this.treeRows.length === 0) {
        Column() {
          Text('正在加载目录...')
            .fontSize(12)
            .fontColor(this.getPalette().textSecondary)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
      } else {
        List({ scroller: this.treeScroller }) {
          ForEach(this.treeRows, (row: FlattenedTreeRow) => {
            ListItem() {
              FileTreeRowView({
                node: row.node,
                isTouchCompact: this.isTouchCompact
              })
            }
            .transition(
              row.node.depth > 0 ? createTreeRowExpandTransition() : TransitionEffect.IDENTITY
            )
          }, (row: FlattenedTreeRow) => row.key)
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
