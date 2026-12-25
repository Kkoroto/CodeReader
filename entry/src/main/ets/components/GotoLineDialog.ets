import { KeyCode } from '@ohos.multimodalInput.keyCode';
import { DocumentMetaModel, GotoLineDialogState } from '../model/WorkspaceModels';
import {
  UI_KEY_ACTIVE_DOC_META,
  UI_KEY_GOTO_LINE_DIALOG,
  WorkspaceStore
} from '../state/WorkspaceStore';
import {
  LOCAL_COLOR_ANIM,
  createDialogCardTransition,
  createModalOverlayShellTransition,
  createModalScrimTransition,
  createTopBannerTransition
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

@Component
export struct GotoLineDialog {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_GOTO_LINE_DIALOG) gotoLineDialog: GotoLineDialogState = {
    visible: false,
    inputValue: '',
    errorText: ''
  };
  @StorageLink(UI_KEY_ACTIVE_DOC_META) activeDocMeta: DocumentMetaModel | null = null;

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private getTotalLines(): number {
    return this.activeDocMeta !== null && this.activeDocMeta.totalLines > 0
      ? this.activeDocMeta.totalLines
      : 1;
  }

  build() {
    if (this.gotoLineDialog.visible) {
      Stack({ alignContent: Alignment.Center }) {
        Column()
          .width('100%')
          .height('100%')
          .backgroundColor('#77000000')
          .transition(createModalScrimTransition())
          .onClick(() => {
            this.getStore().closeGotoLineDialog();
          })

        Column({ space: 12 }) {
          Text(`转到行号 (1 ~ ${this.getTotalLines()})`)
            .fontSize(15)
            .fontWeight(FontWeight.Bold)
            .fontColor(this.getPalette().textPrimary)
            .width('100%')

          TextInput({
            text: this.gotoLineDialog.inputValue,
            placeholder: '输入目标行号...'
          })
            .width('100%')
            .height(38)
            .fontSize(13)
            .placeholderFont({ size: 13 })
            .type(InputType.Normal)
            .backgroundColor(this.getPalette().bgInput)
            .fontColor(this.getPalette().textPrimary)
            .placeholderColor(this.getPalette().textMuted)
            .border({
              width: 1,
              color: this.gotoLineDialog.errorText.length > 0
                ? this.getPalette().bannerDangerBorder
                : this.getPalette().borderSubtle,
              radius: 6
            })
            .padding({ left: 10, right: 10, top: 0, bottom: 0 })
            .defaultFocus(true)
            .onChange((val: string) => {
              this.getStore().updateGotoLineInput(val);
            })
            .onSubmit((_enterKey: EnterKeyType) => {
              this.getStore().submitGotoLine();
            })

          if (this.gotoLineDialog.errorText.length > 0) {
            Text(this.gotoLineDialog.errorText)
              .fontSize(12)
              .fontColor(this.getPalette().bannerDangerText)
              .width('100%')
              .transition(createTopBannerTransition())
          }

          Row({ space: 8 }) {
            Blank()

            Button('取消')
              .type(ButtonType.Normal)
              .height(34)
              .fontSize(13)
              .padding({ left: 14, right: 14 })
              .backgroundColor(this.getPalette().bgRailAndTabbar)
              .fontColor(this.getPalette().textPrimary)
              .border({ width: 1, color: this.getPalette().borderSubtle, radius: 6 })
              .onClick(() => {
                this.getStore().closeGotoLineDialog();
              })

            Button('跳转')
              .type(ButtonType.Normal)
              .height(34)
              .fontSize(13)
              .padding({ left: 16, right: 16 })
              .backgroundColor(this.getPalette().accentPrimary)
              .fontColor('#FFFFFF')
              .borderRadius(6)
              .onClick(() => {
                this.getStore().submitGotoLine();
              })
          }
          .width('100%')
        }
        .width('90%')
        .constraintSize({ maxWidth: 380 })
        .padding(16)
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 12 })
        .animation(LOCAL_COLOR_ANIM)
        .transition(createDialogCardTransition())
        .onKeyEvent((event: KeyEvent): boolean => {
          if (event.type === KeyType.Down && event.keyCode === KeyCode.KEYCODE_ESCAPE) {
            this.getStore().closeGotoLineDialog();
            return true;
          }
          return false;
        })
      }
      .width('100%')
      .height('100%')
      .transition(createModalOverlayShellTransition())
    }
  }
}
