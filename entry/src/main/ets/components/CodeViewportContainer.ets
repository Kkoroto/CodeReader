import { KeyCode } from '@ohos.multimodalInput.keyCode';
import {
  DocumentMetaModel,
  InFileSearchState,
  ProjectDescriptor,
  SelectionBubbleState,
  SingleFileBannerState,
  TabViewState,
  ViewportContextMenuState,
  WorkspaceMode,
  formatByteSize
} from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_DOC_META,
  UI_KEY_ACTIVE_IS_DATA_FORMAT,
  UI_KEY_ACTIVE_PROJECT,
  UI_KEY_ACTIVE_TAB,
  UI_KEY_ACTIVE_TAB_PATH,
  UI_KEY_CONTEXT_MENU,
  UI_KEY_IN_FILE_SEARCH,
  UI_KEY_MODE,
  UI_KEY_SELECTION_BUBBLE,
  UI_KEY_SINGLE_FILE_BANNER,
  WORKSPACE_REVISION_KEY,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  DURATION_LOCAL_MS,
  DURATION_LOCAL_OPACITY_MS,
  createFloatingPillTransition,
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
  @StorageLink(THEME_COLOR_MODE_KEY) @Watch('onThemeChanged') colorMode: number = 0;
  @StorageLink(WORKSPACE_REVISION_KEY) @Watch('onStoreChanged') storeRevision: number = 0;
  @StorageLink(UI_KEY_MODE) mode: WorkspaceMode = 'WELCOME_IDLE';
  @StorageLink(UI_KEY_ACTIVE_PROJECT) activeProject: ProjectDescriptor | null = null;
  @StorageLink(UI_KEY_ACTIVE_TAB) activeTab: TabViewState | null = null;
  @StorageLink(UI_KEY_ACTIVE_TAB_PATH) activeTabRelPath: string = '';
  @StorageLink(UI_KEY_SINGLE_FILE_BANNER) singleFileBanner: SingleFileBannerState | null = null;
  @StorageLink(UI_KEY_ACTIVE_DOC_META) activeDocMeta: DocumentMetaModel | null = null;
  @StorageLink(UI_KEY_ACTIVE_IS_DATA_FORMAT) activeIsDataFormat: boolean = false;
  @StorageLink(UI_KEY_IN_FILE_SEARCH) inFileSearch: InFileSearchState = {
    visible: false,
    query: '',
    caseSensitive: true,
    totalMatches: 0,
    activeMatchIndex: 0
  };
  @StorageLink(UI_KEY_CONTEXT_MENU) contextMenu: ViewportContextMenuState = {
    visible: false,
    xVp: 0,
    yVp: 0,
    line: 0,
    col: 0,
    token: '',
    selectedText: ''
  };
  @StorageLink(UI_KEY_SELECTION_BUBBLE) selectionBubble: SelectionBubbleState = {
    visible: false,
    xVp: 0,
    yVp: 0,
    selectedText: ''
  };

  @State canvasWidthVp: number = 640;
  @State canvasHeightVp: number = 480;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  aboutToAppear(): void {
    this.getStore().syncViewportToNative();
  }

  onStoreChanged(): void {
    this.getStore().syncViewportToNative();
  }

  onThemeChanged(): void {
    this.getStore().syncViewportToNative();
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

  private clampBubbleX(rawXVp: number): number {
    const bubbleWidthVp: number = 76;
    const maxX: number = Math.max(8, this.canvasWidthVp - bubbleWidthVp - 8);
    return Math.max(8, Math.min(maxX, rawXVp - 32));
  }

  private clampBubbleY(rawYVp: number): number {
    const bubbleHeightVp: number = 34;
    const maxY: number = Math.max(8, this.canvasHeightVp - bubbleHeightVp - 8);
    const preferredY: number = rawYVp - 44;
    return Math.max(8, Math.min(maxY, preferredY));
  }

  private isSpecialOrErrorDoc(): boolean {
    return this.activeDocMeta !== null && (
      !this.activeDocMeta.ok ||
      this.activeDocMeta.tier === 'BINARY_REJECTED' ||
      this.activeDocMeta.tier === 'TIER3_OVERSIZE' ||
      this.activeDocMeta.tier === 'NOT_FOUND'
    );
  }

  private getDisplayFileName(): string {
    if (this.mode === 'SINGLE_FILE_MODAL' && this.singleFileBanner !== null) {
      return this.singleFileBanner.fileName;
    }
    return this.activeTab !== null ? this.activeTab.fileName : '';
  }

  @Builder
  private buildTopBanners() {
    Column() {
      // External deleted banner (PC/Pad in-place project)
      if (this.activeTab !== null && this.activeTab.externalDeletedPending) {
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
      } else if (this.activeTab !== null && this.activeTab.externalModifiedPending) {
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
              this.getStore().reloadActiveTabAfterExternalChange();
            })

          Button('暂不处理')
            .height(26)
            .fontSize(11)
            .backgroundColor(this.getPalette().bgCard)
            .fontColor(this.getPalette().textPrimary)
            .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
            .onClick(() => {
              this.getStore().dismissExternalModifiedBanner();
            })
        }
        .width('100%')
        .padding({ left: 12, right: 10, top: 6, bottom: 6 })
        .backgroundColor(this.getPalette().bannerWarnBg)
        .border({ width: { bottom: 1 }, color: this.getPalette().bannerWarnBorder })
        .transition(createTopBannerTransition())
      }

      // Encoding U+FFFD warning banner
      if (this.activeDocMeta !== null && this.activeDocMeta.hasEncodingWarning) {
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
      if (this.activeDocMeta !== null && this.activeDocMeta.tier === 'TIER2_LARGE_LITE') {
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
        this.activeDocMeta !== null && this.activeDocMeta.tier === 'BINARY_REJECTED'
          ? $r('sys.symbol.doc_zipper')
          : $r('sys.symbol.warning')
      )
        .fontSize(40)
        .fontColor([
          this.activeDocMeta !== null && this.activeDocMeta.tier === 'TIER3_OVERSIZE'
            ? this.getPalette().bannerWarnText
            : this.getPalette().textSecondary
        ])

      Text(this.getDisplayFileName().length > 0 ? this.getDisplayFileName() : '未命名文件')
        .fontSize(16)
        .fontWeight(FontWeight.Bold)
        .fontColor(this.getPalette().textPrimary)

      Text(
        `文件体积：${formatByteSize(this.activeDocMeta !== null ? this.activeDocMeta.fileSizeBytes : 0)}`
      )
        .fontSize(12)
        .fontColor(this.getPalette().textMuted)

      Text(
        this.activeDocMeta !== null && this.activeDocMeta.tier === 'BINARY_REJECTED'
          ? '二进制文件，不支持作为文本代码显示'
          : this.activeDocMeta !== null && this.activeDocMeta.tier === 'TIER3_OVERSIZE'
            ? '文件大小超出单文件阅读上限（50 MB），为保护设备内存稳定性已跳过加载'
            : (this.activeDocMeta !== null && this.activeDocMeta.errorMessage.length > 0
              ? this.activeDocMeta.errorMessage
              : '无法读取目标文件内容')
      )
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
          !(disableForDataFormat && this.activeIsDataFormat)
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
    .enabled(!(disableForDataFormat && this.activeIsDataFormat))
    .opacity(!(disableForDataFormat && this.activeIsDataFormat) ? 1.0 : 0.55)
    .onClick(() => {
      if (!(disableForDataFormat && this.activeIsDataFormat)) {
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
        // Micro-header: target token/file + (line, col)
        Row() {
          Text(
            `${this.contextMenu.token.length > 0 ? this.contextMenu.token : this.getDisplayFileName()}  (第 ${this.contextMenu.line} 行, 第 ${this.contextMenu.col + 1} 列)`
          )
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

        if (this.activeIsDataFormat) {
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

        this.buildContextMenuItem('复制', false, () => {
          this.getStore().copyFromContextMenu();
        });
      }
      .width(224)
      .padding(4)
      .backgroundColor(this.getPalette().bgOverlayMenu)
      .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
      .shadow({ radius: 14, color: '#33000000', offsetY: 4 })
      .position({
        x: this.clampMenuX(this.contextMenu.xVp),
        y: this.clampMenuY(this.contextMenu.yVp, this.activeIsDataFormat)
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
            id: 'cr_code_surface',
            type: XComponentType.SURFACE,
            libraryname: 'codereader'
          })
            .width('100%')
            .height('100%')
            .onLoad(() => {
              this.getStore().onViewportSurfaceReady();
            })
            .onDestroy(() => {
              this.getStore().onViewportSurfaceDestroyed();
            })
        }
        .width('100%')
        .height('100%')
        .focusable(true)
        .defaultFocus(true)
        .focusOnTouch(true)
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
            this.getStore().scrollViewportFromWheel(dxVp, dyVp);
          }
        })
        .onKeyEvent((event: KeyEvent): boolean => {
          if (event.type !== KeyType.Down) {
            return true;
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
            this.getStore().copyActiveViewportSelection();
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_ESCAPE) {
            this.getStore().handleEscapeShortcut();
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_PAGE_UP) {
            this.getStore().scrollViewportByPage(-1, this.canvasHeightVp);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_PAGE_DOWN) {
            this.getStore().scrollViewportByPage(1, this.canvasHeightVp);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_DPAD_UP) {
            this.getStore().scrollViewportByLines(-3);
            return true;
          }
          if (event.keyCode === KeyCode.KEYCODE_DPAD_DOWN) {
            this.getStore().scrollViewportByLines(3);
            return true;
          }
          // Read-only: silently consume typing/editing keys (0 edits, 0 IME)
          return true;
        })

        // Keep XComponent mounted during brief loading state when switching tabs
        if (this.activeDocMeta === null) {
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

        // Independent Search Entrance #1 (Top-Right Floating In-File Substring Bar)
        if (this.inFileSearch.visible) {
          InFileSearchBar({ isCompact: this.canvasWidthVp < 600 })
            .margin({ top: 8, right: 12 })
            .transition(createSearchBarTransition())
        }

        // Floating drag-selection Copy pill
        if (this.selectionBubble.visible && !this.contextMenu.visible) {
          Button('复制')
            .type(ButtonType.Normal)
            .height(30)
            .fontSize(12)
            .fontWeight(FontWeight.Medium)
            .padding({ left: 12, right: 12 })
            .backgroundColor(this.getPalette().accentPrimary)
            .fontColor('#FFFFFF')
            .borderRadius(15)
            .shadow({ radius: 10, color: '#33000000', offsetY: 2 })
            .position({
              x: this.clampBubbleX(this.selectionBubble.xVp),
              y: this.clampBubbleY(this.selectionBubble.yVp)
            })
            .transition(createFloatingPillTransition())
            .onClick(() => {
              this.getStore().copyActiveViewportSelection();
            })
        }

        // Strictly 4-item floating Context Menu
        if (this.contextMenu.visible) {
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
      if (this.mode !== 'SINGLE_FILE_MODAL' && this.activeTabRelPath.length === 0) {
        this.buildEmptyProjectPrompt();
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
