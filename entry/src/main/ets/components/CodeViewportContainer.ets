import { KeyCode } from '@ohos.multimodalInput.keyCode';
import {
  DocumentMetaModel,
  InFileSearchState,
  ProjectDescriptor,
  SingleFileBannerState,
  SplitPaneLayoutState,
  TabViewState,
  ViewportContextMenuState,
  WorkspaceMode,
  formatByteSize
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_DOC_META,
  UI_KEY_ACTIVE_IS_DATA_FORMAT,
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_CONTEXT_MENU,
  UI_KEY_IN_FILE_SEARCH,
  UI_KEY_MODE,
  UI_KEY_PANE0_ACTIVE_DOC_META,
  UI_KEY_PANE0_ACTIVE_IS_DATA_FORMAT,
  UI_KEY_PANE0_ACTIVE_TAB,
  UI_KEY_PANE0_ACTIVE_TAB_PATH,
  UI_KEY_PANE1_ACTIVE_DOC_META,
  UI_KEY_PANE1_ACTIVE_IS_DATA_FORMAT,
  UI_KEY_PANE1_ACTIVE_TAB,
  UI_KEY_PANE1_ACTIVE_TAB_PATH,
  UI_KEY_SINGLE_FILE_BANNER,
  UI_KEY_SPLIT_LAYOUT,
  WORKSPACE_REVISION_KEY,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  DURATION_LOCAL_MS,
  DURATION_LOCAL_OPACITY_MS,
  createPopoverMenuTransition,
  createSearchBarTransition,
  createTopBannerTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';
import { InFileSearchBar } from './InFileSearchBar';

/**
 * M2 Hardware-accelerated read-only code viewport (XComponent SURFACE + C++ OH_Drawing + VSync).
 * Strictly zero TextInput/TextArea/RichEditor mounted for the code area -> 0 IME popups.
 */
@Component
export struct CodeViewportContainer {
  @Prop paneId: number = 0;
  @StorageLink(THEME_COLOR_MODE_KEY) @Watch('onThemeChanged') colorMode: number = 0;
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('onStoreChanged') storeRevision: number = 0;
  @StorageLink(UI_KEY_MODE) mode: WorkspaceMode = 'WELCOME_IDLE';
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_SINGLE_FILE_BANNER) singleFileBanner: SingleFileBannerState | null = null;
  @StorageLink(UI_KEY_ACTIVE_DOC_META) activeDocMeta: DocumentMetaModel | null = null;
  @StorageLink(UI_KEY_ACTIVE_IS_DATA_FORMAT) activeIsDataFormat: boolean = false;
  @StorageLink(UI_KEY_SPLIT_LAYOUT) splitLayout: SplitPaneLayoutState = {
    supported: false,
    enabled: false,
    activePaneId: 0,
    splitRatio: 0.5,
    sidebarWidthVp: 260,
    lastFocusedMdRelPath: ''
  };
  @StorageLink(UI_KEY_PANE0_ACTIVE_TAB) pane0ActiveTab: TabViewState | null = null;
  @StorageLink(UI_KEY_PANE0_ACTIVE_TAB_PATH) pane0ActiveTabRelPath: string = '';
  @StorageLink(UI_KEY_PANE0_ACTIVE_DOC_META) pane0ActiveDocMeta: DocumentMetaModel | null = null;
  @StorageLink(UI_KEY_PANE0_ACTIVE_IS_DATA_FORMAT) pane0ActiveIsDataFormat: boolean = false;
  @StorageLink(UI_KEY_PANE1_ACTIVE_TAB) pane1ActiveTab: TabViewState | null = null;
  @StorageLink(UI_KEY_PANE1_ACTIVE_TAB_PATH) pane1ActiveTabRelPath: string = '';
  @StorageLink(UI_KEY_PANE1_ACTIVE_DOC_META) pane1ActiveDocMeta: DocumentMetaModel | null = null;
  @StorageLink(UI_KEY_PANE1_ACTIVE_IS_DATA_FORMAT) pane1ActiveIsDataFormat: boolean = false;
  @StorageLink(UI_KEY_IN_FILE_SEARCH) inFileSearch: InFileSearchState = {
    visible: false,
    query: '',
    caseSensitive: true,
    totalMatches: 0,
    activeMatchIndex: 0
  };
  @StorageLink(UI_KEY_CONTEXT_MENU) contextMenu: ViewportContextMenuState = {
    visible: false,
    paneId: 0,
    xVp: 0,
    yVp: 0,
    line: 0,
    col: 0,
    token: '',
    selectedText: '',
    hasDragSelection: false
  };

  @State canvasWidthVp: number = 640;
  @State canvasHeightVp: number = 480;
  private surfaceToken: number = 0;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private isThisPaneFocused(): boolean {
    return !this.splitLayout.enabled || this.splitLayout.activePaneId === this.paneId;
  }

  private getPaneTab(): TabViewState | null {
    return this.paneId === 1 ? this.pane1ActiveTab : this.pane0ActiveTab;
  }

  private getPaneTabRelPath(): string {
    return this.paneId === 1 ? this.pane1ActiveTabRelPath : this.pane0ActiveTabRelPath;
  }

  private getPaneDocMeta(): DocumentMetaModel | null {
    if (this.mode === 'SINGLE_FILE_MODAL' && this.paneId === 0) {
      return this.activeDocMeta;
    }
    return this.paneId === 1 ? this.pane1ActiveDocMeta : this.pane0ActiveDocMeta;
  }

  private getPaneIsDataFormat(): boolean {
    if (this.mode === 'SINGLE_FILE_MODAL' && this.paneId === 0) {
      return this.activeIsDataFormat;
    }
    return this.paneId === 1 ? this.pane1ActiveIsDataFormat : this.pane0ActiveIsDataFormat;
  }

  aboutToAppear(): void {
    if (this.surfaceToken === 0) {
      this.surfaceToken = this.getStore().allocateSurfaceToken();
    }
    this.getStore().syncViewportToNative(this.paneId);
  }

  onStoreChanged(): void {
    this.getStore().syncViewportToNative(this.paneId);
  }

  onThemeChanged(): void {
    this.getStore().syncViewportToNative(this.paneId);
  }

  private isAxisCtrlPressed(event: AxisEvent): boolean {
    if (event.getModifierKeyState !== undefined) {
      try {
        return event.getModifierKeyState(['Ctrl']);
      } catch (_e) {
        return false;
      }
    }
    return false;
  }

  private isKeyCtrlPressed(event: KeyEvent): boolean {
    if (event.getModifierKeyState !== undefined) {
      try {
        return event.getModifierKeyState(['Ctrl']);
      } catch (_e) {
        return false;
      }
    }
    return false;
  }

  private isKeyShiftPressed(event: KeyEvent): boolean {
    if (event.getModifierKeyState !== undefined) {
      try {
        return event.getModifierKeyState(['Shift']);
      } catch (_e) {
        return false;
      }
    }
    return false;
  }

  private isKeyAltPressed(event: KeyEvent): boolean {
    if (event.getModifierKeyState !== undefined) {
      try {
        return event.getModifierKeyState(['Alt']);
      } catch (_e) {
        return false;
      }
    }
    return false;
  }

  private clampMenuX(rawXVp: number): number {
    const menuWidthVp: number = 224;
    const maxX: number = Math.max(8, this.canvasWidthVp - menuWidthVp - 8);
    return Math.max(8, Math.min(maxX, rawXVp));
  }

  private clampMenuY(rawYVp: number, isDataFormat: boolean): number {
    const menuHeightVp: number = isDataFormat ? 242 : 198;
    const maxY: number = Math.max(8, this.canvasHeightVp - menuHeightVp - 8);
    return Math.max(8, Math.min(maxY, rawYVp));
  }

  private isSpecialOrErrorDoc(): boolean {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    return meta !== null && (
      !meta.ok ||
      meta.tier === 'BINARY_REJECTED' ||
      meta.tier === 'TIER3_OVERSIZE' ||
      meta.tier === 'NOT_FOUND'
    );
  }

  private getDisplayFileName(): string {
    if (this.mode === 'SINGLE_FILE_MODAL' && this.paneId === 0 && this.singleFileBanner !== null) {
      return this.singleFileBanner.fileName;
    }
    const tab: TabViewState | null = this.getPaneTab();
    return tab !== null ? tab.fileName : '';
  }

  private hasExternalDeleted(): boolean {
    const tab: TabViewState | null = this.getPaneTab();
    return tab !== null && tab.externalDeletedPending;
  }

  private hasExternalModified(): boolean {
    const tab: TabViewState | null = this.getPaneTab();
    return tab !== null && tab.externalModifiedPending;
  }

  private hasEncodingWarning(): boolean {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    return meta !== null && meta.hasEncodingWarning;
  }

  private isLargeLiteTier(): boolean {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    return meta !== null && meta.tier === 'TIER2_LARGE_LITE';
  }

  private isBinaryRejectedTier(): boolean {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    return meta !== null && meta.tier === 'BINARY_REJECTED';
  }

  private isOversizeTier(): boolean {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    return meta !== null && meta.tier === 'TIER3_OVERSIZE';
  }

  private getSpecialFileSizeBytes(): number {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    return meta !== null ? meta.fileSizeBytes : 0;
  }

  private getSpecialFileErrorText(): string {
    const meta: DocumentMetaModel | null = this.getPaneDocMeta();
    if (meta !== null && meta.tier === 'BINARY_REJECTED') {
      return '二进制文件，不支持作为文本代码显示';
    }
    if (meta !== null && meta.tier === 'TIER3_OVERSIZE') {
      return '文件大小超出单文件阅读上限（50 MB），为保护设备内存稳定性已跳过加载';
    }
    if (meta !== null && meta.errorMessage.length > 0) {
      return meta.errorMessage;
    }
    return '无法读取目标文件内容';
  }

  private getContextMenuHeaderText(): string {
    if (this.contextMenu.hasDragSelection && this.contextMenu.selectedText.length > 0) {
      return `已选 ${this.contextMenu.selectedText.length} 字符  (第 ${this.contextMenu.line} 行)`;
    }
    const target: string = this.contextMenu.token.length > 0
      ? this.contextMenu.token
      : this.getDisplayFileName();
    return `${target}  (第 ${this.contextMenu.line} 行, 第 ${this.contextMenu.col + 1} 列)`;
  }

  @Builder
  private buildTopBanners() {
    Column() {
      // External deleted banner (PC/Pad in-place project)
      if (this.hasExternalDeleted()) {
        Row({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(15)
            .fontColor([this.getPalette().bannerDangerText])
          Text('原文件已在外部被删除或移动（当前保留内存只读快照）')
            .fontSize(12)
            .fontColor(this.getPalette().bannerDangerText)
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: 12, right: 12, top: 8, bottom: 8 })
        .backgroundColor(this.getPalette().bannerDangerBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerDangerBorder })
        .transition(createTopBannerTransition())
      } else if (this.hasExternalModified()) {
        // External modified banner (PC/Pad in-place project)
        Row({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(15)
            .fontColor([this.getPalette().bannerWarnText])
          Text('此文件已在软件外部发生修改')
            .fontSize(12)
            .fontColor(this.getPalette().bannerWarnText)
            .layoutWeight(1)

          Button('重新加载')
            .height(26)
            .fontSize(11)
            .backgroundColor(this.getPalette().accentPrimary)
            .fontColor('#FFFFFF')
            .onClick(() => {
              this.getStore().reloadActiveTabAfterExternalChange(this.paneId);
            })

          Button('暂不处理')
            .height(26)
            .fontSize(11)
            .backgroundColor(this.getPalette().bgCard)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().dismissExternalModifiedBanner(this.paneId);
            })
        }
        .width('100%')
        .padding({ left: 12, right: 10, top: 6, bottom: 6 })
        .backgroundColor(this.getPalette().bannerWarnBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
        .transition(createTopBannerTransition())
      }

      // Encoding U+FFFD warning banner
      if (this.hasEncodingWarning()) {
        Row({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.warning'))
            .fontSize(14)
            .fontColor([this.getPalette().bannerWarnText])
          Text(
            '此文件包含无法按 UTF-8 / UTF-16 正常解码的字符（已用 \uFFFD 替换），可能采用了不受支持的文本编码，已跳过语义索引。'
          )
            .fontSize(11)
            .fontColor(this.getPalette().bannerWarnText)
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: 12, right: 12, top: 6, bottom: 6 })
        .backgroundColor(this.getPalette().bannerWarnBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
        .transition(createTopBannerTransition())
      }

      // Tier 2 large file lite mode banner (5~50 MB or > 10,000-char line)
      if (this.isLargeLiteTier()) {
        Row({ space: 8 }) {
          SymbolGlyph($r('sys.symbol.doc_text'))
            .fontSize(14)
            .fontColor([this.getPalette().bannerInfoText])
          Text(
            '当前文件体积较大（> 5 MB）或含超长单行（> 10,000 字符），已启用精简阅读模式以保障流畅滚动（跳过语法大纲与语义索引）。'
          )
            .fontSize(11)
            .fontColor(this.getPalette().bannerInfoText)
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: 12, right: 12, top: 6, bottom: 6 })
        .backgroundColor(this.getPalette().bannerInfoBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerInfoBorder })
        .transition(createTopBannerTransition())
      }
    }
    .width('100%')
  }

  @Builder
  private buildSpecialFilePage() {
    Column({ space: 12 }) {
      SymbolGlyph(
        this.isBinaryRejectedTier()
          ? $r('sys.symbol.doc_zipper')
          : $r('sys.symbol.warning')
      )
        .fontSize(40)
        .fontColor([
          this.isOversizeTier()
            ? this.getPalette().bannerWarnText
            : this.getPalette().textSecondary
        ])

      Text(this.getDisplayFileName().length > 0 ? this.getDisplayFileName() : '未命名文件')
        .fontSize(16)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.getPalette().textPrimary)

      Text(`文件体积：${formatByteSize(this.getSpecialFileSizeBytes())}`)
        .fontSize(12)
        .fontColor(this.getPalette().textMuted)

      Text(this.getSpecialFileErrorText())
        .fontSize(13)
        .fontColor(this.getPalette().textSecondary)
        .textAlign(TextAlign.Center)
        .constraintSize({ maxWidth: 420 })
        .lineHeight(20)
    }
    .width('100%')
    .layoutWeight(1)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .padding(24)
    .backgroundColor(this.getPalette().bgCanvas)
    .onClick(() => {
      if (this.splitLayout.enabled) {
        this.getStore().setActivePane(this.paneId);
      }
    })
  }

  @Builder
  private buildEmptyProjectPrompt() {
    Column({ space: 10 }) {
      SymbolGlyph($r('sys.symbol.doc_plaintext'))
        .fontSize(36)
        .fontColor([this.getPalette().textMuted])
      Text(
        this.activeProject !== null
          ? `已打开只读项目「${this.activeProject.displayName}」`
          : '未打开文件'
      )
        .fontSize(15)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().textPrimary)
      Text('请从左侧文件树选择任意源码文件开始只读阅读（全程 0 次唤起软键盘）。')
        .fontSize(12)
        .fontColor(this.getPalette().textSecondary)
        .textAlign(TextAlign.Center)
    }
    .width('100%')
    .layoutWeight(1)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .padding(24)
    .backgroundColor(this.getPalette().bgCanvas)
    .onClick(() => {
      if (this.splitLayout.enabled) {
        this.getStore().setActivePane(0);
      }
    })
  }

  @Builder
  private buildEmptySecondaryPanePrompt() {
    Column({ space: 12 }) {
      SymbolGlyph($r('sys.symbol.rectangle_grid_2x1'))
        .fontSize(36)
        .fontColor([
          this.isThisPaneFocused()
            ? this.getPalette().accentText
            : this.getPalette().textMuted
        ])
      Text('分栏 2 就绪')
        .fontSize(15)
        .fontWeight(FontWeight.Medium)
        .fontColor(this.getPalette().textPrimary)
      Text('点击左侧文件树任意源码即可在此分栏对照阅读')
        .fontSize(12)
        .fontColor(this.getPalette().textSecondary)
        .textAlign(TextAlign.Center)
      Button('关闭分栏')
        .type(ButtonType.Normal)
        .height(32)
        .fontSize(12)
        .padding({ left: 14, right: 14 })
        .backgroundColor(this.getPalette().bgCard)
        .fontColor(this.getPalette().textPrimary)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
        .onClick(() => {
          this.getStore().toggleSplitPane();
        })
    }
    .width('100%')
    .layoutWeight(1)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .padding(24)
    .backgroundColor(this.getPalette().bgCanvas)
    .onClick(() => {
      this.getStore().setActivePane(1);
    })
  }

  @Builder
  private buildContextMenuItem(
    label: string,
    disableForDataFormat: boolean,
    onAction: () => void
  ) {
    Button() {
      Text(label)
        .fontSize(13)
        .fontColor(
          !(disableForDataFormat && this.getPaneIsDataFormat())
            ? this.getPalette().textPrimary
            : this.getPalette().textMuted
        )
        .width('100%')
        .textAlign(TextAlign.Start)
    }
    .type(ButtonType.Normal)
    .width('100%')
    .height(36)
    .backgroundColor(Color.Transparent)
    .borderRadius(6)
    .padding({ left: 10, right: 10 })
    .enabled(!(disableForDataFormat && this.getPaneIsDataFormat()))
    .opacity(!(disableForDataFormat && this.getPaneIsDataFormat()) ? 1.0 : 0.55)
    .onClick(() => {
      if (!(disableForDataFormat && this.getPaneIsDataFormat())) {
        onAction();
      }
    })
  }

  @Builder
  private buildStrictFourItemContextMenu() {
    Stack({ alignContent: Alignment.TopStart }) {
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor(Color.Transparent)
        .onClick(() => {
          this.getStore().dismissContextMenu();
        })

      Column({ space: 2 }) {
        // Micro-header: dragged selection char count or target token/file + (line, col)
        Row() {
          Text(this.getContextMenuHeaderText())
            .fontSize(11)
            .fontColor(this.getPalette().textSecondary)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .width('100%')
        }
        .width('100%')
        .padding({ left: 10, right: 10, top: 5, bottom: 5 })
        .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

        this.buildContextMenuItem(
          '跳转到定义',
          true,
          () => {
            this.getStore().triggerContextMenuSemanticAction('DEFINITION');
          }
        );
        this.buildContextMenuItem(
          '跳转到实现',
          true,
          () => {
            this.getStore().triggerContextMenuSemanticAction('IMPLEMENTATION');
          }
        );
        this.buildContextMenuItem(
          '查找引用',
          true,
          () => {
            this.getStore().triggerContextMenuSemanticAction('REFERENCES');
          }
        );

        if (this.getPaneIsDataFormat()) {
          Text('数据格式不适用符号定义与引用导航')
            .fontSize(10)
            .fontColor(this.getPalette().textMuted)
            .padding({ left: 10, right: 10, top: 2, bottom: 4 })
            .width('100%')
        }

        Row()
          .width('100%')
          .height(1)
          .backgroundColor(this.getPalette().borderSubtle)
          .margin({ top: 2, bottom: 2 })

        this.buildContextMenuItem(
          this.contextMenu.hasDragSelection ? '复制选中文本' : '复制',
          false,
          () => {
            this.getStore().copyFromContextMenu();
          }
        );
      }
      .width(224)
      .padding(4)
      .backgroundColor(this.getPalette().bgOverlayMenu)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
      .shadow({ radius: 14, color: '#33000000', offsetY: 4 })
      .position({
        x: this.clampMenuX(this.contextMenu.xVp),
        y: this.clampMenuY(this.contextMenu.yVp, this.getPaneIsDataFormat())
      })
      .transition(createPopoverMenuTransition())
    }
    .width('100%')
    .height('100%')
    .transition(TransitionEffect.IDENTITY.animation({ duration: DURATION_LOCAL_MS }))
  }

  @Builder
  private buildDocumentContent() {
    Column() {
      this.buildTopBanners();

      Stack({ alignContent: Alignment.TopEnd }) {
        // Non-input focusable wrapper around XComponent (0 IME popups)
        Stack() {
          XComponent({
            id: this.paneId === 1 ? 'cr_code_surface_1' : 'cr_code_surface',
            type: XComponentType.SURFACE,
            libraryname: 'codereader'
          })
            .width('100%')
            .height('100%')
            .onLoad(() => {
              if (this.surfaceToken === 0) {
                this.surfaceToken = this.getStore().allocateSurfaceToken();
              }
              this.getStore().onViewportSurfaceReady(this.paneId, this.surfaceToken);
            })
            .onDestroy(() => {
              this.getStore().onViewportSurfaceDestroyed(this.paneId, this.surfaceToken);
            })
        }
        .width('100%')
        .height('100%')
        .focusable(true)
        .defaultFocus(this.paneId === 0)
        .focusOnTouch(true)
        .onFocus(() => {
          if (this.splitLayout.enabled && this.splitLayout.activePaneId !== this.paneId) {
            this.getStore().setActivePane(this.paneId);
          }
        })
        .onAxisEvent((event: AxisEvent) => {
          const dyVp: number = event.getVerticalAxisValue();
          const dxVp: number = event.getHorizontalAxisValue();
          if (dxVp === 0 && dyVp === 0) {
            return;
          }
          if (this.isAxisCtrlPressed(event)) {
            if (dyVp < 0) {
              this.getStore().adjustFontSize(1);
            } else if (dyVp > 0) {
              this.getStore().adjustFontSize(-1);
            }
          } else {
            this.getStore().scrollViewportFromWheel(dxVp, dyVp, this.paneId);
          }
        })
        .onKeyEvent((event: KeyEvent): boolean => {
          if (event.type !== KeyType.Down) {
            return true;
          }
          if (this.splitLayout.enabled && this.splitLayout.activePaneId !== this.paneId) {
            this.getStore().setActivePane(this.paneId);
          }
          const ctrlHeld: boolean = this.isKeyCtrlPressed(event);
          const shiftHeld: boolean = this.isKeyShiftPressed(event);
          const altHeld: boolean = this.isKeyAltPressed(event);
          if (altHeld && event.keyCode === KeyCode.KEYCODE_DPAD_LEFT) {
            this.getStore().goBackHistory();
            return true;
          }
          if (altHeld && event.keyCode === KeyCode.KEYCODE_DPAD_RIGHT) {
            this.getStore().goForwardHistory();
            return true;
          }
          if (ctrlHeld && shiftHeld && event.keyCode === KeyCode.KEYCODE_F) {
            this.getStore().openProjectSearchSidebar();
            return true;
          }
          if (ctrlHeld && event.keyCode === KeyCode.KEYCODE_F) {
            this.getStore().openInFileSearch();
            return true;
          }
          if (ctrlHeld && event.keyCode === KeyCode.KEYCODE_G) {
            this.getStore().openGotoLineDialog();
            return true;
          }
          if (ctrlHeld && event.keyCode === KeyCode.KEYCODE_C) {
            this.getStore().copyActiveViewportSelection(this.paneId);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_ESCAPE) {
            this.getStore().handleEscapeShortcut();
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_PAGE_UP) {
            this.getStore().scrollViewportByPage(-1, this.canvasHeightVp, this.paneId);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_PAGE_DOWN) {
            this.getStore().scrollViewportByPage(1, this.canvasHeightVp, this.paneId);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_DPAD_UP) {
            this.getStore().scrollViewportByLines(-3, this.paneId);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_DPAD_DOWN) {
            this.getStore().scrollViewportByLines(3, this.paneId);
            return true;
          }
          // Read-only: silently consume typing/editing keys (0 edits, 0 IME)
          return true;
        })

        // Keep XComponent mounted during brief loading state when switching tabs
        if (this.getPaneDocMeta() === null) {
          Column() {
            Text('正在只读加载文件...')
              .fontSize(13)
              .fontColor(this.getPalette().textSecondary)
          }
          .width('100%')
          .height('100%')
          .justifyContent(FlexAlign.Center)
          .alignItems(HorizontalAlign.Center)
          .backgroundColor(this.getPalette().bgCanvas)
          .transition(
            TransitionEffect.OPACITY.animation({
              duration: DURATION_LOCAL_OPACITY_MS,
              curve: Curve.Friction
            })
          )
        }

        // Independent Search Entrance #1 (Top-Right Floating In-File Substring Bar — focused pane only)
        if (this.inFileSearch.visible && this.isThisPaneFocused()) {
          InFileSearchBar({ isCompact: this.canvasWidthVp < 600 })
            .margin({ top: 8, right: 12 })
            .transition(createSearchBarTransition())
        }

        // Unified floating Context Menu (handles both single-token & dragged-range selection)
        if (this.contextMenu.visible && this.contextMenu.paneId === this.paneId) {
          this.buildStrictFourItemContextMenu();
        }
      }
      .width('100%')
      .layoutWeight(1)
      .onAreaChange((_oldArea: Area, newArea: Area) => {
        const w: number = Number(newArea.width);
        const h: number = Number(newArea.height);
        if (w > 0 && Math.abs(w - this.canvasWidthVp) > 1) {
          this.canvasWidthVp = w;
        }
        if (h > 0 && Math.abs(h - this.canvasHeightVp) > 1) {
          this.canvasHeightVp = h;
        }
      })
    }
    .width('100%')
    .layoutWeight(1)
  }

  build() {
    Column() {
      if (this.mode !== 'SINGLE_FILE_MODAL' && this.getPaneTabRelPath().length === 0) {
        if (this.paneId === 1) {
          this.buildEmptySecondaryPanePrompt();
        } else {
          this.buildEmptyProjectPrompt();
        }
      } else if (this.paneId === 1 && this.getPaneTab() === null) {
        this.buildEmptySecondaryPanePrompt();
      } else if (this.isSpecialOrErrorDoc()) {
        Column() {
          this.buildTopBanners();
          this.buildSpecialFilePage();
        }
        .width('100%')
        .layoutWeight(1)
      } else {
        this.buildDocumentContent();
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.getPalette().bgCanvas)
  }
}
