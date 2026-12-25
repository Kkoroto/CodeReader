import {
  LOCAL_COLOR_ANIM,
  LOCAL_STATE_ANIM
} from '../theme/MotionTokens';
import { THEME_COLOR_MODE_KEY, ThemePalette, getThemePalette } from '../theme/ThemeTokens';

export type DividerDragDirection = 'HORIZONTAL' | 'VERTICAL';

/**
 * Reusable interactive pane splitter modeled after HarmonyOS native split-view handle:
 * - Thin 1vp hairline divider with a centered capsule pill indicator showing draggability.
 * - Generous 14vp invisible touch target for effortless finger / stylus / mouse dragging.
 * - Supports both HORIZONTAL drag (vertical divider line: Sidebar <-> Reader, Landscape Split)
 *   and VERTICAL drag (horizontal divider line: Portrait Top <-> Bottom Split).
 */
@Component
export struct ResizablePaneDivider {
  @StorageLink(THEME_COLOR_MODE_KEY) colorMode: number = 0;
  @Prop dragAxis: DividerDragDirection = 'HORIZONTAL';
  onResizeStart: () => void = () => {};
  onResizeDelta: (deltaVp: number) => void = (_delta: number) => {};
  onResizeEnd: () => void = () => {};

  @State dragging: boolean = false;
  private lastOffsetVp: number = 0;

  private getPalette(): ThemePalette {
    return getThemePalette(this.colorMode);
  }

  private getIdlePillColor(): string {
    return this.getPalette().isDark ? '#3B3652' : '#E3E6EC';
  }

  private getIdlePillBorderColor(): string {
    return this.getPalette().isDark ? '#544D73' : '#CDD2DC';
  }

  build() {
    Stack({ alignContent: Alignment.Center }) {
      // Crisp 1vp separator hairline
      if (this.dragAxis === 'HORIZONTAL') {
        Column()
          .width(this.dragging ? 2 : 1)
          .height('100%')
          .backgroundColor(
            this.dragging
              ? this.getPalette().accentPrimary
              : this.getPalette().borderSubtle
          )
          .animation(LOCAL_COLOR_ANIM)
      } else {
        Row()
          .width('100%')
          .height(this.dragging ? 2 : 1)
          .backgroundColor(
            this.dragging
              ? this.getPalette().accentPrimary
              : this.getPalette().borderSubtle
          )
          .animation(LOCAL_COLOR_ANIM)
      }

      // Centered rounded-capsule drag handle pill (modeled after HarmonyOS native split-view handle)
      Column()
        .width(
          this.dragAxis === 'HORIZONTAL'
            ? (this.dragging ? 6 : 5)
            : (this.dragging ? 48 : 40)
        )
        .height(
          this.dragAxis === 'HORIZONTAL'
            ? (this.dragging ? 48 : 40)
            : (this.dragging ? 6 : 5)
        )
        .borderRadius(3)
        .backgroundColor(
          this.dragging
            ? this.getPalette().accentPrimary
            : this.getIdlePillColor()
        )
        .border({
          width: this.dragging ? 0 : 1,
          color: this.getIdlePillBorderColor(),
          radius: 3
        })
        .shadow(
          this.dragging
            ? { radius: 8, color: '#33000000', offsetX: 0, offsetY: 1 }
            : { radius: 2, color: '#14000000', offsetX: 0, offsetY: 0 }
        )
        .animation(LOCAL_STATE_ANIM)
    }
    .width(this.dragAxis === 'HORIZONTAL' ? 12 : '100%')
    .height(this.dragAxis === 'HORIZONTAL' ? '100%' : 12)
    .backgroundColor(Color.Transparent)
    .gesture(
      PanGesture({
        direction: this.dragAxis === 'HORIZONTAL'
          ? PanDirection.Horizontal
          : PanDirection.Vertical,
        distance: 1
      })
        .onActionStart(() => {
          this.dragging = true;
          this.lastOffsetVp = 0;
          this.onResizeStart();
        })
        .onActionUpdate((event: GestureEvent) => {
          const curOffset: number = this.dragAxis === 'HORIZONTAL'
            ? event.offsetX
            : event.offsetY;
          const delta: number = curOffset - this.lastOffsetVp;
          if (Math.abs(delta) >= 0.5) {
            this.lastOffsetVp = curOffset;
            this.onResizeDelta(delta);
          }
        })
        .onActionEnd(() => {
          this.dragging = false;
          this.lastOffsetVp = 0;
          this.onResizeEnd();
        })
        .onActionCancel(() => {
          this.dragging = false;
          this.lastOffsetVp = 0;
          this.onResizeEnd();
        })
    )
  }
}
