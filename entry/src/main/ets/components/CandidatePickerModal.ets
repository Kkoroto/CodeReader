import { KeyCode } from '@ohos.multimodalInput.keyCode';
import {
  CandidatePickerState,
  SemanticLocationModel,
  getSymbolKindBadgeText
} from '../model/WorkspaceModels';
import { UI_KEY_CANDIDATE_PICKER, WorkspaceStore } from '../state/WorkspaceStore';
import {
  createDialogCardTransition,
  createModalOverlayShellTransition,
  createModalScrimTransition
} from '../theme/MotionTokens';
import {
  THEME_COLOR_MODE_KEY,
  ThemePalette,
  getSymbolKindBadgeColor,
  getThemePalette
} from '../theme/ThemeTokens';

@Component
export struct CandidatePickerModal {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @StorageLink(UI_KEY_CANDIDATE_PICKER) candidatePicker: CandidatePickerState = {
    visible: false,
    actionTitle: '',
    symbolName: '',
    locations: []
  };

  private getStore(): WorkspaceStore {
    return WorkspaceStore.getInstance();
  }

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  @Builder
  private buildCandidateRow(loc: SemanticLocationModel) {
    Column({ space: 3 }) {
      Row({ space: 6 }) {
        Text(getSymbolKindBadgeText(loc.kind))
          .fontSize(11)
          .fontWeight(FontWeight.Bold)
          .fontColor(getSymbolKindBadgeColor(loc.kind, this.getPalette()))
          .constraintSize({ minWidth: 24 })

        Text(
          `${loc.containerName.length > 0 ? loc.containerName + '::' : ''}${loc.displayLabel.length > 0 ? loc.displayLabel : this.candidatePicker.symbolName}`
        )
          .fontSize(12)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.getPalette().textPrimary)
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)
      }
      .width('100%')

      Text(`${loc.relPath} : 第 ${loc.line} 行`)
        .fontSize(11)
        .fontColor(this.getPalette().textSecondary)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
        .width('100%')
        .padding({ left: 30 })
    }
    .width('100%')
    .padding({ left: 10, right: 10, top: 8, bottom: 8 })
    .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
    .onClick(() => {
      this.getStore().selectCandidateLocation(loc);
    })
  }

  build() {
    if (this.candidatePicker.visible) {
      Stack({ alignContent: Alignment.Center }) {
        Column()
          .width('100%')
          .height('100%')
          .backgroundColor('#77000000')
          .transition(createModalScrimTransition())
          .onClick(() => {
            this.getStore().closeCandidatePicker();
          })

        Column() {
          Row({ space: 8 }) {
            Text(
              `${this.candidatePicker.actionTitle} — 选择目标（共 ${this.candidatePicker.locations.length} 项）`
            )
              .fontSize(14)
              .fontWeight(FontWeight.Bold)
              .fontColor(this.getPalette().textPrimary)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)

            Button() {
              SymbolGlyph($r('sys.symbol.xmark'))
                .fontSize(14)
                .fontColor([this.getPalette().textSecondary])
            }
              .type(ButtonType.Normal)
              .width(28)
              .height(28)
              .padding(0)
              .backgroundColor(Color.Transparent)
              .borderRadius(4)
              .onClick(() => {
                this.getStore().closeCandidatePicker();
              })
          }
          .width('100%')
          .padding({ left: 14, right: 8, top: 10, bottom: 10 })
          .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })

          if (this.candidatePicker.symbolName.length > 0) {
            Row() {
              Text(`目标符号：${this.candidatePicker.symbolName}`)
                .fontSize(11)
                .fontColor(this.getPalette().textSecondary)
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .width('100%')
            }
            .width('100%')
            .padding({ left: 14, right: 14, top: 6, bottom: 6 })
            .backgroundColor(this.getPalette().bgRailAndTabbar)
            .border({ width: { bottom: 1 }, color: this.getPalette().borderSubtle })
          }

          List() {
            ForEach(
              this.candidatePicker.locations,
              (loc: SemanticLocationModel, idx: number) => {
                ListItem() {
                  this.buildCandidateRow(loc);
                }
              },
              (loc: SemanticLocationModel, idx: number) =>
                `cand:${idx}:${loc.relPath}:${loc.line}:${loc.startCol}`
            )
          }
          .width('100%')
          .constraintSize({ maxHeight: 360 })
          .scrollBar(BarState.Auto)
          .edgeEffect(EdgeEffect.Spring, { alwaysEnabled: true })
        }
        .width('92%')
        .constraintSize({ maxWidth: 520 })
        .backgroundColor(this.getPalette().bgCard)
        .border({ width: 1, color: this.getPalette().borderSubtle, radius: 12 })
        .clip(true)
        .transition(createDialogCardTransition())
        .onKeyEvent((event: KeyEvent): boolean => {
          if (event.type === KeyType.Down && event.keyCode === KeyCode.KEYCODE_ESCAPE) {
            this.getStore().closeCandidatePicker();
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
