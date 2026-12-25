import { KeyCode } from '@ohos.multimodalInput.keyCode';
import { InFileSearchState } from '../model/WorkspaceModels';
import { UI_KEY_IN_FILE_SEARCH, WorkspaceStore } from '../state/WorkspaceStore';
import {
  DURATION_LOCAL_OPACITY_MS,
  LOCAL_COLOR_ANIM
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

@Component
export struct InFileSearchBar {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_IN_FILE_SEARCH) inFileSearch: InFileSearchState = {
    visible: false,
    query: '',
    caseSensitive: true,
    totalMatches: 0,
    activeMatchIndex: 0
  };
  @Prop isCompact: boolean = false;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private formatMatchCounter(): string {
    if (this.inFileSearch.query.length === 0) {
      return '';
    }
    if (this.inFileSearch.totalMatches > 0) {
      return `${this.inFileSearch.activeMatchIndex} / ${this.inFileSearch.totalMatches}`;
    }
    return '0 个结果';
  }

  build() {
    Row({ space: 6 }) {
      TextInput({
        text: this.inFileSearch.query,
        placeholder: '在当前文件中查找子串...'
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
        .defaultFocus(true)
        .onChange((val: string) => {
          this.getStore().updateInFileSearchQuery(val);
        })
        .onSubmit((_enterKey: EnterKeyType) => {
          this.getStore().stepInFileSearch(true);
        })

      Button('Aa')
        .type(ButtonType.Normal)
        .height(28)
        .padding({ left: 7, right: 7 })
        .fontSize(12)
        .fontWeight(FontWeight.Bold)
        .backgroundColor(
          this.inFileSearch.caseSensitive
            ? this.getPalette().accentPrimarySubtle
            : Color.Transparent
        )
        .fontColor(
          this.inFileSearch.caseSensitive
            ? this.getPalette().accentPrimary
            : this.getPalette().textSecondary
        )
        .border({
          width: 1,
          color: this.inFileSearch.caseSensitive
            ? this.getPalette().accentPrimary
            : this.getPalette().borderSubtle,
          radius: 5
        })
        .animation(LOCAL_COLOR_ANIM)
        .onClick(() => {
          this.getStore().toggleInFileSearchCaseSensitive();
        })

      if (this.inFileSearch.query.length > 0) {
        Text(this.formatMatchCounter())
          .fontSize(11)
          .fontColor(
            this.inFileSearch.totalMatches === 0
              ? this.getPalette().bannerDangerText
              : this.getPalette().textSecondary
          )
          .constraintSize({ minWidth: 50 })
          .textAlign(TextAlign.Center)
          .maxLines(1)
          .transition(
            TransitionEffect.OPACITY.animation({
              duration: DURATION_LOCAL_OPACITY_MS,
              curve: Curve.Friction
            })
          )
      }

      Button() {
        SymbolGlyph($r('sys.symbol.chevron_up'))
          .fontSize(14)
          .fontColor([
            this.inFileSearch.totalMatches > 0
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          ])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .backgroundColor(Color.Transparent)
      .borderRadius(5)
      .enabled(this.inFileSearch.totalMatches > 0)
      .onClick(() => {
        this.getStore().stepInFileSearch(false);
      })

      Button() {
        SymbolGlyph($r('sys.symbol.chevron_down'))
          .fontSize(14)
          .fontColor([
            this.inFileSearch.totalMatches > 0
              ? this.getPalette().textPrimary
              : this.getPalette().textMuted
          ])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .backgroundColor(Color.Transparent)
      .borderRadius(5)
      .enabled(this.inFileSearch.totalMatches > 0)
      .onClick(() => {
        this.getStore().stepInFileSearch(true);
      })

      Button() {
        SymbolGlyph($r('sys.symbol.xmark'))
          .fontSize(13)
          .fontColor([this.getPalette().textSecondary])
      }
      .type(ButtonType.Normal)
      .width(28)
      .height(28)
      .backgroundColor(Color.Transparent)
      .borderRadius(5)
      .onClick(() => {
        this.getStore().closeInFileSearch();
      })
    }
    .width(this.isCompact ? '94%' : 380)
    .constraintSize({ maxWidth: 420 })
    .padding({ left: 8, right: 6, top: 6, bottom: 6 })
    .backgroundColor(this.getPalette().bgOverlayMenu)
    .border({ width: 1, color: this.getPalette().borderSubtle, radius: 8 })
    .shadow({ radius: 14, color: '#33000000', offsetY: 4 })
    .onKeyEvent((event: KeyEvent): boolean => {
      if (event.type === KeyType.Down && event.keyCode === KeyCode.KEYCODE_ESCAPE) {
        this.getStore().closeInFileSearch();
        return true;
      }
      return false;
    })
  }
}
